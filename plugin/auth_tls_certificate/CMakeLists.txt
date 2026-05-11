# Plugin is static-only because uses server internals,
# acl_user_has_require_subject() which is not part of the server API
# That's OK, because plugin is tiny and has no external dependencies

MYSQL_ADD_PLUGIN(auth_tls_certificate auth_tls_certificate.cc STATIC_ONLY DEFAULT)
