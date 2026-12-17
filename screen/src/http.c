/* Minimal blocking HTTP/1.0 GET for talking to the gateway on the same machine. */
#include "http.h"

#include <stdio.h>
#include <string.h>

#ifdef _WIN32
  #include <winsock2.h>
  #include <ws2tcpip.h>
  typedef SOCKET sock_t;
  #define CLOSE closesocket
#else
  #include <netdb.h>
  #include <sys/socket.h>
  #include <sys/time.h>
  #include <unistd.h>
  typedef int sock_t;
  #define INVALID_SOCKET (-1)
  #define CLOSE close
#endif

void http_init(void)
{
#ifdef _WIN32
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
}

static void set_timeout(sock_t s, int ms)
{
#ifdef _WIN32
    DWORD t = (DWORD)ms;
#else
    struct timeval t = { ms / 1000, (ms % 1000) * 1000 };
#endif
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&t, sizeof t);
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char *)&t, sizeof t);
}

int http_get(const char *host, const char *port, const char *path, int timeout_ms,
             char *buf, size_t cap, char **body)
{
    struct addrinfo hints = {0}, *res = NULL;
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, port, &hints, &res) != 0 || !res) return -1;

    sock_t s = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (s == INVALID_SOCKET) { freeaddrinfo(res); return -1; }
    set_timeout(s, timeout_ms);
    if (connect(s, res->ai_addr, (int)res->ai_addrlen) != 0) { CLOSE(s); freeaddrinfo(res); return -1; }
    freeaddrinfo(res);

    char req[512];
    int n = snprintf(req, sizeof req, "GET %s HTTP/1.0\r\nHost: %s\r\nAccept: application/json\r\n\r\n", path, host);
    if (send(s, req, n, 0) != n) { CLOSE(s); return -1; }

    size_t len = 0;
    for (;;) {
        if (len + 1 >= cap) { CLOSE(s); return -1; }          /* response larger than the buffer */
        int r = recv(s, buf + len, (int)(cap - len - 1), 0);
        if (r < 0) { CLOSE(s); return -1; }                   /* timeout or error */
        if (r == 0) break;
        len += (size_t)r;
    }
    CLOSE(s);
    buf[len] = '\0';

    int status = 0;
    if (sscanf(buf, "HTTP/%*s %d", &status) != 1) return -1;
    char *sep = strstr(buf, "\r\n\r\n");
    *body = sep ? sep + 4 : buf + len;
    return status;
}
