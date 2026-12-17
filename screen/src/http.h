#pragma once
#include <stddef.h>

void http_init(void);

/* GET http://host:port/path. Returns the HTTP status (or -1 on a network error);
   *body points into buf at the response body, which is NUL-terminated. */
int http_get(const char *host, const char *port, const char *path, int timeout_ms,
             char *buf, size_t cap, char **body);
