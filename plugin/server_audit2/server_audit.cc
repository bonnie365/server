/* Copyright (C) 2019, 2021, Alexey Botchkov and MariaDB Corporation

   This program is free software; you can redistribute it and/or modify
   it under the terms of the GNU General Public License as published by
   the Free Software Foundation; version 2 of the License.

   This program is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
   GNU General Public License for more details.

   You should have received a copy of the GNU General Public License
   along with this program; if not, write to the Free Software
   Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1335 USA */


#define PLUGIN_VERSION 0x0207
#define PLUGIN_STR_VERSION "2.8.0"

#define _my_thread_var loc_thread_var

#include <my_config.h>
#include "my_counter.h"
#include <assert.h>

#ifndef _WIN32
#define DO_SYSLOG
#include <syslog.h>
#else
#define syslog(PRIORITY, FORMAT, INFO, MESSAGE_LEN, MESSAGE) do {}while(0)
static void closelog() {}
#define openlog(IDENT, LOG_NOWAIT, LOG_USER)  do {}while(0)

/* priorities */
#define LOG_EMERG       0       /* system is unusable */
#define LOG_ALERT       1       /* action must be taken immediately */
#define LOG_CRIT        2       /* critical conditions */
#define LOG_ERR         3       /* error conditions */
#define LOG_WARNING     4       /* warning conditions */
#define LOG_NOTICE      5       /* normal but significant condition */
#define LOG_INFO        6       /* informational */
#define LOG_DEBUG       7       /* debug-level messages */

#define LOG_MAKEPRI(fac, pri)   (((fac) << 3) | (pri))

/* facility codes */
#define LOG_KERN        (0<<3)  /* kernel messages */
#define LOG_USER        (1<<3)  /* random user-level messages */
#define LOG_MAIL        (2<<3)  /* mail system */
#define LOG_DAEMON      (3<<3)  /* system daemons */
#define LOG_AUTH        (4<<3)  /* security/authorization messages */
#define LOG_SYSLOG      (5<<3)  /* messages generated internally by syslogd */
#define LOG_LPR         (6<<3)  /* line printer subsystem */
#define LOG_NEWS        (7<<3)  /* network news subsystem */
#define LOG_UUCP        (8<<3)  /* UUCP subsystem */
#define LOG_CRON        (9<<3)  /* clock daemon */
#define LOG_AUTHPRIV    (10<<3) /* security/authorization messages (private) */
#define LOG_FTP         (11<<3) /* ftp daemon */
#define LOG_LOCAL0      (16<<3) /* reserved for local use */
#define LOG_LOCAL1      (17<<3) /* reserved for local use */
#define LOG_LOCAL2      (18<<3) /* reserved for local use */
#define LOG_LOCAL3      (19<<3) /* reserved for local use */
#define LOG_LOCAL4      (20<<3) /* reserved for local use */
#define LOG_LOCAL5      (21<<3) /* reserved for local use */
#define LOG_LOCAL6      (22<<3) /* reserved for local use */
#define LOG_LOCAL7      (23<<3) /* reserved for local use */

#endif /*!_WIN32*/

#define AUDIT_ALLOC_ALIGNMENT 4096UL
#define AUDIT_ALLOC_MASK      (AUDIT_ALLOC_ALIGNMENT - 1)

#include <my_global.h>
#include <my_base.h>
#include <typelib.h>
#include <mysql_com.h>  /* for enum enum_server_command */
#include <mysql/plugin.h>
#include <mysql/plugin_audit.h>
#include <string.h>
#include <mysql/service_logger.h>
#ifndef RTLD_DEFAULT
#define RTLD_DEFAULT NULL
#endif

extern "C" {
LEX_STRING * thd_query_string (MYSQL_THD thd);
unsigned long long thd_query_id(const MYSQL_THD thd);
size_t thd_query_safe(MYSQL_THD thd, char *buf, size_t buflen);
const char *thd_priv_user(MYSQL_THD thd,  size_t *length);
const char *thd_priv_host(MYSQL_THD thd,  size_t *length);
const char *thd_user_name(MYSQL_THD thd);
const char *thd_client_host(MYSQL_THD thd);
const char *thd_client_ip(MYSQL_THD thd);
LEX_CSTRING *thd_current_db(MYSQL_THD thd);
int thd_current_status(MYSQL_THD thd);
enum enum_server_command thd_current_command(MYSQL_THD thd);
size_t thd_query_table_list(MYSQL_THD thd,
   MYSQL_CONST_LEX_STRING *db_table_names, size_t max_names);

int maria_compare_hostname(const char *wild_host, long wild_ip, long ip_mask,
                         const char *host, const char *ip);
void maria_update_hostname(const char **wild_host, long *wild_ip, long *ip_mask,
                         const char *host);
unsigned long thd_query_start_sec_part(MYSQL_THD thd);
void get_time_info(MYSQL_THD thd, const char *format, size_t len,
                   const MYSQL_TIME *l_time, uint type, LEX_STRING *res,
                   size_t buffer_size);
}

enum filter_cond_func
{
  COND_ERROR= 0,
  COND_TRUE,
  COND_FALSE,
  COND_OR,
  COND_AND,
  COND_OR_NOT,
  COND_AND_NOT,
  COND_EVENT,
  COND_EVENT_QUERY,
  COND_EVENT_TABLE,
  COND_EVENT_CONNECT,
  COND_TABLES,
  COND_TABLES_IGNORE,
  COND_DATABASES,
  COND_LOGGING
};

enum log_format
{
  LOG_FORMAT_CSV= 0,
 LOG_FORMAT_JSON
};
static ulong log_format;

struct table_filter_item
{
  size_t db_len;
  char db[64*3];
  size_t name_len;
  char name[64*3];
  struct table_filter_item *next;
};


struct table_filter
{
  size_t n_items;
  struct table_filter_item *t_list;
  struct table_filter_item **t_hook;
};


struct filter_cond
{
  enum filter_cond_func func;

  struct filter_cond *arg_list;
  struct table_filter tables;
  unsigned long mask;

  unsigned long query_mask;
  struct filter_cond *next;
};


struct filter_def
{
  char name[80];
  struct filter_cond *rule;
  struct filter_def *next;
};


//static int filter_version= 1;
static struct filter_def *filter_list= 0;
static struct filter_def *default_filter= 0;


struct user_def
{
  char *name;
  char *host;
  struct filter_def *filter;
  struct user_def *next;
};


static struct user_def *user_list= 0;

#ifndef DBUG_OFF
#define PLUGIN_DEBUG_VERSION "-debug"
#else
#define PLUGIN_DEBUG_VERSION ""
#endif /*DBUG_OFF*/

#ifdef _WIN32
#define localtime_r(a, b) localtime_s(b, a)
#endif /*WIN32*/

#define CLIENT_ERROR my_printf_error

static char *file_path, *syslog_info;
static char path_buffer[FN_REFLEN];
static unsigned int mode;
static ulong output_type;
static ulong syslog_facility, syslog_priority;

static unsigned long long file_rotate_size;
static unsigned int rotations;
static my_bool rotate= TRUE;
static my_bool sync_file= TRUE;
static unsigned int file_buffer_size;
static my_bool reload_filters= TRUE;
static my_bool load_on_error= TRUE;
static char logging;
static Atomic_counter<int> internal_stop_logging;
static unsigned int query_log_limit= 0;
static char* ts_format;

static char servhost[256];
static uint servhost_len;
static char *syslog_ident_ptr;
static char syslog_ident[128]= "mysql-server_auditing";

struct connection_info
{
  int header;
  MYSQL_THD thd;
  const char *user;
  unsigned int user_len;
  const char *host;
  unsigned int host_len;
  const char *ip;
  unsigned int ip_len;
  char tls_version[64];
  int tls_version_length;
  MYSQL_CONST_LEX_STRING db, table;
  MYSQL_CONST_LEX_STRING new_db, new_table;
  const char *query;
  unsigned int query_len;
  time_t query_time;
  unsigned long event_type;
  int event_subclass;
  int read_only;
  unsigned long long query_id;
  unsigned long thread_id;
  int error_code;
  //struct filter_def *filter;
  //int filter_version;
  /*
    This is used to have the SET GLOBAL ...buffer_sync=1 statement itself
    written into the file with this flush.
  */
  int sync_statement;
  unsigned int port;
};

static void setc(const char *v, const char **sv, unsigned int *v_len)
{
  *sv= v ? v : "";
  *v_len= (unsigned int) strlen(*sv);
}


#define DEFAULT_FILENAME_LEN 16
#define MAX_TIMESTAMP_LEN 63
static const char default_file_name[DEFAULT_FILENAME_LEN+1]=
  "server_audit.log";
static const char default_ts_format[]= "%Y%m%d %H:%i:%s";

static void update_query_log_limit(MYSQL_THD thd, struct st_mysql_sys_var *var,
                                   void *var_ptr, const void *save);
static void update_file_path(MYSQL_THD thd, struct st_mysql_sys_var *var,
                             void *var_ptr, const void *save);
static void update_file_rotate_size(MYSQL_THD thd, struct st_mysql_sys_var *var,
                                    void *var_ptr, const void *save);
static void update_file_rotations(MYSQL_THD thd, struct st_mysql_sys_var *var,
                                  void *var_ptr, const void *save);
static void update_file_buffer_size(MYSQL_THD thd, struct st_mysql_sys_var *var,
                                    void *var_ptr, const void *save);
static void update_output_type(MYSQL_THD thd, struct st_mysql_sys_var *var,
                               void *var_ptr, const void *save);
static void update_syslog_facility(MYSQL_THD thd, struct st_mysql_sys_var *var,
                                   void *var_ptr, const void *save);
static void update_syslog_priority(MYSQL_THD thd, struct st_mysql_sys_var *var,
                                   void *var_ptr, const void *save);
static void update_mode(MYSQL_THD thd, struct st_mysql_sys_var *var,
                        void *var_ptr, const void *save);
static void update_logging(MYSQL_THD thd, struct st_mysql_sys_var *var,
                           void *var_ptr, const void *save);
static void update_syslog_ident(MYSQL_THD thd, struct st_mysql_sys_var *var,
                                void *var_ptr, const void *save);
static void rotate_log(MYSQL_THD thd, struct st_mysql_sys_var *var,
                       void *var_ptr, const void *save);
static void sync_log(MYSQL_THD thd, struct st_mysql_sys_var *var,
                     void *var_ptr, const void *save);
static void do_reload_filters(MYSQL_THD thd, struct st_mysql_sys_var *var,
                              void *var_ptr, const void *save);
static int log_config(MYSQL_THD thd, const char *var_name, const char *value);

/* bits in the event filter. */

#ifdef DO_SYSLOG
#define OUTPUT_SYSLOG 0
#define OUTPUT_FILE 1
#else
#define OUTPUT_SYSLOG 0xFFFF
#define OUTPUT_FILE 0
#endif /*DO_SYSLOG*/

#include "../../storage/innobase/include/srw_lock.h"

static srw_lock_low lock_operations;

static LOGGER_HANDLE *logfile;

static int log_uint_config(MYSQL_THD thd,
                           const char *var_name, unsigned long long value);
static void log_start_file(MYSQL_THD thd)
{
  log_config(thd, "file_path", file_path);
  log_uint_config(thd, "rotate_size", file_rotate_size);
  log_uint_config(thd, "file_rotations", rotations);
}


static const char *log_format_names[]=
{
  "CSV",
  "JSON",
  0
};

static void update_log_format(MYSQL_THD thd,
                              struct st_mysql_sys_var *var
                              __attribute__((unused)),
                              void *var_ptr, const void *save)
{
  ulong new_val = *(ulong *) save;
  ulong old_val = *(ulong *) var_ptr;

  lock_operations.wr_lock();
  if (thd && new_val != old_val && logging && output_type == OUTPUT_FILE)
  {
    *(ulong *) var_ptr = new_val;
    if (logfile)
    {
      (void) logger_rotate(logfile);
      log_start_file(thd);
    }
    log_config(thd, "log_format", log_format_names[new_val]);
  }
  else
  {
    *(ulong *) var_ptr = new_val;
  }
  lock_operations.wr_unlock();

  if (new_val != old_val && logging && output_type == OUTPUT_FILE)
  {
    CLIENT_ERROR(1, "Changing server_audit_log_format while file "
                    "logging is active has triggered an automatic log rotation.",
                 MYF(ME_WARNING));
  }
}

#define OUTPUT_NO 0xFFFF
static const char *output_type_names[]= {
#ifdef DO_SYSLOG
  "syslog",
#endif
  "file", 0 };
static TYPELIB output_typelib= CREATE_TYPELIB_FOR(output_type_names);

static MYSQL_SYSVAR_ENUM(output_type, output_type, PLUGIN_VAR_RQCMDARG,
       "Desired output type. Possible values - 'syslog', 'file'"
       " or 'null' as no output", 0, update_output_type, OUTPUT_FILE,
       &output_typelib);
static MYSQL_SYSVAR_STR(file_path, file_path, PLUGIN_VAR_RQCMDARG,
       "Path to the log file", NULL, update_file_path, default_file_name);
static MYSQL_SYSVAR_ULONGLONG(file_rotate_size, file_rotate_size,
       PLUGIN_VAR_RQCMDARG, "Rotate the log when it grows larger than that",
       NULL, update_file_rotate_size,
       1000000, 100, ((long long) 0x7FFFFFFFFFFFFFFFLL), 1);
static MYSQL_SYSVAR_UINT(file_rotations, rotations,
       PLUGIN_VAR_RQCMDARG, "Number of rotations before log is removed",
       NULL, update_file_rotations, 9, 0, 999, 1);
static MYSQL_SYSVAR_UINT(file_buffer_size, file_buffer_size,
       PLUGIN_VAR_RQCMDARG, "Size of file buffer to make logging faster",
       NULL, update_file_buffer_size, 0, 0, 65536, 8192);
static MYSQL_SYSVAR_BOOL(file_rotate_now, rotate, PLUGIN_VAR_OPCMDARG,
       "Force log rotation now", NULL, rotate_log, FALSE);
static MYSQL_SYSVAR_BOOL(sync_log_file, sync_file, PLUGIN_VAR_OPCMDARG,
       "Force sync log file", NULL, sync_log, FALSE);
static MYSQL_SYSVAR_BOOL(reload_filters, reload_filters, PLUGIN_VAR_OPCMDARG,
       "Reload filter definitions from tables", NULL, do_reload_filters, FALSE);
static MYSQL_SYSVAR_BOOL(logging, logging,
       PLUGIN_VAR_OPCMDARG, "Turn on/off the logging", NULL,
       update_logging, 0);
static MYSQL_SYSVAR_UINT(mode, mode,
       PLUGIN_VAR_OPCMDARG, "Auditing mode", NULL, update_mode, 0, 0, 1, 1);
static MYSQL_SYSVAR_STR(syslog_ident, syslog_ident_ptr, PLUGIN_VAR_RQCMDARG,
       "The SYSLOG identifier - the beginning of each SYSLOG record",
       NULL, update_syslog_ident, syslog_ident);
static MYSQL_SYSVAR_STR(syslog_info, syslog_info,
       PLUGIN_VAR_RQCMDARG | PLUGIN_VAR_MEMALLOC,
       "The <info> string to be added to the SYSLOG record", NULL, NULL, "");
static MYSQL_SYSVAR_UINT(query_log_limit, query_log_limit,
       PLUGIN_VAR_OPCMDARG, "Limit on the length of the query string in a record",
       NULL, update_query_log_limit, 1024, 0, 0x7FFFFFFF, 1);
static MYSQL_SYSVAR_BOOL(load_on_error, load_on_error,
       PLUGIN_VAR_OPCMDARG,
       "Do not load the plugin if filter definitions are invalid",
       NULL, NULL, TRUE);
static MYSQL_SYSVAR_STR(timestamp_format, ts_format,
        PLUGIN_VAR_OPCMDARG | PLUGIN_VAR_READONLY,
       "Set timestamp format", NULL, NULL, default_ts_format);

char locinfo_ini_value[sizeof(struct connection_info)+4];

static MYSQL_THDVAR_STR(loc_info,
                        PLUGIN_VAR_NOSYSVAR | PLUGIN_VAR_NOCMDOPT | PLUGIN_VAR_MEMALLOC,
                        "Internal info", NULL, NULL, locinfo_ini_value);

static const char *syslog_facility_names[]=
{
  "LOG_USER", "LOG_MAIL", "LOG_DAEMON", "LOG_AUTH",
  "LOG_SYSLOG", "LOG_LPR", "LOG_NEWS", "LOG_UUCP",
  "LOG_CRON",
#ifdef LOG_AUTHPRIV
 "LOG_AUTHPRIV",
#endif
#ifdef LOG_FTP
 "LOG_FTP",
#endif
  "LOG_LOCAL0", "LOG_LOCAL1", "LOG_LOCAL2", "LOG_LOCAL3",
  "LOG_LOCAL4", "LOG_LOCAL5", "LOG_LOCAL6", "LOG_LOCAL7",
  0
};
#ifndef _WIN32
static unsigned int syslog_facility_codes[]=
{
  LOG_USER, LOG_MAIL, LOG_DAEMON, LOG_AUTH,
  LOG_SYSLOG, LOG_LPR, LOG_NEWS, LOG_UUCP,
  LOG_CRON,
#ifdef LOG_AUTHPRIV
 LOG_AUTHPRIV,
#endif
#ifdef LOG_FTP
  LOG_FTP,
#endif
  LOG_LOCAL0, LOG_LOCAL1, LOG_LOCAL2, LOG_LOCAL3,
  LOG_LOCAL4, LOG_LOCAL5, LOG_LOCAL6, LOG_LOCAL7,
};
#endif
static TYPELIB syslog_facility_typelib= CREATE_TYPELIB_FOR(syslog_facility_names);

static MYSQL_SYSVAR_ENUM(syslog_facility, syslog_facility, PLUGIN_VAR_RQCMDARG,
       "The 'facility' parameter of the SYSLOG record."
       " The default is LOG_USER", 0, update_syslog_facility, 0/*LOG_USER*/,
       &syslog_facility_typelib);

static const char *syslog_priority_names[]=
{
  "LOG_EMERG", "LOG_ALERT", "LOG_CRIT", "LOG_ERR",
  "LOG_WARNING", "LOG_NOTICE", "LOG_INFO", "LOG_DEBUG",
  0
};

#ifndef _WIN32
static unsigned int syslog_priority_codes[]=
{
  LOG_EMERG, LOG_ALERT, LOG_CRIT, LOG_ERR,
  LOG_WARNING, LOG_NOTICE, LOG_INFO, LOG_DEBUG,
};
#endif

static TYPELIB syslog_priority_typelib= CREATE_TYPELIB_FOR(syslog_priority_names);

static MYSQL_SYSVAR_ENUM(syslog_priority, syslog_priority, PLUGIN_VAR_RQCMDARG,
       "The 'priority' parameter of the SYSLOG record."
       " The default is LOG_INFO", 0, update_syslog_priority, 6/*LOG_INFO*/,
       &syslog_priority_typelib);

static TYPELIB log_format_typelib= CREATE_TYPELIB_FOR(log_format_names);

static MYSQL_SYSVAR_ENUM(log_format, log_format,
       PLUGIN_VAR_RQCMDARG,
       "Audit log format with possible values CSV or JSON",
       NULL, update_log_format,
       LOG_FORMAT_CSV,
       &log_format_typelib);

static struct st_mysql_sys_var* vars[] = {
    MYSQL_SYSVAR(output_type),
    MYSQL_SYSVAR(file_buffer_size),
    MYSQL_SYSVAR(file_path),
    MYSQL_SYSVAR(file_rotate_size),
    MYSQL_SYSVAR(file_rotations),
    MYSQL_SYSVAR(file_rotate_now),
    MYSQL_SYSVAR(reload_filters),
    MYSQL_SYSVAR(logging),
    MYSQL_SYSVAR(mode),
    MYSQL_SYSVAR(sync_log_file),
    MYSQL_SYSVAR(syslog_info),
    MYSQL_SYSVAR(syslog_ident),
    MYSQL_SYSVAR(syslog_facility),
    MYSQL_SYSVAR(syslog_priority),
    MYSQL_SYSVAR(query_log_limit),
    MYSQL_SYSVAR(loc_info),
    MYSQL_SYSVAR(load_on_error),
    MYSQL_SYSVAR(timestamp_format),
    MYSQL_SYSVAR(log_format),
    NULL
};


/* Status variables for SHOW STATUS */
static bool is_active= 0;
static Atomic_counter<long> log_write_failures;
static char current_log_buf[FN_REFLEN]= "";
static char last_error_buf[512]= "";

static char err_msg[512]= "";
static size_t err_len= 0;

static int show_filter(MYSQL_THD thd, struct st_mysql_show_var *var,
                       char *buff, struct system_status_var *sv,
                       enum enum_var_type scope);

static struct st_mysql_show_var audit_status[]=
{
  {"server_audit_active", (char *)&is_active, SHOW_BOOL},
  {"server_audit_current_log", current_log_buf, SHOW_CHAR},
  {"server_audit_writes_failed", (char *)&log_write_failures, SHOW_LONG},
  {"server_audit_last_error", last_error_buf, SHOW_CHAR},
  {"server_audit_session_filter", (char*) &show_filter, SHOW_SIMPLE_FUNC},
  {0,0,SHOW_UNDEF}
};

enum sa_keywords
{
  SQLCOM_NOTHING=0,
  SQLCOM_DDL,
  SQLCOM_DML,
  SQLCOM_GRANT,
  SQLCOM_CREATE_USER,
  SQLCOM_ALTER_USER,
  SQLCOM_CHANGE_MASTER,
  SQLCOM_CREATE_SERVER,
  SQLCOM_SET_OPTION,
  SQLCOM_ALTER_SERVER,
  SQLCOM_TRUNCATE,
  SQLCOM_QUERY_ADMIN,
  SQLCOM_DCL,
  SQLCOM_FOUND=-1,
};

struct sa_keyword
{
  int length;
  const char *wd;
  struct sa_keyword *next;
  enum sa_keywords type;
};


struct sa_keyword xml_word[]=
{
  {3, "XML", 0, SQLCOM_FOUND},
  {0, NULL, 0, SQLCOM_NOTHING}
};
struct sa_keyword user_word[]=
{
  {4, "USER", 0, SQLCOM_FOUND},
  {0, NULL, 0, SQLCOM_NOTHING}
};
struct sa_keyword data_word[]=
{
  {4, "DATA", 0, SQLCOM_FOUND},
  {0, NULL, 0, SQLCOM_NOTHING}
};
struct sa_keyword server_word[]=
{
  {6, "SERVER", 0, SQLCOM_FOUND},
  {0, NULL, 0, SQLCOM_NOTHING}
};
struct sa_keyword master_word[]=
{
  {6, "MASTER", 0, SQLCOM_FOUND},
  {0, NULL, 0, SQLCOM_NOTHING}
};
struct sa_keyword password_word[]=
{
  {8, "PASSWORD", 0, SQLCOM_FOUND},
  {0, NULL, 0, SQLCOM_NOTHING}
};
struct sa_keyword function_word[]=
{
  {8, "FUNCTION", 0, SQLCOM_FOUND},
  {0, NULL, 0, SQLCOM_NOTHING}
};
struct sa_keyword statement_word[]=
{
  {9, "STATEMENT", 0, SQLCOM_FOUND},
  {0, NULL, 0, SQLCOM_NOTHING}
};
struct sa_keyword procedure_word[]=
{
  {9, "PROCEDURE", 0, SQLCOM_FOUND},
  {0, NULL, 0, SQLCOM_NOTHING}
};
struct sa_keyword replace_user_word[]=
{
  {7, "REPLACE", user_word, SQLCOM_FOUND},
  {0, NULL, 0, SQLCOM_NOTHING}
};
struct sa_keyword or_replace_user_word[]=
{
  {2, "OR", replace_user_word, SQLCOM_FOUND},
  {0, NULL, 0, SQLCOM_NOTHING}
};
struct sa_keyword replace_server_word[]=
{
  {7, "REPLACE", server_word, SQLCOM_FOUND},
  {0, NULL, 0, SQLCOM_NOTHING}
};
struct sa_keyword or_replace_server_word[]=
{
  {2, "OR", replace_server_word, SQLCOM_FOUND},
  {0, NULL, 0, SQLCOM_NOTHING}
};


struct sa_keyword keywords_to_skip[]=
{
  {3, "SET", statement_word, SQLCOM_QUERY_ADMIN},
  {0, NULL, 0, SQLCOM_NOTHING}
};


struct sa_keyword not_ddl_keywords[]=
{
  {4, "DROP", user_word, SQLCOM_DCL},
  {6, "CREATE", user_word, SQLCOM_DCL},
  {6, "CREATE", or_replace_user_word, SQLCOM_DCL},
  {6, "RENAME", user_word, SQLCOM_DCL},
  {0, NULL, 0, SQLCOM_NOTHING}
};


struct sa_keyword ddl_keywords[]=
{
  {4, "DROP", 0, SQLCOM_DDL},
  {5, "ALTER", 0, SQLCOM_DDL},
  {6, "CREATE", 0, SQLCOM_DDL},
  {6, "RENAME", 0, SQLCOM_DDL},
  {8, "TRUNCATE", 0, SQLCOM_DDL},
  {0, NULL, 0, SQLCOM_NOTHING}
};


struct sa_keyword dml_keywords[]=
{
  {2, "DO", 0, SQLCOM_DML},
  {4, "CALL", 0, SQLCOM_DML},
  {4, "LOAD", data_word, SQLCOM_DML},
  {4, "LOAD", xml_word, SQLCOM_DML},
  {6, "DELETE", 0, SQLCOM_DML},
  {6, "INSERT", 0, SQLCOM_DML},
  {6, "SELECT", 0, SQLCOM_DML},
  {6, "UPDATE", 0, SQLCOM_DML},
  {7, "HANDLER", 0, SQLCOM_DML},
  {7, "REPLACE", 0, SQLCOM_DML},
  {0, NULL, 0, SQLCOM_NOTHING}
};


struct sa_keyword dml_no_select_keywords[]=
{
  {2, "DO", 0, SQLCOM_DML},
  {4, "CALL", 0, SQLCOM_DML},
  {4, "LOAD", data_word, SQLCOM_DML},
  {4, "LOAD", xml_word, SQLCOM_DML},
  {6, "DELETE", 0, SQLCOM_DML},
  {6, "INSERT", 0, SQLCOM_DML},
  {6, "UPDATE", 0, SQLCOM_DML},
  {7, "HANDLER", 0, SQLCOM_DML},
  {7, "REPLACE", 0, SQLCOM_DML},
  {0, NULL, 0, SQLCOM_NOTHING}
};


struct sa_keyword dcl_keywords[]=
{
  {6, "CREATE", user_word, SQLCOM_DCL},
  {6, "CREATE", or_replace_user_word, SQLCOM_DCL},
  {4, "DROP", user_word, SQLCOM_DCL},
  {6, "RENAME", user_word, SQLCOM_DCL},
  {5, "GRANT", 0, SQLCOM_DCL},
  {6, "REVOKE", 0, SQLCOM_DCL},
  {3, "SET", password_word, SQLCOM_DCL},
  {0, NULL, 0, SQLCOM_NOTHING}
};


struct sa_keyword passwd_keywords[]=
{
  {3, "SET", password_word, SQLCOM_SET_OPTION},
  {5, "ALTER", server_word, SQLCOM_ALTER_SERVER},
  {5, "ALTER", user_word, SQLCOM_ALTER_USER},
  {5, "GRANT", 0, SQLCOM_GRANT},
  {6, "CREATE", user_word, SQLCOM_CREATE_USER},
  {6, "CREATE", or_replace_user_word, SQLCOM_CREATE_USER},
  {6, "CREATE", server_word, SQLCOM_CREATE_SERVER},
  {6, "CREATE", or_replace_server_word, SQLCOM_CREATE_SERVER},
  {6, "CHANGE", master_word, SQLCOM_CHANGE_MASTER},
  {0, NULL, 0, SQLCOM_NOTHING}
};

#define MAX_KEYWORD 20


static void error_header()
{
  struct tm tm_time;
  time_t curtime;

  (void) time(&curtime);
  (void) localtime_r(&curtime, &tm_time);

  (void) fprintf(stderr,"%d-%02d-%02d %2d:%02d:%02d server_audit: ",
    tm_time.tm_year + 1900, tm_time.tm_mon + 1,
    tm_time.tm_mday, tm_time.tm_hour, tm_time.tm_min, tm_time.tm_sec);
}


static void explain_error(const char *fmt, ...)
{
  size_t len;
  va_list args;

  if (err_len > 0 && err_len < sizeof(err_msg))
  {
    err_msg[err_len++]= ' ';
  }
  va_start(args, fmt);
  len= my_vsnprintf(err_msg + err_len, sizeof(err_msg) - err_len,
                    fmt, args);
  va_end(args);
  
  error_header();
  va_start(args, fmt);
  vfprintf(stderr, fmt, args);
  va_end(args);
  fprintf(stderr, "\n");
  err_len+= len;
}


static struct connection_info *get_loc_info(MYSQL_THD thd)
{
  return (struct connection_info *) THDVAR(thd, loc_info);
}


/*
  Not userd at the moment, but can be needed later.

static int ci_needs_setup(const struct connection_info *ci)
{
  return ci->header != 0;
}
*/


extern int execute_sql_command(const char *command,
                               char *hosts, char *names, char *filters);


static void free_cond(struct filter_cond *c)
{
  while (c)
  {
    struct filter_cond *tmp_c= c;

    free_cond(c->arg_list);

    while (c->tables.t_list)
    {
      struct table_filter_item *i= c->tables.t_list;
      c->tables.t_list= i->next;
      free(i);
    }

    c= c->next;
    free(tmp_c);
  }
}


static void free_filters_ex(struct filter_def **filter_list,
                            struct filter_def **default_filter,
                            struct user_def **user_list)
{
  while (*user_list)
  {
    struct user_def *tmp= *user_list;
    *user_list= tmp->next;
    free(tmp);
  }

  while (*filter_list)
  {
    struct filter_def *tmp= *filter_list;
    *filter_list= tmp->next;

    free_cond(tmp->rule);
    free(tmp);
  }
  *default_filter= 0;
}


static void free_filters()
{
  free_filters_ex(&filter_list, &default_filter, &user_list);
}


struct cond_func_dsc
{
  enum filter_cond_func func;
  const char *name;
  size_t name_len;
};

static struct cond_func_dsc cond_collection[]=
{
  {COND_OR, "or", 2},
  {COND_AND, "and", 3},
  {COND_OR_NOT, "not-or", 6},
  {COND_AND_NOT, "not-and", 7},
  {COND_EVENT, "events", 6},
  {COND_EVENT_QUERY, "query_event", 11},
  {COND_EVENT_TABLE, "table_event", 11},
  {COND_EVENT_CONNECT, "connect_event", 13},
  {COND_TABLES, "log_tables", 10},
  {COND_DATABASES, "log_databases", 13},
  {COND_TABLES_IGNORE, "ignore_tables", 13},
  {COND_LOGGING, "logging", 7},
  {COND_ERROR, NULL, 0}
};


static enum filter_cond_func find_cond_func(const char *cond_name,
                                            size_t name_len)
{
  int nf;
  for (nf= 0; cond_collection[nf].name; nf++)
  {
    if (name_len == cond_collection[nf].name_len &&
        strncasecmp(cond_collection[nf].name, cond_name, name_len) == 0)
      return cond_collection[nf].func;
  }
  return COND_ERROR;
}


struct option_value
{
  const char *name;
  size_t name_len;
  int value;
};


#define EVENT_OPT_ALL 0xFF
#define EVENT_CONNECT 1
#define EVENT_QUERY 2
#define EVENT_TABLE 4
#define EVENT_OPT_QUERY_DDL 8
#define EVENT_OPT_QUERY_DML 16
#define EVENT_OPT_QUERY_DCL 32
#define EVENT_OPT_QUERY_DML_WRITE 64
#define EVENT_OPT_QUERY_DML_READ 128
#define EVENT_QUERY_DO_PARSE (8 | 16 | 32 | 64 | 128)

static struct option_value event_options[]=
{
  {"ALL", 3, EVENT_OPT_ALL},
  {"CONNECT", 7, EVENT_CONNECT},
  {"QUERY", 5, EVENT_QUERY},
  {"TABLE", 5, EVENT_TABLE},
  {"QUERY_DDL", 9, EVENT_OPT_QUERY_DDL},
  {"QUERY_DML", 9, EVENT_OPT_QUERY_DML},
  {"QUERY_DCL", 9, EVENT_OPT_QUERY_DCL},
  {"QUERY_DML_NO_SELECT", 19, EVENT_OPT_QUERY_DML_WRITE},
  {"DML_READ", 8, EVENT_OPT_QUERY_DML_READ},
  {"DML_WRITE", 9, EVENT_OPT_QUERY_DML_WRITE},
  {0,0,0}
};



#define TABLE_OPT_ALL 0xFF
#define TABLE_OPT_READ 1
#define TABLE_OPT_WRITE 2
#define TABLE_OPT_CREATE 4
#define TABLE_OPT_DROP 8
#define TABLE_OPT_ALTER 16
#define TABLE_OPT_RENAME 32

static struct option_value table_event_options[]=
{
  {"ALL", 3, TABLE_OPT_ALL},
  {"READ", 4, TABLE_OPT_READ},
  {"WRITE", 5, TABLE_OPT_WRITE},
  {"CREATE", 6, TABLE_OPT_CREATE},
  {"DROP", 4, TABLE_OPT_DROP},
  {"ALTER", 5, TABLE_OPT_ALTER},
  {"RENAME", 5, TABLE_OPT_RENAME},
  {0,0,0}
};


#define QUERY_OPT_ALL 0xFF
#define QUERY_OPT_DDL 1
#define QUERY_OPT_DML 2
#define QUERY_OPT_DCL 4
#define QUERY_OPT_DML_WRITE 8
#define QUERY_OPT_DML_READ 16

static struct option_value query_event_options[]=
{
  {"ALL", 3, QUERY_OPT_ALL},
  {"DDL", 3, QUERY_OPT_DDL},
  {"DML", 3, QUERY_OPT_DML},
  {"DCL", 3, QUERY_OPT_DCL},
  {"DML_NO_SELECT", 14, QUERY_OPT_DML_WRITE},
  {"DML_WRITE", 9, QUERY_OPT_DML_WRITE},
  {"DML_READ", 8, QUERY_OPT_DML_READ},
  {0,0,0}
};


#define CONNECT_OPT_ALL 0xFF
#define CONNECT_OPT_CONNECT 1
#define CONNECT_OPT_FAILED_CONNECT 2
#define CONNECT_OPT_DISCONNECT 4
#define CONNECT_OPT_CHANGE_USER 8

static struct option_value connect_event_options[]=
{
  {"ALL", 3, CONNECT_OPT_ALL},
  {"CONNECT", 7, CONNECT_OPT_CONNECT},
  {"FAILED_CONNECT", 14, CONNECT_OPT_FAILED_CONNECT},
  {"DISCONNECT", 10, CONNECT_OPT_DISCONNECT},
  {"CHANGE_USER", 11, CONNECT_OPT_CHANGE_USER},
  {0,0,0}
};


static struct option_value logging_options[]=
{
  {"ON", 2, 1},
  {"OFF", 3, 0},
  {0,0,0}
};


static int parse_events(struct filter_cond *f,
                        struct option_value *options, enum json_types s_type,
                        const char *s, const char *s_end);
static int parse_tables(struct filter_cond *f, enum json_types s_type,
                        const char *s, const char *s_end);
static int parse_databases(struct filter_cond *f, enum json_types s_type,
                           const char *s, const char *s_end);

static struct filter_cond *make_cond(enum filter_cond_func cfunc,
                                     enum json_types def_type,
                                     const char *def, const char *def_end)
{
  unsigned int nkey;
  enum json_types vt;
  const char *v, *keyname, *keyname_end;
  int v_len;
  struct filter_cond *f= (struct filter_cond *) malloc(sizeof(struct filter_cond));
  struct filter_cond **arg_hook;


  bzero(f, sizeof(struct filter_cond));
  f->func= cfunc;
  switch (cfunc)
  {
  case COND_TRUE:
  case COND_FALSE:
    break;

  case COND_OR:
  case COND_AND:
  case COND_OR_NOT:
  case COND_AND_NOT:
  {
    int tables_cond= 0;

    if (def_type == JSV_TRUE)
    {
      f->func= COND_TRUE;
      goto ok;
    }
    if (def_type == JSV_FALSE)
    {
      f->func= COND_FALSE;
      goto ok;
    }
    if (def_type != JSV_OBJECT)
    {
      explain_error("Syntax error in filter definition.");
      goto error;
    }

    vt= json_get_object_nkey(def, def_end, 0,
                             &keyname, &keyname_end, &v, &v_len);

    if (vt == JSV_BAD_JSON)
      goto error;

    if (vt == JSV_NOTHING)
    {
      /* empty json object - means TRUE */
      f->func= COND_TRUE;
      goto ok;
    }

    nkey= 1;
    arg_hook= &f->arg_list;
    do
    {
      struct filter_cond *cf;
      cfunc= find_cond_func(keyname, keyname_end - keyname);

      switch (cfunc)
      {
      case COND_TABLES:
      case COND_DATABASES:
        tables_cond|= 1;
        break;
      case COND_TABLES_IGNORE:
        tables_cond|= 2;
        break;
      case COND_ERROR:
      {
        explain_error("Unknown filter function %.*s.",
                      (int) (keyname_end - keyname), keyname);
        goto error;
      }
      default:
        break;
      }
      cf= make_cond(cfunc, vt, v, v + v_len);
      if (!cf)
      {
        *arg_hook= 0;
        goto error;
      }
      *arg_hook= cf;
      arg_hook= &cf->next;

    } while ((vt= json_get_object_nkey(def, def_end, nkey++,
                    &keyname, &keyname_end, &v, &v_len)) != JSV_NOTHING);

    if (tables_cond  == 3) /* Both TABLES and IGNORE_TABLES were met. */
    {
      explain_error("Competing TABLES and IGNORE_TABLES are not allowed.");
      goto error;
    }
    *arg_hook= 0;
    break;
  }

  case COND_EVENT:
    if (parse_events(f, event_options, def_type, def, def_end))
      goto error;
    if (f->mask & EVENT_QUERY)
    {
      f->query_mask= 0;
      f->mask&= ~EVENT_QUERY_DO_PARSE;
    }
    else
      f->query_mask= f->mask & EVENT_QUERY_DO_PARSE;

    break;

  case COND_EVENT_TABLE:
    if (parse_events(f, table_event_options, def_type, def, def_end))
      goto error;
    break;

  case COND_EVENT_QUERY:
    if (parse_events(f, query_event_options, def_type, def, def_end))
      goto error;
    break;

  case COND_EVENT_CONNECT:
    if (parse_events(f, connect_event_options, def_type, def, def_end))
      goto error;
    break;
  case COND_TABLES:
  case COND_TABLES_IGNORE:
    if (parse_tables(f, def_type, def, def_end))
      goto error;
    break;

  case COND_DATABASES:
    if (parse_databases(f, def_type, def, def_end))
      goto error;
    break;
  case COND_LOGGING:
    if (parse_events(f, logging_options, def_type, def, def_end))
      goto error;
    break;
  default:
    goto error;
  };

ok:
  return f;

error:
  free_cond(f->arg_list);
  free(f);
  return 0;
}


static struct filter_def *find_filter(const char *name)
{
  struct filter_def *cf;
  for (cf= filter_list; cf; cf= cf->next)
  {
    if (strcmp(name, cf->name) == 0)
      return cf;
  }
  return 0;
}


static LEX_STRING filters_qwe=
{ C_STRING_WITH_LEN( "select filtername, rule from mysql.server_audit_filters") };

static LEX_STRING users_qwe=
{ C_STRING_WITH_LEN("select host, user, filtername from"
                    " mysql.server_audit_users order by host, user") };


static LEX_STRING default_str= { C_STRING_WITH_LEN("default") };

static int load_filters()
{
  int result;
  MYSQL *mysql;
  MYSQL_RES *data;
  MYSQL_ROW table_row;

  free_filters();
  err_len= 0;

  if (!(mysql= mysql_init(NULL)))
  {
    result= 1;
    goto err;
  }

  if ((result= (mysql_real_connect_local(mysql) == NULL)))
    goto err_mysql;


  if ((result= mysql_real_query(mysql,
                 filters_qwe.str, (unsigned long) filters_qwe.length)) ||
      (result= ((data= mysql_store_result(mysql)) == NULL)))
  {
    if (result != 2)
      explain_error("Can't load data from mysql.server_audit_filters.");
    goto err_mysql;
  }

  while ((table_row=mysql_fetch_row(data)))
  {
    unsigned long *lengths= mysql_fetch_lengths(data);
    struct filter_def *fd;
    struct filter_cond *fc;
    enum json_types vt;
    const char *c_name= table_row[0];
    const size_t name_len= (size_t) lengths[0];
    const char *c_filter= table_row[1];
    const char *v, *c_filter_end= c_filter + lengths[1];
    int v_len;

    if (name_len >= sizeof(fd->name))
    {
      explain_error("Filter's name is too long '%.*s'.",
                    sizeof(fd->name)-1, c_name);
      result= 1;
      goto err_data;
    }

    vt= json_type(c_filter, c_filter_end, &v, &v_len);
    if (!(fc= make_cond(COND_OR, vt, c_filter, c_filter_end)))
    {
      explain_error("Can't parse filter's '%s' definition %s.",
                    c_name, c_filter);
      result= 1;
      goto err_data;
    }

    fd= (struct filter_def *) malloc(sizeof(struct filter_def));
    memcpy(fd->name, c_name, name_len+1);
    fd->rule= fc;
    fd->next= filter_list;
    filter_list= fd;

    if (name_len == default_str.length &&
        strncasecmp(c_name, default_str.str, default_str.length) == 0)
      default_filter= fd;
  }
  mysql_free_result(data);


  if ((result= mysql_real_query(mysql,
                 users_qwe.str, (unsigned long) users_qwe.length)) ||
      (result= ((data= mysql_store_result(mysql)) == NULL)))
  {
    if (result != 2)
      explain_error("Can't load data from mysql.server_audit_users.");
    goto err_filters;
  }

  while ((table_row=mysql_fetch_row(data)))
  {
    unsigned long *lengths= mysql_fetch_lengths(data);
    const char *c_host= table_row[0];
    const char *c_name= table_row[1];
    const char *c_filter= table_row[2];
    const size_t h_len= (size_t) lengths[0] + 1; /* trailing 0 included. */
    const size_t u_len= (size_t) lengths[1] + 1; /* trailing 0 included. */
    size_t size;
    char *blk;
    struct user_def *u_d;

    size= ALIGN_SIZE(sizeof(struct user_def)) + h_len + u_len;
    if(!(blk= (char *) malloc(size)))
    {
      result= 1;
      goto err_data;
    }
    u_d= (struct user_def *) blk;
    u_d->host= blk + ALIGN_SIZE(sizeof(struct user_def));
    u_d->name= u_d->host + h_len;
    memcpy(u_d->host, c_host, h_len);
    memcpy(u_d->name, c_name, u_len);
    u_d->next= user_list;
    user_list= u_d;

    u_d->filter= find_filter(c_filter);
    if (!u_d->filter)
    {
      explain_error("Can't find filter '%s' for user %s@%s.",
                    c_filter, c_host, c_name);
      result= 1;
      goto err_data;
    }
  }
  mysql_free_result(data);
  mysql_close(mysql);

  return 0;

err_data:
  mysql_free_result(data);
err_filters:
  free_filters();
err_mysql:
  mysql_close(mysql);
err:
  return result;
}


#if defined(_WIN32) && !defined(S_ISDIR)
#define S_ISDIR(x) ((x) & _S_IFDIR)
#endif /*__WIN__ && !S_ISDIR*/

static int start_logging(MYSQL_THD thd)
{
  last_error_buf[0]= 0;
  log_write_failures= 0;

  if (output_type == OUTPUT_FILE)
  {
    char alt_path_buffer[FN_REFLEN+1+DEFAULT_FILENAME_LEN];
    struct stat *f_stat= (struct stat *)alt_path_buffer;
    const char *alt_fname= file_path;

    while (*alt_fname == ' ')
      alt_fname++;

    if (*alt_fname == 0)
    {
      /* Empty string means the default file name. */
      alt_fname= default_file_name;
    }
    else
    {
      /* See if the directory exists with the name of file_path.    */
      /* Log file name should be [file_path]/server_audit.log then. */
      if (stat(file_path, (struct stat *)alt_path_buffer) == 0 &&
          S_ISDIR(f_stat->st_mode))
      {
        size_t p_len= strlen(file_path);
        memcpy(alt_path_buffer, file_path, p_len);
        if (alt_path_buffer[p_len-1] != FN_LIBCHAR)
        {
          alt_path_buffer[p_len]= FN_LIBCHAR;
          p_len++;
        }
        memcpy(alt_path_buffer+p_len, default_file_name, DEFAULT_FILENAME_LEN);
        alt_path_buffer[p_len+DEFAULT_FILENAME_LEN]= 0;
        alt_fname= alt_path_buffer;
      }
    }

    logfile= logger_open(alt_fname, file_rotate_size,
                         rotations, file_buffer_size);

    if (logfile == NULL)
    {
      error_header();
      fprintf(stderr, "Could not create file '%s'.\n",
              alt_fname);
      logging= 0;
      my_snprintf(last_error_buf, sizeof(last_error_buf),
                  "Could not create file '%s'.", alt_fname);
      is_active= 0;
      internal_stop_logging++;
      CLIENT_ERROR(1, "SERVER AUDIT plugin can't create file '%s'.",
          MYF(ME_WARNING), alt_fname);
      internal_stop_logging--;
      return 1;
    }
    error_header();
    fprintf(stderr, "logging started to the file %s.\n", alt_fname);
    strncpy(current_log_buf, alt_fname, sizeof(current_log_buf)-1);
    current_log_buf[sizeof(current_log_buf)-1]= 0;
    log_start_file(thd);
  }
  else if (output_type == OUTPUT_SYSLOG)
  {
    openlog(syslog_ident_ptr, LOG_NOWAIT, syslog_facility_codes[syslog_facility]);
    error_header();
    fprintf(stderr, "logging started to the syslog.\n");
    strncpy(current_log_buf, "[SYSLOG]", sizeof(current_log_buf)-1);
    compile_time_assert(sizeof current_log_buf > sizeof "[SYSLOG]");
    log_config(thd, "syslog_facility", syslog_facility_names[syslog_facility]);
    log_config(thd, "syslog_ident", syslog_ident);
    log_config(thd, "syslog_info", syslog_info);
    log_config(thd, "syslog_priority", syslog_priority_names[syslog_priority]);
  }
  is_active= 1;
  return 0;
}


static int stop_logging()
{
  last_error_buf[0]= 0;
  if (output_type == OUTPUT_FILE && logfile)
  {
    logger_close(logfile);
    logfile= NULL;
  }
  else if (output_type == OUTPUT_SYSLOG)
  {
    closelog();
  }
  error_header();
  fprintf(stderr, "logging was stopped.\n");
  is_active= 0;
  return 0;
}


static int user_fits(const char *def, const char *name)
{
  if (*def == 0) /* empty def, means fits all users */
    return 1;

  return strcmp(def, name) == 0;
}


static int host_fits(const char *def, const char *host, const char *ip)
{
  const char *whost;
  long wip, ip_mask;

  maria_update_hostname(&whost, &wip, &ip_mask, def);

  return maria_compare_hostname(whost, wip, ip_mask, host, ip);
}


static struct filter_def *find_user_filter(const struct connection_info *ci)
{
  const struct user_def *cu;

  for (cu= user_list; cu; cu= cu->next)
  {
    if (user_fits(cu->name, ci->user) &&
        host_fits(cu->host, ci->host, ci->ip))
      return cu->filter;
  }

  return default_filter;
}


static int get_next_word(const char *query, char *word)
{
  int len= 0;
  char c;
  while ((c= query[len]))
  {
    if (c >= 'a' && c <= 'z')
      word[len]= 'A' + (c-'a');
    else if (c >= 'A' && c <= 'Z')
      word[len]= c;
    else if (c == '_')
      word[len]= c;
    else
      break;

    if (len++ == MAX_KEYWORD)
      return 0;
  }
  word[len]= 0;
  return len;
}


static int parse_events(struct filter_cond *f,
                        struct option_value *options, enum json_types s_type,
                        const char *s, const char *s_end)
{
  char wd[20];
  int i;
  enum json_types vt;
  const char *v;
  int v_len;

  f->mask= 0;

  if (s_type == JSV_ARRAY)
  {
    unsigned long c_mask;
    struct filter_cond **nested_cond= &f->arg_list;
    i= 0;
    for (;;)
    {
      if ((vt= json_get_array_item(s, s_end, i, &v, &v_len)) ==
          JSV_BAD_JSON)
      {
        explain_error("Bad JSON syntax for events.");
        return 1;
      }
      if (vt == JSV_NOTHING)
        break;

      i++;
      if (vt == JSV_OBJECT)
      {
        /* nested condition. Treat as 'AND'. */
        struct filter_cond *cf= make_cond(COND_AND, vt, v, v + v_len);
        if (!cf)
          return 1;

        *nested_cond= cf;
        nested_cond= &cf->next;
        continue;
      }
      c_mask= f->mask;
      if (parse_events(f, options, vt, v, v+v_len))
        return 1;
      f->mask|= c_mask;
    }
    *nested_cond= NULL;
    return 0;
  }

  if (s_type != JSV_STRING)
  {
    explain_error("Events can only be an array or a string.");
    return 1;
  }

  while (s < s_end)
  {
    while (*s == ' ')
      s++;

    if (s >= s_end)
      break;

    s+= get_next_word(s, wd);

    for (i= 0; options[i].name; i++)
    {
      if (strcasecmp(options[i].name, wd) == 0)
      {
        f->mask|= options[i].value;
        break;
      }
    }

    if (options[i].name == 0) /* Nothing found. */
    {
      explain_error("Unknown option %s.", wd);
      return 1;
    }

    while (*s == ' ' || *s == ',')
      s++;
  }

  return 0;
}


static int get_table_id(const char **s_begin, const char *s_end,
                        char *id, size_t* id_len, size_t id_len_limit)
{
  const char *s= *s_begin;

  *id_len= 0;
  if (*s == '*')
    s++;
  else if (*s == '`')
  {
    s++;
    while (s < s_end && *s != '`')
    {
      if (s >= s_end)
      {
        explain_error("Invalid table filter - no closing '`'.");
        return 1;
      }
      if (*id_len >= id_len_limit)
      {
        explain_error("Table name is too long.");
        return 1;
      }
      id[(*id_len)++]= *s++;
    }
    s++;
  }
  else
  {
    while (s < s_end &&
        ((*s >= '0' && *s <= '9') ||
         (*s >= 'a' && *s <= 'z') ||
         (*s >= 'A' && *s <= 'Z') ||
         *s == '_' || *s == '$'))
    {
      if (*id_len >= id_len_limit)
      {
        explain_error("Table name is too long.");
        return 1;
      }
      id[(*id_len)++]= *s++;
    }
  }

  *s_begin= s;
  return 0;
}


static struct table_filter_item *add_table_filter_item(
    struct table_filter *tf)
{
  struct table_filter_item *i=
    (struct table_filter_item *) malloc(sizeof(struct table_filter_item));
  if (!i)
    return NULL; 

  *tf->t_hook= i;
  tf->t_hook= &i->next;

  return i;
}


static int parse_tables_rec(struct filter_cond *f,
                            enum json_types s_type,
                            const char *s, const char *s_end, int read_table_part)
{
  int i;
  enum json_types vt;
  const char *v;
  int v_len;
  struct table_filter_item *item;

  if (s_type == JSV_ARRAY)
  {
    struct filter_cond **nested_cond= &f->arg_list;
    i= 0;
    for (;;)
    {
      if ((vt= json_get_array_item(s, s_end, i, &v, &v_len)) ==
          JSV_BAD_JSON)
      {
        explain_error("Bad JSON syntax for events.");
        return 1;
      }
      if (vt == JSV_NOTHING)
        break;

      i++;
      if (vt == JSV_OBJECT)
      {
        /* nested condition. Treat as 'AND'. */
        struct filter_cond *cf= make_cond(COND_OR, vt, v, v + v_len);
        if (!cf)
          return 1;

        *nested_cond= cf;
        nested_cond= &cf->next;
        continue;
      }
      if (parse_tables_rec(f, vt, v, v+v_len, read_table_part))
        return 1;
    }
    *nested_cond= NULL;
    return 0;
  }

  if (s_type != JSV_STRING)
  {
    explain_error("Table filter can only be an array or a string.");
    return 1;
  }

  item= add_table_filter_item(&f->tables);
  if (!item)
    return 1;

  if (get_table_id(&s, s_end, item->db, &item->db_len, sizeof(item->db)))
    return 1;
  
  if (read_table_part)
  {
    if (s >= s_end || *s != '.')
    {
      explain_error("Table filter has the form of database_name.table_name.");
      return 1;
    }

    s++;
    if (get_table_id(&s, s_end, item->name, &item->name_len, sizeof(item->name)))
      return 1;
  }
  else
    item->name_len= 0;

  return 0;
}


static int parse_tables(struct filter_cond *f, enum json_types s_type,
                        const char *s, const char *s_end)
{
  f->tables.n_items= 0;
  f->tables.t_hook= &f->tables.t_list;
  if (parse_tables_rec(f, s_type, s, s_end, TRUE))
    return 1;

  *f->tables.t_hook= NULL;
  return 0;
}


static int parse_databases(struct filter_cond *f, enum json_types s_type,
                           const char *s, const char *s_end)
{
  f->tables.n_items= 0;
  f->tables.t_hook= &f->tables.t_list;
  if (parse_tables_rec(f, s_type, s, s_end, FALSE))
    return 1;

  *f->tables.t_hook= NULL;
  return 0;
}
static int filter_query_type(const char *query, struct sa_keyword *kwd);

static int filter_table_match(struct filter_cond *c,
    MYSQL_CONST_LEX_STRING *db, MYSQL_CONST_LEX_STRING *name)
{
  struct table_filter_item *i= c->tables.t_list;

  for (; i; i= i->next)
  {
    if (i->db_len > 0)
    {
      if (i->db_len != db->length ||
          strncmp(i->db, db->str, db->length) != 0)
        continue;
    }

    if (i->name_len == 0 ||
        (i->name_len == name->length &&
         strncmp(i->name, name->str, name->length) == 0))
      return 1;
  }
  return 0;
}


static int check_query_tables(struct connection_info *ci, struct filter_cond *c)
{
  switch (ci->event_type)
  {
  case EVENT_QUERY:
  {
#define tables_on_stack 20 /* Should be enough for most queries. */
    MYSQL_CONST_LEX_STRING names[tables_on_stack];
    size_t n_tables, c_table;

    n_tables= thd_query_table_list(ci->thd, names, tables_on_stack);
    for (c_table=0; c_table+1 < n_tables; c_table+= 2)
    {
      if (filter_table_match(c, names+c_table, names+c_table+1))
        return 1;
    }
    return 0;
  }

  case EVENT_TABLE:
    return filter_table_match(c, &ci->db, &ci->table);

  default:
    break;
  }

  return 1;
}


static int any_fits(struct connection_info *ci, struct filter_cond *f);

static const char *skip_set_statement(const char *query)
{
    if (filter_query_type(query, keywords_to_skip))
    {
      char fword[MAX_KEYWORD + 1];
      int len;
      do
      {
        len= get_next_word(query, fword);
        query+= len ? len : 1;
        if (len == 3 && strncmp(fword, "FOR", 3) == 0)
          break;
      } while (*query);

      if (*query == 0)
        return 0;
    }
    return query;
}


static int int_do_filter(struct connection_info *ci, struct filter_cond *c)
{
  int mask= 1;
  struct filter_cond *cf;
  const char *query;

  switch (c->func)
  {
  case COND_TRUE:
    return 1;
  case COND_FALSE:
    return 0;
  case COND_OR_NOT:
  case COND_OR:
    mask= c->func == COND_OR;
    if (!c->arg_list)
      return mask; /* No arguments means TRUE. */

    for (cf= c->arg_list; cf; cf= cf->next)
    {
      if (int_do_filter(ci, cf))
        return mask;
    }
    return !mask;

  case COND_AND:
  case COND_AND_NOT:
    mask= c->func == COND_AND_NOT;
    for (cf= c->arg_list; cf; cf= cf->next)
    {
      if (!int_do_filter(ci, cf))
        return mask;
    }
    return !mask;

  case COND_EVENT:
    if (!(ci->event_type & c->mask))
      return 0;

    if (!any_fits(ci, c->arg_list))
      return 0;

    query= ci->query;

    if (query && ci->event_type == EVENT_QUERY && c->query_mask)
    {
      const char *orig_query= query;

      if (!(query= skip_set_statement(query)))
        return 0;

      if (c->query_mask & EVENT_OPT_QUERY_DDL)
      {
        if (!filter_query_type(query, not_ddl_keywords) &&
            filter_query_type(query, ddl_keywords))
          goto do_log_query;
      }
      if (c->query_mask & EVENT_OPT_QUERY_DML)
      {
        if (filter_query_type(query, dml_keywords))
          goto do_log_query;
      }
      if (c->query_mask & EVENT_OPT_QUERY_DML_WRITE)
      {
        if (filter_query_type(query, dml_no_select_keywords))
          goto do_log_query;
      }
      if (c->query_mask & EVENT_OPT_QUERY_DML_READ)
      {
        if (filter_query_type(query, dml_keywords) &&
            !filter_query_type(query, dml_no_select_keywords))
          goto do_log_query;
      }
      if (c->query_mask & EVENT_OPT_QUERY_DCL)
      {
        if (filter_query_type(query, dcl_keywords))
          goto do_log_query;
      }

      return 0;
do_log_query:
      query= orig_query;
    }
    break;

  case COND_EVENT_QUERY:
    if (ci->event_type != EVENT_QUERY)
      return 0;

    if (!any_fits(ci, c->arg_list))
      return 0;

    if (c->mask == QUERY_OPT_ALL)
      return 1;

    query= ci->query;
    {
      const char *orig_query= query;

      if (filter_query_type(query, keywords_to_skip))
      {
        char fword[MAX_KEYWORD + 1];
        int len;
        do
        {
          len= get_next_word(query, fword);
          query+= len ? len : 1;
          if (len == 3 && strncmp(fword, "FOR", 3) == 0)
            break;
        } while (*query);

        if (*query == 0)
          return 0;
      }

      if (c->mask & QUERY_OPT_DDL)
      {
        if (!filter_query_type(query, not_ddl_keywords) &&
            filter_query_type(query, ddl_keywords))
          goto do_log_query_2;
      }
      if (c->mask & QUERY_OPT_DML)
      {
        if (filter_query_type(query, dml_keywords))
          goto do_log_query_2;
      }
      if (c->mask & QUERY_OPT_DML_WRITE)
      {
        if (filter_query_type(query, dml_no_select_keywords))
          goto do_log_query_2;
      }
      if (c->mask & QUERY_OPT_DML_READ)
      {
        if (filter_query_type(query, dml_keywords) &&
            !filter_query_type(query, dml_no_select_keywords))
          goto do_log_query_2;
      }
      if (c->mask & QUERY_OPT_DCL)
      {
        if (filter_query_type(query, dcl_keywords))
          goto do_log_query_2;
      }

      return 0;
do_log_query_2:
      query= orig_query;
    }
    break;

  case COND_EVENT_TABLE:
    if (ci->event_type != EVENT_TABLE)
      return 0;

    if (!any_fits(ci, c->arg_list))
      return 0;

    switch (ci->event_subclass)
    {
    case MYSQL_AUDIT_TABLE_LOCK:
      if (ci->read_only)
        return c->mask & TABLE_OPT_READ;
      return c->mask & TABLE_OPT_WRITE;

    case MYSQL_AUDIT_TABLE_CREATE:
      return c->mask & TABLE_OPT_CREATE;

    case MYSQL_AUDIT_TABLE_DROP:
      return c->mask & TABLE_OPT_DROP;

    case MYSQL_AUDIT_TABLE_RENAME:
      return c->mask & TABLE_OPT_RENAME;

    case MYSQL_AUDIT_TABLE_ALTER:
      return c->mask & TABLE_OPT_ALTER;
    default:
      return 1;
    }
    break;

  case COND_EVENT_CONNECT:
    if (ci->event_type != EVENT_CONNECT)
      return 0;

    switch (ci->event_subclass)
    {
    case MYSQL_AUDIT_CONNECTION_CONNECT:
      return c->mask & (ci->error_code ? CONNECT_OPT_FAILED_CONNECT :
                                         CONNECT_OPT_CONNECT);
    case MYSQL_AUDIT_CONNECTION_DISCONNECT:
      return c->mask & CONNECT_OPT_DISCONNECT;
    case MYSQL_AUDIT_CONNECTION_CHANGE_USER:
      return c->mask & CONNECT_OPT_CHANGE_USER;
    default:;
    };
    break;

  case COND_LOGGING:
    return c->mask;

  case COND_TABLES:
  case COND_DATABASES:
    if (!any_fits(ci, c->arg_list))
      return 0;
    return check_query_tables(ci, c);

  case COND_TABLES_IGNORE:
    if (!any_fits(ci, c->arg_list))
      return 0;
    if (ci->event_type == EVENT_QUERY || ci->event_type == EVENT_TABLE)
      return !check_query_tables(ci, c);
    return 1;
  default:
    break;
  };

  return 1;
}


static int any_fits(struct connection_info *ci, struct filter_cond *f)
{
  if (!f)
    return 1;

  for (; f; f= f->next)
  {
    if (int_do_filter(ci, f))
      return 1;
  }
  return 0;
}


static int do_filter(struct connection_info *ci)
{
  struct filter_def *f= find_user_filter(ci);
  if (!f)
    return 1;

  return int_do_filter(ci, f->rule);
}


#define SAFE_STRLEN(s) (s ? strlen(s) : 0)
static char empty_str[1]= { 0 };


static int is_space(char c)
{
  return c == ' ' || c == '\r' || c == '\n' || c == '\t';
}


#define SKIP_SPACES(str) \
do { \
  while (is_space(*str)) \
    ++str; \
} while(0)


#define ESC_MAP_SIZE 0x60
static const char esc_map[ESC_MAP_SIZE]=
{
  0, 0, 0, 0, 0, 0, 0, 0, 'b', 't', 'n', 0, 'f', 'r', 0, 0,
  0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
  0, 0, 0, 0, 0, 0, 0, '\'', 0, 0, 0, 0, 0, 0, 0, 0,
  0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
  0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
  0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, '\\', 0, 0, 0
};

static const char esc_map_json[ESC_MAP_SIZE]=
{
  0, 0, 0, 0, 0, 0, 0, 0, 'b', 't', 'n', 0, 'f', 'r', 0, 0,
  0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
  0, 0, '"',0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
  0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
  0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
  0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, '\\',0, 0, 0
};


static char escaped_char(char c)
{
  if (log_format == LOG_FORMAT_JSON)
  {
    return ((unsigned char)c) >= ESC_MAP_SIZE ? 0 : esc_map_json[(unsigned char)c];
  }

  /* Non-JSON modes should use the standard escape map */
  return ((unsigned char)c) >= ESC_MAP_SIZE ? 0 : esc_map[(unsigned char)c];
}

static size_t escape_string(const char *str, size_t len, char *buf, size_t buf_len)
{
  if (!buf || buf_len == 0)
    return 0;

  if (!str || len == 0)
    {
      *buf = '\0';
      return 0;
    }

  const char *src = str;
  const char *end = str + len;
  char *dst = buf;
  char *dst_end = buf + buf_len - 1; /* Reserve 1 byte for null terminator '\0' */

  while (src < end && dst < dst_end)
  {
    unsigned char c = (unsigned char)*src;
    char esc = escaped_char(c);

    if (esc)
    {
      if (dst + 1 >= dst_end)
        break;
      *dst++ = '\\';
      *dst++ = esc;
      src++;
    }
    else if (c < 0x20)
    {
      if (dst + 6 >= dst_end)
        break;
      dst += my_snprintf(dst, 7, "\\u00%02x", c);
      src++;
    }
    else if (c >= 0x80)
    {
      /* Check for valid UTF-8 multi-byte sequence length */
      size_t char_len = 0;
      if ((c & 0xE0) == 0xC0) char_len = 2;
      else if ((c & 0xF0) == 0xE0) char_len = 3;
      else if ((c & 0xF8) == 0xF0) char_len = 4;

      int valid_utf8 = 0;
      if (char_len > 0 && (size_t)(end - src) >= char_len)
      {
        valid_utf8 = 1;
        for (size_t i = 1; i < char_len; i++)
        {
          if (((unsigned char)src[i] & 0xC0) != 0x80)
          {
            valid_utf8 = 0;
            break;
          }
        }
      }

      if (valid_utf8)
      {
        /* Copy valid multi-byte UTF-8 character as-is */
        if (dst + char_len > dst_end)
          break;
        for (size_t i = 0; i < char_len; i++)
          *dst++ = *src++;
      }
      else
      {
        /* Escape invalid/non-UTF8 high bytes as \u00XX */
        if (dst + 6 >= dst_end)
          break;
        dst += my_snprintf(dst, 7, "\\u00%02x", c);
        src++;
      }
    }
    else
    {
      *dst++ = (char)c;
      src++;
    }
  }

  *dst = '\0';
  return (size_t)(dst - buf);
}


/**
  Write to the log
*/

static int write_log(const char *message, size_t len) noexcept
{
#if defined _WIN32 || !defined SUX_LOCK_GENERIC
  DBUG_ASSERT(lock_operations.is_locked_or_waiting());
#endif
  int result= 0;

  if (output_type == OUTPUT_FILE)
  {
    if (logfile)
    {
      if (!(is_active= (logger_write(logfile, message, len) == (int) len)))
      {
        ++log_write_failures;
        result= 1;
      }
    }
  }
  else if (output_type == OUTPUT_SYSLOG)
  {
    syslog(syslog_facility_codes[syslog_facility] |
           syslog_priority_codes[syslog_priority],
           "%s %.*s", syslog_info, (int)len, message);
  }
  return result;
}


/**
  Write to the log, acquiring the lock.
*/

static int writeln_and_lock(char *message, size_t len) noexcept
{
  message[len++]= '\n';
  lock_operations.rd_lock();
  int result= write_log(message, len);
  lock_operations.rd_unlock();
  return result;
}

static void fix_string_if_needed(MYSQL_THD thd, const char *field_name,
                                       const char *str, unsigned int *str_len,
                                       unsigned int max_len)
{
  unsigned int original_len = *str_len;
  unsigned int i = 0;
  unsigned int last_valid = 0;

  /* cap it to the maximum length limit */
  if (*str_len > max_len)
  {
    *str_len = max_len;
  }

  /*
    Scan forward to ensure it ends on a valid
    multi byte character boundary.
  */
  while (i < *str_len && str && str[i] != '\0')
  {
    unsigned char c = (unsigned char)str[i];
    unsigned int char_len = 1;

    if (c >= 0xC2 && c <= 0xDF)
      char_len = 2;
    else if (c >= 0xE0 && c <= 0xEF)
      char_len = 3;
    else if (c >= 0xF0 && c <= 0xF4)
      char_len = 4;

    if (i + char_len > *str_len)
      break;

    i += char_len;
    last_valid = i;
  }
  *str_len = last_valid;

  if (original_len > *str_len)
  {
    internal_stop_logging++;
    CLIENT_ERROR(1, "Audit log field %s was truncated to fit the character limit.",
                 MYF(ME_WARNING), field_name);
    internal_stop_logging--;
  }

  return;
}


static size_t log_header(MYSQL_THD thd, char *message, size_t message_len,
                      time_t *ts,
                      const char *serverhost, unsigned int serverhost_len,
                      const char *username, unsigned int username_len,
                      const char *host, unsigned int host_len,
                      const char *userip, unsigned int userip_len,
                      unsigned int connection_id, unsigned int port,
                      long long query_id, const char *operation)
{
  struct tm tm_time;
  char curr_timestamp[MAX_TIMESTAMP_LEN+1];
  LEX_STRING res= {curr_timestamp, 0};
  MYSQL_TIME local_TIME;
  char port_str[16];

  /* Buffers for JSON-escaped string fields */
  char esc_serverhost[2*HOSTNAME_LENGTH];
  char esc_username[2*USERNAME_CHAR_LENGTH];
  char esc_host[2*USERNAME_CHAR_LENGTH];
  char esc_timestamp[MAX_TIMESTAMP_LEN * 2 + 1];

  memset(curr_timestamp, 0, sizeof(curr_timestamp));

  if (host_len == 0 && userip_len != 0)
  {
    host_len= userip_len;
    host= userip;
  }

  if (port == 0)
  {
    strncpy(port_str, "unavailable", sizeof(port_str) - 1);
    port_str[sizeof(port_str) - 1] = '\0';
  }
  else
  {
    my_snprintf(port_str, sizeof(port_str), "%u", port);
  }

  fix_string_if_needed(thd, "Serverhost", serverhost,
                       &serverhost_len, HOSTNAME_LENGTH - 1);
  fix_string_if_needed(thd, "Username", username,
                       &username_len, USERNAME_CHAR_LENGTH - 1);
  fix_string_if_needed(thd, "Host", host, &host_len,
                       USERNAME_CHAR_LENGTH - 1);

  /* Escape string fields outside output_type checks so they're always initialized for JSON */
  if (log_format == LOG_FORMAT_JSON)
  {
    escape_string(serverhost ? serverhost : "", serverhost ? serverhost_len : 0,
                  esc_serverhost, sizeof(esc_serverhost));

    escape_string(username ? username : "", username ? username_len : 0,
                  esc_username, sizeof(esc_username));

    escape_string(host ? host : "", host ? host_len : 0,
                  esc_host, sizeof(esc_host));
  }

  if (output_type == OUTPUT_SYSLOG)
  {
    if (log_format == LOG_FORMAT_JSON)
      return my_snprintf(message, message_len,
                         "{\"serverhost\":\"%s\","
                         "\"username\":\"%s\","
                         "\"host\":\"%s\","
                         "\"port\":\"%s\","
                         "\"connection_id\":%d,"
                         "\"query_id\":%lld,"
                         "\"operation\":\"%s\"}",
                         esc_serverhost,
                         esc_username,
                         esc_host,
                         port_str,
                         connection_id,
                         query_id,
                         operation ? operation : "");
    else
      return my_snprintf(message, message_len,
                         "%.*s,%.*s,%.*s:%s,%d,%lld,%s",
                         serverhost_len, serverhost,
                         username_len, username,
                         host_len, host, port_str,
                         connection_id, query_id, operation);
  }

  (void) localtime_r(ts, &tm_time);
  thd_gmt_sec_to_TIME(0, &local_TIME, (my_time_t)(*ts));
  local_TIME.second_part= thd_query_start_sec_part(thd);
  /*
    passing the curr_timestamp buffer as part of res,
    to get current time result from make_date_time().
  */
  get_time_info(0, ts_format, strlen(ts_format), &local_TIME,
                0, &res, sizeof(curr_timestamp));

  if (log_format == LOG_FORMAT_JSON)
  {
    escape_string(curr_timestamp, strlen(curr_timestamp),
                  esc_timestamp, sizeof(esc_timestamp));

    return my_snprintf(message, message_len,
                       "{\"timestamp\":\"%s\","
                       "\"serverhost\":\"%s\","
                       "\"username\":\"%s\","
                       "\"host\":\"%s\","
                       "\"port\":\"%s\","
                       "\"connection_id\":%u,"
                       "\"query_id\":%lld,"
                       "\"operation\":\"%s\"}",
                       esc_timestamp,
                       esc_serverhost,
                       esc_username,
                       esc_host,
                       port_str,
                       connection_id,
                       query_id,
                       operation ? operation : "");
  }
  else
  {
    return my_snprintf(message, message_len,
                       "%s,%.*s,%.*s,%.*s:%s,%d,%lld,%s",
                       res.str,
                       serverhost_len, serverhost,
                       username_len, username,
                       host_len, host, port_str,
                       connection_id, query_id, operation);
  }
}

static int log_config(MYSQL_THD thd, const char *var_name, const char *value)
{
  time_t ctime;
  size_t csize;
  char message[8192];
  char esc_db[1024];
  char esc_value[4096];
  
  const char *user= 0;
  const char *host= 0;
  const char *ip= 0;
  const char *db= 0;
  uint db_len= 0;
  int status= 0;
  unsigned long id= 0;

#if !defined _WIN32 && !defined SUX_LOCK_GENERIC
  DBUG_ASSERT(lock_operations.is_locked());
#endif

  if (!logging)
    return 0;

  (void) time(&ctime);

  if (thd)
  {
    LEX_CSTRING *dbs= thd_current_db(thd);
    if (dbs)
    {
      db= dbs->str;
      db_len= (uint) dbs->length;
    }
    user= thd_user_name(thd);
    host= thd_client_host(thd);
    ip= thd_client_ip(thd);
    status= thd_current_status(thd);
    id= thd_get_thread_id(thd);
  }

  if (!user) user= "";
  if (!host) host= "";
  if (!ip) ip= "";
  if (!db) db= "";

  csize= log_header(thd, message, sizeof(message) - 1, &ctime,
                    servhost, servhost_len, user, (uint) strlen(user),
                    host, (uint) strlen(host), ip, (uint) strlen(ip), id, 0, 0,
                    "AUDIT_CONFIG");

  if (log_format == LOG_FORMAT_JSON)
  {
    if (csize > 0 && message[csize - 1] == '}')
      csize--;

    escape_string(db ? db : "", db_len, esc_db, sizeof(esc_db));
    escape_string(value ? value : "", value ? strlen(value) : 0, esc_value, sizeof(esc_value));

    csize += my_snprintf(message + csize, sizeof(message) - 1 - csize,
                         ",\"database\":\"%s\",\"%s\":\"%s\",\"status\":%d}\n",
                         esc_db,
                         var_name ? var_name : "",
                         esc_value,
                         status);
  }
  else
  {
    csize+= my_snprintf(message + csize, sizeof(message) - 1 - csize,
                        ",%.*s,%s=%s,%d\n", (int) db_len, db, var_name ? var_name : "", value ? value : "", status);
  }

  return write_log(message, csize);
}

static int log_uint_config(MYSQL_THD thd,
                           const char *var_name, unsigned long long value)
{
  char ui_buf[30];
  my_snprintf(ui_buf, sizeof(ui_buf), "%llu", value);
  return log_config(thd, var_name, ui_buf);
}


static int log_proxy(MYSQL_THD thd,
                     const struct connection_info *cn,
                     const struct mysql_event_connection *event)
                   
{
  time_t ctime;
  size_t csize;
  char message[8192];

  size_t proxy_user_len;
  const char *proxy_user= thd_priv_user(thd, &proxy_user_len);
  size_t proxy_host_len;
  const char *proxy_host= thd_priv_host(thd, &proxy_host_len);
  
  char esc_database[1024];
  char esc_proxy_user[1024];
  char esc_proxy_host[1024];

  (void) time(&ctime);
  csize= log_header(thd, message, sizeof(message)-1, &ctime,
                    servhost, servhost_len,
                    cn->user, cn->user_len,
                    cn->host, cn->host_len,
                    cn->ip, cn->ip_len,
                    cn->thread_id, cn->port,
                    0, "PROXY_CONNECT");
  if (log_format == LOG_FORMAT_JSON)
  {
    escape_string(cn->db.str ? cn->db.str : "", (unsigned int) cn->db.length,
                  esc_database, sizeof(esc_database));
    escape_string(proxy_user ? proxy_user : "", (unsigned int) proxy_user_len,
                  esc_proxy_user, sizeof(esc_proxy_user));
    escape_string(proxy_host ? proxy_host : "", (unsigned int) proxy_host_len,
                  esc_proxy_host, sizeof(esc_proxy_host));

    if (csize > 0 && message[csize - 1] == '}')
      csize--;

    csize += my_snprintf(message + csize,
                         sizeof(message) - 1 - csize,
                        ",\"database\":\"%s\","
                         "\"proxy_user\":\"%s\","
                         "\"proxy_host\":\"%s\","
                        "\"status\":%d}",
                         esc_database,
                         esc_proxy_user,
                         esc_proxy_host,
                         event->status);
  }
  else
  {
    csize+= my_snprintf(message+csize, sizeof(message) - 1 - csize,
      ",%.*s,`%.*s`@`%.*s`,%d", (int)cn->db.length, cn->db.str,
                       (int)proxy_user_len, proxy_user,
                      (int)proxy_host_len, proxy_host,
                      event->status);
  }
  return writeln_and_lock(message, csize);
}


static size_t create_tls_obj(const struct mysql_event_connection *ev, char *obj_str, size_t len) {
  size_t obj_len;

  obj_len= 0;
  memset(obj_str, 0, len);
  if (ev->tls_version_length > 0) {
    obj_len= my_snprintf(obj_str, len,
      "%.*s", ev->tls_version_length, ev->tls_version);
  }
  return obj_len;
}

static int log_connection(MYSQL_THD thd, const struct connection_info *cn,
                          const struct mysql_event_connection *event,
                          const char *type,
                          const char *qwe_string)
{
  time_t ctime;
  size_t csize;
  char message[8192];
  size_t obj_len;
  char tls_obj[32];
  char esc_database[1024];
  char esc_qwe_string[1024];

  (void) time(&ctime);
  csize= log_header(thd, message, sizeof(message)-1, &ctime,
                    servhost, servhost_len,
                    cn->user, cn->user_len,
                    cn->host, cn->host_len,
                    cn->ip, cn->ip_len,
                    cn->thread_id, cn->port, 0, type);
  obj_len= create_tls_obj(event, tls_obj, sizeof(tls_obj));

  if (log_format == LOG_FORMAT_JSON)
  {
    escape_string(cn->db.str ? cn->db.str : "", (unsigned int) cn->db.length,
                  esc_database, sizeof(esc_database));
    escape_string(qwe_string ? qwe_string : "", qwe_string ? strlen(qwe_string) : 0,
                  esc_qwe_string, sizeof(esc_qwe_string));

    if (csize > 0 && message[csize - 1] == '}')
      csize--;

    if (qwe_string && qwe_string[0])
    {
      csize += my_snprintf(message + csize, sizeof(message) - 1 - csize,
                           ",\"database\":\"%s\","
                           "\"info\":\"%s\","
                           "\"tls_version\":\"%.*s\","
                           "\"status\":%d}",
                           esc_database,
                           esc_qwe_string,
                           (int) obj_len, tls_obj,
                           event->status);
    }
    else
    {
      csize += my_snprintf(message + csize, sizeof(message) - 1 - csize,
                           ",\"database\":\"%s\","
                           "\"tls_version\":\"%.*s\","
                           "\"status\":%d}",
                           esc_database,
                           (int) obj_len, tls_obj,
                           event->status);
    }
  }
  else
  {
    if (qwe_string && qwe_string[0])
    {
      csize += my_snprintf(message + csize, sizeof(message) - 1 - csize,
                           ",%.*s,%s,%.*s,%d",
                           (int) cn->db.length, cn->db.str,
                           qwe_string,
                           (int) obj_len, tls_obj,
                           event->status);
    }
    else
    {
      csize += my_snprintf(message + csize, sizeof(message) - 1 - csize,
                           ",%.*s,%.*s,%d",
                           (int) cn->db.length, cn->db.str,
                           (int) obj_len, tls_obj,
                           event->status);
    }
  }
  return writeln_and_lock(message, csize);
}


static int log_connection_event(MYSQL_THD thd, const struct mysql_event_connection *event,
                                const char *type)
{
  time_t ctime;
  size_t csize;
  char message[8192];
  char tls_obj[32];
  size_t obj_len;
  char esc_database[1024];

  (void) time(&ctime);
  csize= log_header(thd, message, sizeof(message)-1, &ctime,
                    servhost, servhost_len,
                    event->user, event->user_length,
                    event->host, event->host_length,
                    event->ip, event->ip_length,
                    event->thread_id, event->port, 0, type);
  obj_len= create_tls_obj(event, tls_obj, sizeof(tls_obj));

  if (log_format == LOG_FORMAT_JSON)
  {
    escape_string(event->database.str ? event->database.str : "", 
                  (unsigned int) event->database.length,
                  esc_database, sizeof(esc_database));

    if (csize > 0 && message[csize - 1] == '}')
      csize--;

    csize += my_snprintf(message + csize, sizeof(message) - 1 - csize,
                         ",\"database\":\"%s\","
                         "\"tls_version\":\"%.*s\","
                         "\"status\":%d}",
                         esc_database,
                         (int) obj_len, tls_obj,
                         event->status);
  }
  else
  {
    csize += my_snprintf(message + csize, sizeof(message) - 1 - csize,
                         ",%.*s,%.*s,%d",
                         (int) event->database.length, event->database.str,
                         (int) obj_len, tls_obj,
                         event->status);
  }
  return writeln_and_lock(message, csize);
}


/*
  Replace "password" with "*****" in

  <word1> <maybe spaces> <word2> <maybe spaces> "password"

  if <word2> is 0

  <word1> <maybe spaces> "password"

  or

  <word0> <maybe spaces> <chr0> <maybe any characters> "password"

  if <chr0> is 0

  <word0> <maybe any characters> "password"

  NOTE: there can be " or ' around the password, the words are case
  insensitive.
*/

static size_t escape_string_hide_passwords(const char *str, unsigned int len,
    char *result, size_t result_len,
    const char *word1, size_t word1_len,
    const char *word2, size_t word2_len,
    const char *word0, size_t word0_len,
    char chr0)
{
  const char *res_start= result;
  const char *res_end= result + result_len - 2;
  size_t d_len;
  char b_char;

  while (len)
  {
    int word1_found= (word1 && len > word1_len + 1 &&
                      strncasecmp(str, word1, word1_len) == 0);
    int word0_found= (word0 && len > word0_len + 1 &&
                      strncasecmp(str, word0, word0_len) == 0);
    if (word1_found || word0_found)
    {
      const char *next_s;
      size_t c;

      if (word0_found)
      {
        next_s= str + word0_len;
        if (chr0)
        {
          SKIP_SPACES(next_s);
          if (len < (size_t)(next_s - str) + 1 + 1 ||
              next_s[0] != chr0)
            goto no_password;
          next_s++;
        }
        while (*next_s && *next_s != '\'' && *next_s != '"')
          ++next_s;
      }
      else
      {
        next_s= str + word1_len;
        if (word2)
        {
          SKIP_SPACES(next_s);
          if (len < (next_s - str) + word2_len + 1 ||
              strncasecmp(next_s, word2, word2_len) != 0)
            goto no_password;
          next_s+= word2_len;
        }

        while (*next_s && *next_s != '\'' && *next_s != '"')
          ++next_s;
      }

      d_len= next_s - str;
      if (result + d_len + 5 > res_end)
        break;

      for (c=0; c<d_len; c++)
        result[c]= is_space(str[c]) ? ' ' : str[c];

      if (*next_s)
      {
        memmove(result + d_len, "*****", 5);
        result+= d_len + 5;
        b_char= *next_s++;
        while (*next_s)
        {
          if (*next_s == b_char)
          {
            ++next_s;
            break;
          }
          if (*next_s == '\\')
          {
            if (next_s[1])
              next_s++;
          }
          next_s++;
        }
      }
      else
        result+= d_len;

      c= next_s - str;
      len= (c > len) ? 0:(uint) (len - c);
      str= next_s;
      continue;
    }
no_password:
    if (result >= res_end)
      break;
    if ((b_char= escaped_char(*str)))
    {
      if (result+1 >= res_end)
        break;
      *(result++)= '\\';
      *(result++)= b_char;
    }
    else if (is_space(*str))
      *(result++)= ' ';
    else
      *(result++)= *str;
    str++;
    len--;
  }
  *result= 0;
  return result - res_start;
}


static int filter_query_type(const char *query, struct sa_keyword *kwd)
{
  int qwe_in_list;
  char fword[MAX_KEYWORD + 1], nword[MAX_KEYWORD + 1];
  int len, nlen= 0;
  const struct sa_keyword *l_keywords;
  if (!query)
    return SQLCOM_NOTHING;

  while (*query && (is_space(*query) || *query == '(' || *query == '/'))
  {
    /* comment handling */
    if (*query == '/' && query[1] == '*')
    {
      if (query[2] == '!')
      {
        query+= 3;
        while (*query >= '0' && *query <= '9')
          query++;
        continue;
      }
      query+= 2;
      while (*query)
      {
        if (*query=='*' && query[1] == '/')
        {
          query+= 2;
          break;
        }
        query++;
      }
      continue;
    }
    query++;
  }

  qwe_in_list= SQLCOM_NOTHING;
  if (!(len= get_next_word(query, fword)))
    goto not_in_list;
  query+= len+1;

  l_keywords= kwd;
  while (l_keywords->length)
  {
    if (l_keywords->length == len && strncmp(l_keywords->wd, fword, len) == 0)
    {
      if (l_keywords->next)
      {
        if (nlen == 0)
        {
          while (*query && is_space(*query))
            query++;
          nlen= get_next_word(query, nword);
        }
        if (filter_query_type(query, l_keywords->next) == SQLCOM_NOTHING)
          goto do_loop;
      }

      qwe_in_list= l_keywords->type;
      break;
    };
do_loop:
    l_keywords++;
  }

not_in_list:
  return qwe_in_list;
}


static int log_query(MYSQL_THD thd, struct connection_info *cn)
{
  size_t csize;
  char message_loc[2048];
  char *message= message_loc;
  size_t message_size= sizeof(message_loc);
  char *escaped_buffer;
  size_t escaped_buffer_size;
  int result;
  unsigned int query_len;
  char *big_buffer= NULL;
  char esc_database[NAME_LEN * 2 + 1];

  csize= log_header(thd, message, message_size-1, &cn->query_time,
                    servhost, servhost_len,
                    cn->user, cn->user_len,
                    cn->host, cn->host_len,
                    cn->ip, cn->ip_len,
                    cn->thread_id, cn->port, cn->query_id, "QUERY");

  if (log_format == LOG_FORMAT_JSON)
  {
    escape_string(cn->db.str ? cn->db.str : "", (unsigned int) cn->db.length,
                  esc_database, sizeof(esc_database));

    /* Safe overwrite of the closing brace */
   if (csize > 0 && message[csize - 1] == '}')
      csize--;

    csize += my_snprintf(message + csize, message_size - 1 - csize,
                         ",\"database\":\"%s\",\"query\":\"",
                         esc_database);
  }
  else
  {
    csize+= my_snprintf(message+csize, message_size - 1 - csize,
      ",%.*s,\'", (int) cn->db.length, cn->db.str);
  }
  query_len= cn->query_len;
  if (query_log_limit > 0 && query_len > query_log_limit)
    query_len= query_log_limit;

  if (csize + query_len * 6 + 64 > message_size)
  {
    size_t required_space= query_len * 6 + csize + 64;
    size_t big_buffer_alloced= (required_space + AUDIT_ALLOC_MASK) & ~AUDIT_ALLOC_MASK;
    if (!(big_buffer= static_cast<char*>(malloc(big_buffer_alloced))))
      return 0;

    memcpy(big_buffer, message, csize);
    message= big_buffer;
    message_size= big_buffer_alloced;
  }

  escaped_buffer= message + csize;
  escaped_buffer_size= message_size - csize - 64;
  if (query_log_limit > 0 && escaped_buffer_size > query_log_limit+2)
    escaped_buffer_size= query_log_limit+2;

  switch (filter_query_type(skip_set_statement(cn->query), passwd_keywords))
  {
    case SQLCOM_GRANT:
    case SQLCOM_CREATE_USER:
    case SQLCOM_ALTER_USER:
      csize+= escape_string_hide_passwords(cn->query, query_len,
                                           escaped_buffer, escaped_buffer_size,
                                           "IDENTIFIED", 10, "BY", 2,
                                           "PASSWORD", 8, '(');
      break;
    case SQLCOM_CHANGE_MASTER:
      csize+= escape_string_hide_passwords(cn->query, query_len,
                                           escaped_buffer, escaped_buffer_size,
                                           "MASTER_PASSWORD", 15, "=", 1,
                                           0, 0, 0);
      break;
    case SQLCOM_CREATE_SERVER:
    case SQLCOM_ALTER_SERVER:
      csize+= escape_string_hide_passwords(cn->query, query_len,
                                           escaped_buffer, escaped_buffer_size,
                                           "PASSWORD", 8, NULL, 0,
                                           0, 0, 0);
      break;
    case SQLCOM_SET_OPTION:
      csize+= escape_string_hide_passwords(cn->query, query_len,
                                           escaped_buffer, escaped_buffer_size,
                                           NULL, 0, NULL, 0,
                                           "=", 1, 0);
      break;
    default:
      csize+= escape_string(cn->query, query_len,
                               escaped_buffer, escaped_buffer_size); 
      break;
  }
  if (log_format == LOG_FORMAT_JSON)
  {
    csize += my_snprintf(message + csize, message_size - 1 - csize,
                         "\",\"error\":%d}",
                        cn->error_code);
  }
  else
  {
     csize+= my_snprintf(message+csize, message_size - 1 - csize,
                      "\',%d", cn->error_code);
  }
  result= writeln_and_lock(message, csize);

  if (cn->sync_statement && output_type == OUTPUT_FILE && logfile)
  {
    cn->sync_statement= FALSE;
    (void) logger_sync(logfile);
  }

  if (big_buffer)
    free(big_buffer);

  return result;
}

static int log_table(MYSQL_THD thd, struct connection_info *cn, const char *type)
{
  size_t csize;
  char message[8192];
  time_t ctime;
  char esc_database[1024];
  char esc_table[1024];

  (void) time(&ctime);
  csize= log_header(thd, message, sizeof(message)-1, &ctime,
                    servhost, servhost_len,
                    cn->user, cn->user_len,
                    cn->host, cn->host_len,
                    cn->ip, cn->ip_len,
                    cn->thread_id, cn->port, cn->query_id, type);

  if (log_format == LOG_FORMAT_JSON)
  {
    escape_string(cn->db.str ? cn->db.str : "", (unsigned int)cn->db.length,
                  esc_database, sizeof(esc_database));
    escape_string(cn->table.str ? cn->table.str : "", (unsigned int)cn->table.length,
                  esc_table, sizeof(esc_table));

    if (csize > 0 && message[csize-1] == '}')
      csize--;

    csize += my_snprintf(message + csize, sizeof(message) - 1 - csize,
                         ",\"database\":\"%s\",\"table\":\"%s\"}",
                         esc_database, esc_table);
  }
  else
  {
    csize+= my_snprintf(message+csize, sizeof(message) - 1 - csize,
                        ",%.*s,%.*s,",
                        (int)cn->db.length, cn->db.str,
                        (int)cn->table.length, cn->table.str);
  }

  return writeln_and_lock(message, csize);
}


static int log_rename(MYSQL_THD thd, struct connection_info *cn,
                      const struct mysql_event_table *event)
{
  size_t csize;
  char message[8192];
  time_t ctime;
  char esc_database[1024];
  char esc_table[1024];
  char esc_new_database[1024];
  char esc_new_table[1024];

  (void) time(&ctime);
  csize= log_header(thd, message, sizeof(message)-1, &ctime,
                    servhost, servhost_len,
                    cn->user, cn->user_len, cn->host, cn->host_len, cn->ip, cn->ip_len,
                    event->thread_id, event->port, 
                    cn->query_id, "RENAME");
  if (log_format == LOG_FORMAT_JSON)
  {
    escape_string(event->database.str ? event->database.str : "", (unsigned int)event->database.length,
                  esc_database, sizeof(esc_database));
    escape_string(event->table.str ? event->table.str : "", (unsigned int)event->table.length,
                  esc_table, sizeof(esc_table));
    escape_string(event->new_database.str ? event->new_database.str : "", (unsigned int)event->new_database.length,
                  esc_new_database, sizeof(esc_new_database));
    escape_string(event->new_table.str ? event->new_table.str : "", (unsigned int)event->new_table.length,
                  esc_new_table, sizeof(esc_new_table));

    if (csize > 0 && message[csize-1] == '}')
      csize--;
    csize+= my_snprintf(message+csize, sizeof(message) - 1 - csize,
      ",\"database\":\"%s\","
      "\"table\":\"%s\","
      "\"new_database\":\"%s\","
      "\"new_table\":\"%s\"}",
      esc_database,
      esc_table,
      esc_new_database,
      esc_new_table);
  }
  else
  {
    csize+= my_snprintf(message+csize, sizeof(message) - 1 - csize,
            ",%.*s,%.*s|%.*s.%.*s,",
                         (int)event->database.length, event->database.str,
                         (int)event->table.length, event->table.str,
                         (int)event->new_database.length, event->new_database.str,
                         (int)event->new_table.length, event->new_table.str);
  }

  return writeln_and_lock(message, csize);
}

static int event_query_command(MYSQL_THD thd, int error_code)
{
  enum enum_server_command cmd= thd_current_command(thd);

  return cmd == COM_QUERY ||
         cmd == COM_STMT_EXECUTE ||
         (error_code != 0 && cmd == COM_STMT_PREPARE);
}


static void auditing(MYSQL_THD thd, unsigned int event_class, const void *ev)
{
  struct connection_info *cn;

  /* That one is important as this function can be called with      */
  /* &lock_operations locked when the server logs an error reported */
  /* by this plugin.                                                */
  if (!thd || internal_stop_logging)
    return;

  if (!logging)
    return;

  if (!(cn= get_loc_info(thd)))
    return;

  lock_operations.rd_lock();

  if (event_class == MYSQL_AUDIT_GENERAL_CLASS)
  {
    const struct mysql_event_general *event = (const struct mysql_event_general *) ev;

    cn->port= event->port;
    /*
      Only one subclass is logged.
    */
    if (event->event_subclass == MYSQL_AUDIT_GENERAL_STATUS &&
        event_query_command(thd, event->general_error_code))
    {
      cn->thd= thd;
      cn->db= event->database;
      setc(thd_user_name(thd), &cn->user, &cn->user_len);
      setc(thd_client_host(thd), &cn->host, &cn->host_len);
      setc(thd_client_ip(thd), &cn->ip, &cn->ip_len);
      cn->query= event->general_query;
      cn->query_len= event->general_query_length;
      if (cn->query == 0)
      {
#ifdef DBUG_OFF
        /* cn->query can only be 0 in extreme errors like OUT-OF-MEMORY */
        /* so don't fix it for the DEBUG version. */
        cn->query= "";
#endif /*DBUG_OFF*/
        cn->query_len= 0;
      }
      cn->query_time= event->general_time;
      cn->event_type= EVENT_QUERY;
      cn->event_subclass= -1;
      cn->error_code= event->general_error_code;
      cn->thread_id= event->general_thread_id;
      cn->query_id= thd_query_id(thd);

      if (do_filter(cn))
      {
        log_query(thd, cn);
      }
    }
  }
  else if (event_class == MYSQL_AUDIT_TABLE_CLASS)
  {
    const struct mysql_event_table *event =
      (const struct mysql_event_table *) ev;

    cn->thd= thd;
    cn->db= event->database;
    cn->table= event->table;
    cn->new_db= event->new_database;
    cn->new_table= event->new_table;
    setc(event->user, &cn->user, &cn->user_len);
    setc(event->host, &cn->host, &cn->host_len);
    setc(event->ip, &cn->ip, &cn->ip_len);
    cn->query= 0;
    cn->query_time= 0;
    cn->event_type= EVENT_TABLE;
    cn->event_subclass= (int) event->event_subclass;
    cn->error_code= 0;
    cn->read_only= event->read_only;
    cn->query_id= event->query_id;
    cn->thread_id= event->thread_id;
    cn->port= event->port;

    if (do_filter(cn))
    {
      switch (event->event_subclass)
      {
        case MYSQL_AUDIT_TABLE_LOCK:
          log_table(thd, cn, event->read_only ? "READ" : "WRITE");
          break;
        case MYSQL_AUDIT_TABLE_CREATE:
          log_table(thd, cn, "CREATE");
          break;
        case MYSQL_AUDIT_TABLE_DROP:
          log_table(thd, cn, "DROP");
          break;
        case MYSQL_AUDIT_TABLE_RENAME:
          log_rename(thd, cn, event);
          break;
        case MYSQL_AUDIT_TABLE_ALTER:
          log_table(thd, cn, "ALTER");
          break;
        default:
          break;
      }
    }
  }
  else if (event_class == MYSQL_AUDIT_CONNECTION_CLASS && cn)
  {
    const struct mysql_event_connection *event =
      (const struct mysql_event_connection *) ev;

    cn->thd= thd;
    cn->thread_id= event->thread_id;
    cn->db= event->database;
    cn->user= event->user;
    cn->user_len= event->user_length;
    cn->port= event->port;
  
    if (!cn->user)
    {
      cn->user= "";
      cn->user_len= 0;
    }
    cn->host= event->host;
    cn->host_len= event->host_length;
    if (!cn->host)
    {
      cn->host= "";
      cn->host_len= 0;
    }
    cn->ip= event->ip;
    cn->ip_len= event->ip_length;
    if (!cn->ip)
    {
      cn->ip= "";
      cn->ip_len= 0;
    }
    cn->event_type= EVENT_CONNECT;
    cn->event_subclass= (int) event->event_subclass;
    cn->error_code= event->status;

    cn->read_only= 0;
    cn->query_id= 0;
    cn->query= 0;
    cn->query_time= 0;
    cn->sync_statement= 0;

    if (do_filter(cn))
    {
      switch (event->event_subclass)
      {
      case MYSQL_AUDIT_CONNECTION_CONNECT:
        log_connection(thd, cn, event, event->status ? "FAILED_CONNECT": "CONNECT", "");
        if (event->status == 0 && event->proxy_user && event->proxy_user[0])
          log_proxy(thd, cn, event);
        break;
      case MYSQL_AUDIT_CONNECTION_DISCONNECT:
          log_connection_event(thd, event, "DISCONNECT");
        break;
      case MYSQL_AUDIT_CONNECTION_CHANGE_USER:
      {
        const char *user= thd_user_name(thd); /* that returns the new user */
        char userbuf[100];

        if (!user)
          user= "";

        my_snprintf(userbuf, sizeof(userbuf), "`%s`", user);

        log_connection(thd, cn, event, "CHANGE_USER", userbuf);
        if (event->proxy_user && event->proxy_user[0])
          log_proxy(thd, cn, event);
        break;
      }
      default:;
      }
    }

    if (event->event_subclass == MYSQL_AUDIT_CONNECTION_CHANGE_USER &&
        event->status == 0)
    {
      cn->db= *thd_current_db(thd);
      setc(thd_user_name(thd), &cn->user, &cn->user_len);
      setc(thd_client_host(thd), &cn->host, &cn->host_len);
      setc(thd_client_ip(thd), &cn->ip, &cn->ip_len);

      if (do_filter(cn))
        log_connection(thd, cn, event, "CHANGE_USER_DONE", "");

    }
  }

  lock_operations.rd_unlock();
}


/*
   As it's just too difficult to #include "sql_class.h",
   let's just copy the necessary part of the system_variables
   structure here.
*/
typedef struct loc_system_variables
{
  ulong dynamic_variables_version;
  char* dynamic_variables_ptr;
  uint dynamic_variables_head;    /* largest valid variable offset */
  uint dynamic_variables_size;    /* how many bytes are in use */
  
  ulonglong max_heap_table_size;
  ulonglong tmp_table_size;
  ulonglong long_query_time;
  ulonglong optimizer_switch;
  ulonglong sql_mode; ///< which non-standard SQL behaviour should be enabled
  ulonglong option_bits; ///< OPTION_xxx constants, e.g. OPTION_PROFILING
  ulonglong join_buff_space_limit;
  ulonglong log_slow_filter; 
  ulonglong log_slow_verbosity; 
  ulonglong bulk_insert_buff_size;
  ulonglong join_buff_size;
  ulonglong sortbuff_size;
  ulonglong group_concat_max_len;
  ha_rows select_limit;
  ha_rows max_join_size;
  ha_rows expensive_subquery_limit;
  ulong auto_increment_increment, auto_increment_offset;
  ulong lock_wait_timeout;
  ulong join_cache_level;
  ulong max_allowed_packet;
  ulong max_error_count;
  ulong max_length_for_sort_data;
  ulong max_sort_length;
  ulong max_tmp_tables;
  ulong max_insert_delayed_threads;
  ulong min_examined_row_limit;
  ulong multi_range_count;
  ulong net_buffer_length;
  ulong net_interactive_timeout;
  ulong net_read_timeout;
  ulong net_retry_count;
  ulong net_wait_timeout;
  ulong net_write_timeout;
  ulong optimizer_prune_level;
  ulong optimizer_search_depth;
  ulong preload_buff_size;
  ulong profiling_history_size;
  ulong read_buff_size;
  ulong read_rnd_buff_size;
  ulong mrr_buff_size;
  ulong div_precincrement;
  /* Total size of all buffers used by the subselect_rowid_merge_engine. */
  ulong rowid_merge_buff_size;
  ulong max_sp_recursion_depth;
  ulong default_week_format;
  ulong max_seeks_for_key;
  ulong range_alloc_block_size;
  ulong query_alloc_block_size;
  ulong query_prealloc_size;
  ulong trans_alloc_block_size;
  ulong trans_prealloc_size;
  ulong log_warnings;
  /* Flags for slow log filtering */
  ulong log_slow_rate_limit; 
  ulong binlog_format; ///< binlog format for this thd (see enum_binlog_format)
  ulong progress_report_time;
  my_bool binlog_annotate_row_events;
  my_bool binlog_direct_non_trans_update;
  my_bool sql_log_bin;
  ulong completion_type;
  ulong query_cache_type;
} LOC_SV;


static int init_done= 0;


static void *find_sym(const char *sym)
{
#ifdef _WIN32
  return GetProcAddress(GetModuleHandle("server.dll"), sym);
#else
  return dlsym(RTLD_DEFAULT, sym);
#endif
}

static int server_audit_init(void *)
{
  if (gethostname(servhost, sizeof(servhost)))
    strcpy(servhost, "unknown");

  servhost_len= (uint)strlen(servhost);

  logger_init_mutexes();
  lock_operations.init();


  error_header();
  fprintf(stderr, "MariaDB Audit Plugin version %s%s STARTED.\n",
          PLUGIN_STR_VERSION, PLUGIN_DEBUG_VERSION);

  /* The Query Cache shadows TABLE events if the result is taken from it */
  /* so we warn users if both Query Cache and TABLE events enabled.      */
  {
    ulonglong *qc_size= (ulonglong *) find_sym("query_cache_size");
    if (qc_size == NULL || *qc_size != 0)
    {
      struct loc_system_variables *g_sys_var=
        (struct loc_system_variables *) dlsym(RTLD_DEFAULT,
                                          "global_system_variables");
      if (g_sys_var && g_sys_var->query_cache_type != 0)
      {
        error_header();
        fprintf(stderr, "Query cache is enabled with the TABLE events."
                        " Some table reads can be veiled.\n");
      }
    }
  }

  if (logging)
  {
    lock_operations.wr_lock();
    internal_stop_logging++;
    int err= load_filters();
    if (err)
    {
      if (load_on_error)
      {
        explain_error("Filters aren't loaded, logging everything.");
        memcpy(last_error_buf, err_msg, err_len+1);
        err= 0;
      }
      else
      {
        explain_error("Filters aren't loaded, plugin is disabled.");
        memcpy(last_error_buf, err_msg, err_len+1);
      }
    }
    if (!err)
      start_logging(nullptr);
    internal_stop_logging--;
    lock_operations.wr_unlock();
    if (err)
      return err;
  }

  init_done= 1;
  return 0;
}


static int server_audit_deinit(void *)
{
  if (!init_done)
    return 0;

  free_filters();
  init_done= 0;

  stop_logging();
  lock_operations.destroy();
  return 0;
}


static void rotate_log(MYSQL_THD thd, st_mysql_sys_var *, void *,
                       const void *save)
{
  lock_operations.wr_lock();
  log_config(thd, "file_rotate_now", "ON");
  if (output_type == OUTPUT_FILE && logfile && *(my_bool*) save)
  {
    (void) logger_rotate(logfile);
    log_start_file(thd);
  }
  lock_operations.wr_unlock();
}


static void do_reload_filters(MYSQL_THD thd, st_mysql_sys_var *, void *,
                              const void *)
{
  struct filter_def *old_filter_list;
  struct filter_def *old_default_filter;
  struct user_def *old_user_list;

  internal_stop_logging++;
  lock_operations.wr_lock();

  old_filter_list= filter_list;
  old_default_filter= default_filter;
  old_user_list= user_list;

  filter_list= 0;
  default_filter= 0;
  user_list= 0;

  if (load_filters())
  {
    log_config(thd, "failed reload_filters", "ON");
    CLIENT_ERROR(1, "%.*s SERVER AUDIT can't load filters - old filters are saved.",
                 MYF(ME_FATAL), (int) err_len, err_msg);
    explain_error("can't load filters - old filters are saved.");
    memcpy(last_error_buf, err_msg, err_len+1);
    filter_list= old_filter_list;
    default_filter= old_default_filter;
    user_list= old_user_list;
  }
  else
  {
    log_config(thd, "reload_filters", "ON");
    free_filters_ex(&old_filter_list, &old_default_filter, &old_user_list);
  }

  internal_stop_logging--;
  lock_operations.wr_unlock();
}


static void sync_log(MYSQL_THD thd, st_mysql_sys_var *, void *,
                     const void *save)
{
  if (output_type == OUTPUT_FILE && logfile && *(my_bool*) save)
  {
    struct connection_info *cn= get_loc_info(thd);
    (void) logger_sync(logfile);
    if (cn)
      cn->sync_statement= TRUE;
  }
}


static struct st_mysql_audit maria_descriptor =
{
  MYSQL_AUDIT_INTERFACE_VERSION,
  NULL,
  auditing,
  { MYSQL_AUDIT_GENERAL_CLASSMASK |
    MYSQL_AUDIT_TABLE_CLASSMASK |
    MYSQL_AUDIT_CONNECTION_CLASSMASK }
};
maria_declare_plugin(server_audit)
{
  MYSQL_AUDIT_PLUGIN,
  &maria_descriptor,
  "SERVER_AUDIT",
  "Alexey Botchkov (MariaDB Corporation)",
  "MariaDB Enterprise Audit",
  PLUGIN_LICENSE_GPL,
  server_audit_init,
  server_audit_deinit,
  PLUGIN_VERSION,
  audit_status,
  vars,
  PLUGIN_STR_VERSION,
  MariaDB_PLUGIN_MATURITY_STABLE
}
maria_declare_plugin_end;


static void update_file_path(MYSQL_THD thd, st_mysql_sys_var *, void *,
                             const void *save)
{
  char *new_name= (*(char **) save) ? *(char **) save : empty_str;

  internal_stop_logging++;
  lock_operations.wr_lock();
  error_header();
  fprintf(stderr, "Log file name was changed to '%s'.\n", new_name);

  log_config(thd, "file_path", new_name);

  if (logging && output_type == OUTPUT_FILE)
  {
    char *sav_path= file_path;

    file_path= new_name;
    stop_logging();
    if (start_logging(thd))
    {
      file_path= sav_path;
      error_header();
      fprintf(stderr, "Reverting log filename back to '%s'.\n", file_path);
      logging= (start_logging(thd) == 0);
      if (!logging)
      {
        error_header();
        fprintf(stderr, "Logging was disabled..\n");
        CLIENT_ERROR(1, "Logging was disabled.", MYF(ME_WARNING));
      }
      goto exit_func;
    }
  }

  strncpy(path_buffer, new_name, sizeof(path_buffer)-1);
  path_buffer[sizeof(path_buffer)-1]= 0;
  file_path= path_buffer;
exit_func:
  internal_stop_logging--;
  lock_operations.wr_unlock();
}


static void update_file_rotations(MYSQL_THD thd, st_mysql_sys_var *,
                                  void *, const void *save)
{
  lock_operations.wr_lock();
  rotations= *static_cast<const unsigned*>(save);
  error_header();
  fprintf(stderr, "Log file rotations was changed to '%d'.\n", rotations);

  log_uint_config(thd, "file_rotattions", rotations);

  if (logging && output_type == OUTPUT_FILE)
    logger_set_rotations(logfile, rotations);

  lock_operations.wr_unlock();
}


static void update_query_log_limit(MYSQL_THD thd, st_mysql_sys_var *,
                                   void *, const void *save)
{
  lock_operations.wr_lock();
  query_log_limit= *(unsigned int *) save;
  error_header();
  fprintf(stderr, "Query log limit was changed to '%d'.\n", query_log_limit);

  log_uint_config(thd, "query_log_Limit", query_log_limit);
  lock_operations.wr_unlock();
}


static void update_file_rotate_size(MYSQL_THD thd, struct st_mysql_sys_var *,
                                    void *, const void *save)
{
  lock_operations.wr_lock();
  file_rotate_size= *(unsigned long long *) save;
  error_header();
  fprintf(stderr, "Log file rotate size was changed to '%lld'.\n",
          file_rotate_size);
  log_uint_config(thd, "rotate_size", file_rotate_size);

  if (logging && output_type == OUTPUT_FILE)
    logger_set_filesize_limit(logfile, file_rotate_size);

  lock_operations.wr_unlock();
}


static void update_file_buffer_size(MYSQL_THD, struct st_mysql_sys_var *,
                                    void *, const void *save)
{
  file_buffer_size= *(unsigned int *) save;

  error_header();
  fprintf(stderr, "Log file buffer size was changed to '%d'.\n", file_buffer_size);

  if (!logging || output_type != OUTPUT_FILE)
    return;

  internal_stop_logging++;
  lock_operations.wr_lock();

  if (logger_resize_buffer(logfile, file_buffer_size))
  {
    stop_logging();
    error_header();
    fprintf(stderr, "Buffer resize failed. Logging was disabled..\n");
    CLIENT_ERROR(1, "Buffer resize failed. Logging was disabled.",
                 MYF(ME_WARNING));
  }

  internal_stop_logging--;
  lock_operations.wr_unlock();
}


static void update_output_type(MYSQL_THD thd, st_mysql_sys_var *, void *,
                               const void *save)
{
  const ulong new_output_type= *static_cast<const ulong*>(save);
  lock_operations.wr_lock();
  if (output_type != new_output_type)
  {
    internal_stop_logging++;
    if (logging)
    {
      log_config(thd, "output_type", output_type_names[new_output_type]);
      stop_logging();
    }

    output_type= new_output_type;
    error_header();
    fprintf(stderr, "Output was redirected to '%s'\n",
            output_type_names[output_type]);

    if (logging)
      start_logging(thd);
    internal_stop_logging--;
  }
  lock_operations.wr_unlock();
}


static void update_syslog_facility(MYSQL_THD thd, st_mysql_sys_var *, void *,
                                   const void *save)
{
  const ulong new_facility= *static_cast<const ulong*>(save);
  lock_operations.wr_lock();
  if (syslog_facility != new_facility)
  {
    log_config(thd, "syslog_facility", syslog_facility_names[new_facility]);
    error_header();
    fprintf(stderr, "SysLog facility was changed from '%s' to '%s'.\n",
            syslog_facility_names[syslog_facility],
            syslog_facility_names[new_facility]);
    syslog_facility= new_facility;
  }
  lock_operations.wr_unlock();
}


static void update_syslog_priority(MYSQL_THD thd, st_mysql_sys_var *, void *,
                                   const void *save)
{
  const ulong new_priority= *static_cast<const ulong*>(save);
  lock_operations.wr_lock();
  const ulong old_priority= syslog_priority;
  if (old_priority != new_priority)
  {
    syslog_priority= new_priority;
    log_config(thd, "syslog_priority", syslog_priority_names[new_priority]);
    error_header();
    fprintf(stderr, "SysLog priority was changed from '%s' to '%s'.\n",
            syslog_priority_names[old_priority],
            syslog_priority_names[new_priority]);
  }
  lock_operations.wr_unlock();
}


static void update_logging(MYSQL_THD thd, st_mysql_sys_var *, void *,
                           const void *save)
{
  const my_bool new_logging= *static_cast<const my_bool*>(save);
  lock_operations.wr_lock();
  if (new_logging != logging)
  {
    logging= new_logging;
    internal_stop_logging++;
    log_config(thd, "logging", "OFF");
    if (new_logging)
    {
      if (load_filters())
      {
        error_header();
        fprintf(stderr, "Filters aren't loaded, logging can't be enabled!.\n");

        logging= 0;
      }
      else
        start_logging(thd);

      if (!logging)
      {
        CLIENT_ERROR(1, "%.*s SERVER_AUDIT cannot enable Logging.",
                     MYF(ME_FATAL), (int)err_len, err_msg);
      }
      log_config(thd, "logging", "ON");
    }
    else
    {
      stop_logging();
    }
    internal_stop_logging--;
  }
  lock_operations.wr_unlock();
}


static void update_mode(MYSQL_THD thd, st_mysql_sys_var *, void *,
                        const void *save)
{
  const unsigned new_mode= *static_cast<const unsigned*>(save);
  lock_operations.wr_lock();
  const unsigned old_mode= mode;
  if (new_mode != old_mode)
  {
    mode= new_mode;
    log_config(thd, "mode", new_mode ? "1" : "0");
    error_header();
    fprintf(stderr, "Logging mode was changed from %u to %u.\n",
            old_mode, new_mode);
  }
  lock_operations.wr_unlock();
}


static void update_syslog_ident(MYSQL_THD thd, st_mysql_sys_var *, void *,
                                const void *save)
{
  char *new_ident= *static_cast<char*const*>(save);
  lock_operations.wr_lock();
  if (!new_ident)
    *syslog_ident= '\0';
  else
  {
    strncpy(syslog_ident, new_ident, sizeof(syslog_ident)-1);
    syslog_ident[sizeof(syslog_ident)-1]= 0;
  }
  log_config(thd, "syslog_ident", syslog_ident);
  error_header();
  fprintf(stderr, "SYSLOG ident was changed to '%s'\n", syslog_ident);
  if (logging && output_type == OUTPUT_SYSLOG)
  {
    stop_logging();
    start_logging(thd);
  }
  lock_operations.wr_unlock();
}


static int show_filter(MYSQL_THD thd, struct st_mysql_show_var *var,
                       char *buff, system_status_var *, enum_var_type scope)
{
  struct connection_info *cn= get_loc_info(thd);
  struct filter_def *f;

  var->type= SHOW_CHAR;

  if (scope == SHOW_OPT_GLOBAL)
  {
    strcpy(buff, "N/A");
    var->value= buff;
    return 1;
  }

  if (!cn)
    goto err;

  cn->thd= thd;
  setc(thd_user_name(thd), &cn->user, &cn->user_len);
  setc(thd_client_host(thd), &cn->host, &cn->host_len);
  setc(thd_client_ip(thd), &cn->ip, &cn->ip_len);

  f= find_user_filter(cn);
  if (!f)
    goto err;
  var->value= f->name;
  return 0;

err:
  strcpy(buff, "no filter");
  var->value= buff;
  return 0;
}


struct st_my_thread_var *loc_thread_var(void)
{
  return 0;
}


IF_WIN(static,__attribute__ ((constructor)))
void audit_plugin_so_init()
{
  memset(locinfo_ini_value, 'O', sizeof(locinfo_ini_value)-1);
  locinfo_ini_value[sizeof(locinfo_ini_value)-1]= 0;
}

#ifdef _WIN32
BOOL WINAPI DllMain(HINSTANCE, DWORD fdwReason, LPVOID)
{
  if (fdwReason == DLL_PROCESS_ATTACH)
    audit_plugin_so_init();
  return 1;
}
#elif !defined SUX_LOCK_GENERIC
# ifdef __linux__
#  include <linux/futex.h>
#  include <sys/syscall.h>
#  define SRW_FUTEX(a,op,n) \
   syscall(SYS_futex, a, FUTEX_ ## op ## _PRIVATE, n, nullptr, nullptr, 0)
# elif defined __OpenBSD__
#  include <sys/time.h>
#  include <sys/futex.h>
#  define SRW_FUTEX(a,op,n) \
   futex((volatile uint32_t*) a, FUTEX_ ## op, n, nullptr, nullptr)
# elif defined __FreeBSD__
#  include <sys/types.h>
#  include <sys/umtx.h>
#  define FUTEX_WAKE UMTX_OP_WAKE_PRIVATE
#  define FUTEX_WAIT UMTX_OP_WAIT_UINT_PRIVATE
#  define SRW_FUTEX(a,op,n) _umtx_op(a, FUTEX_ ## op, n, nullptr, nullptr)
# elif defined __DragonFly__
#  include <unistd.h>
#  define FUTEX_WAKE(a,n) umtx_wakeup(a,n)
#  define FUTEX_WAIT(a,n) umtx_sleep(a,n,0)
#  define SRW_FUTEX(a,op,n) FUTEX_ ## op((volatile int*) a, int(n))
# else
#  error "no futex support nor #define SUX_LOCK_GENERIC"
# endif

# ifdef __GNUC__
#  pragma GCC visibility push(hidden) /* Avoid a symbol clash with InnoDB */
# endif

template<> inline void srw_mutex_impl<false>::wait(uint32_t lk) noexcept
{ SRW_FUTEX(&lock, WAIT, lk); }
template<> inline void srw_mutex_impl<false>::wake() noexcept
{ SRW_FUTEX(&lock, WAKE, 1); }
template<> inline void srw_mutex_impl<false>::wake_all() noexcept
{ SRW_FUTEX(&lock, WAKE, INT_MAX); }
template<> inline void ssux_lock_impl<false>::wait(uint32_t lk) noexcept
{ SRW_FUTEX(&readers, WAIT, lk); }
template<> inline void ssux_lock_impl<false>::wake() noexcept
{ SRW_FUTEX(&readers, WAKE, 1); }

template<>
void srw_mutex_impl<false>::wait_and_lock() noexcept
{
  uint32_t lk= WAITER + lock.fetch_add(WAITER, std::memory_order_relaxed);
  for (;;)
  {
    DBUG_ASSERT(~HOLDER & lk);
    if (lk & HOLDER)
    {
      wait(lk);
#if defined __i386__||defined __x86_64__
reload:
#endif
      lk= lock.load(std::memory_order_relaxed);
    }
    else
    {
#if defined __i386__||defined __x86_64__
      if (lock.fetch_or(HOLDER, std::memory_order_relaxed) & HOLDER)
        goto reload;
#else
      if ((lk= lock.fetch_or(HOLDER, std::memory_order_relaxed)) & HOLDER)
        continue;
      DBUG_ASSERT(lk);
#endif
      std::atomic_thread_fence(std::memory_order_acquire);
      return;
    }
  }
}

template<>
void ssux_lock_impl<false>::wr_wait(uint32_t lk) noexcept
{
  DBUG_ASSERT(writer.is_locked());
  DBUG_ASSERT(lk);
  DBUG_ASSERT(lk < WRITER);

  lk|= WRITER;

  do
  {
    DBUG_ASSERT(lk > WRITER);
    wait(lk);
    lk= readers.load(std::memory_order_acquire);
  }
  while (lk != WRITER);
}

template<bool spinloop>
void ssux_lock_impl<spinloop>::rd_lock_nospin() noexcept
{
  /* Subscribe to writer.wake() or write.wake_all() calls of
  concurrently executing rd_wait() or writer.wr_unlock(). */
  uint32_t wl= writer.WAITER +
    writer.lock.fetch_add(writer.WAITER, std::memory_order_acquire);

  for (;;)
  {
    if (writer.HOLDER & wl)
      writer.wait(wl);
    uint32_t lk= rd_lock_try_low();
    if (!lk)
      break;
    if (UNIV_UNLIKELY(lk == WRITER)) /* A wr_lock() just succeeded. */
      /* Immediately wake up (also) wr_lock(). We may also unnecessarily
      wake up other concurrent threads that are executing rd_wait().
      If we invoked writer.wake() here to wake up just one thread,
      we could wake up a rd_wait(), which then would invoke writer.wake(),
      waking up possibly another rd_wait(), and we could end up doing
      lots of non-productive context switching until the wr_lock()
      is finally woken up. */
      writer.wake_all();
    wl= writer.lock.load(std::memory_order_acquire);
    ut_ad(wl);
  }

  /* Unsubscribe writer.wake() and writer.wake_all(). */
  wl= writer.lock.fetch_sub(writer.WAITER, std::memory_order_release);
  ut_ad(wl);

  /* Wake any other threads that may be blocked in writer.wait().
  All other waiters than this rd_wait() would end up acquiring writer.lock
  and waking up other threads on unlock(). */
  if (wl > writer.WAITER)
    writer.wake_all();
}
#endif
