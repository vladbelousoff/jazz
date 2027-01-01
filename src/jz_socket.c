#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#ifdef __APPLE__
#define _DARWIN_C_SOURCE /* For SO_NOSIGPIPE */
#endif
#endif

#include "jz_socket.h"

#include "jz_utf8.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <winsock2.h>

#include <ws2tcpip.h>
typedef SOCKET jz_native_socket;
#define JZ_SOCKET_INTERRUPTED false
#else
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int jz_native_socket;
#define JZ_SOCKET_INTERRUPTED (errno == EINTR)
#endif

/* Otherwise a write after the other side is gone ends the process */
#ifdef MSG_NOSIGNAL
#define JZ_SOCKET_FLAGS MSG_NOSIGNAL
#else
#define JZ_SOCKET_FLAGS 0
#endif

static void
jz_socket_error(char* message, size_t size)
{
#ifdef _WIN32
  jz_utf8_format(message, size, "Error %d", WSAGetLastError());
#else
  jz_utf8_format(message, size, "%s", strerror(errno));
#endif
}

static void
jz_socket_enable(jz_socket socket, int level, int option)
{
  int on = 1;
  setsockopt((jz_native_socket)socket, level, option, (const char*)&on,
             sizeof(on));
}

/* Programs that a script starts shouldn't keep the connection open */
static void
jz_socket_keep_private(jz_socket socket)
{
#ifdef _WIN32
  SetHandleInformation((HANDLE)socket, HANDLE_FLAG_INHERIT, 0);
#else
  fcntl((int)socket, F_SETFD, FD_CLOEXEC);
#endif
}

/* Returns false if it isn't a port, maybe with a host before it */
static bool
jz_socket_split(const char* address, char* host, size_t size, const char** port)
{
  const char* colon = strrchr(address, ':');
  *port = colon ? colon + 1 : address;
  size_t digits = strspn(*port, "0123456789");
  if (digits == 0 || digits > 5 || (*port)[digits]
      || strtol(*port, NULL, 10) > UINT16_MAX) {
    return false;
  }

  const char* start = colon ? address : "127.0.0.1";
  size_t length = colon ? (size_t)(colon - address) : strlen(start);
  if (length > 1 && start[0] == '[' && start[length - 1] == ']') {
    ++start;
    length -= 2;
  }
  if (length == 0 || length >= size) {
    return false;
  }

  memcpy(host, start, length);
  host[length] = 0;
  return true;
}

static uint16_t
jz_socket_port(jz_socket socket)
{
  struct sockaddr_storage address = {0};
  socklen_t size = sizeof(address);
  getsockname((jz_native_socket)socket, (struct sockaddr*)&address, &size);
  return ntohs(address.ss_family == AF_INET6
                 ? ((const struct sockaddr_in6*)&address)->sin6_port
                 : ((const struct sockaddr_in*)&address)->sin_port);
}

jz_socket
jz_socket_listen(const char* address,
                 uint16_t* port,
                 char* message,
                 size_t size)
{
#ifdef _WIN32
  WSADATA data;
  if (WSAStartup(MAKEWORD(2, 2), &data) != 0) {
    jz_utf8_format(message, size, "There is no network");
    return JZ_SOCKET_NONE;
  }
#endif

  char host[256];
  const char* service;
  if (!jz_socket_split(address, host, sizeof(host), &service)) {
    jz_utf8_format(message, size,
                   "It has to be a port like 25299, or a host and a port like "
                   "0.0.0.0:25299");
    return JZ_SOCKET_NONE;
  }

  struct addrinfo hints = {
    .ai_family = AF_UNSPEC,
    .ai_socktype = SOCK_STREAM,
    .ai_flags = AI_PASSIVE,
  };
  struct addrinfo* found;
  if (getaddrinfo(host, service, &hints, &found) != 0) {
    jz_utf8_format(message, size, "There is no host `%s`", host);
    return JZ_SOCKET_NONE;
  }

  jz_socket server = JZ_SOCKET_NONE;
  const struct addrinfo* info = found;
  for (; info && server == JZ_SOCKET_NONE; info = info->ai_next) {
    server =
      (jz_socket)socket(info->ai_family, info->ai_socktype, info->ai_protocol);
    if (server == JZ_SOCKET_NONE) {
      jz_socket_error(message, size);
      continue;
    }

    jz_socket_keep_private(server);
#ifdef _WIN32
    jz_socket_enable(server, SOL_SOCKET, SO_EXCLUSIVEADDRUSE);
#else
    jz_socket_enable(server, SOL_SOCKET, SO_REUSEADDR);
#endif
    if (bind((jz_native_socket)server, info->ai_addr,
             (socklen_t)info->ai_addrlen)
          != 0
        || listen((jz_native_socket)server, 1) != 0) {
      jz_socket_error(message, size);
      jz_socket_close(server);
      server = JZ_SOCKET_NONE;
    }
  }

  freeaddrinfo(found);
  if (server != JZ_SOCKET_NONE) {
    *port = jz_socket_port(server);
  }
  return server;
}

jz_socket
jz_socket_accept(jz_socket server)
{
  jz_socket client =
    (jz_socket)accept((jz_native_socket)server, NULL, NULL);
  if (client != JZ_SOCKET_NONE) {
    jz_socket_keep_private(client);
    jz_socket_enable(client, IPPROTO_TCP, TCP_NODELAY);
    jz_socket_enable(client, SOL_SOCKET, SO_KEEPALIVE);
#ifdef SO_NOSIGPIPE
    jz_socket_enable(client, SOL_SOCKET, SO_NOSIGPIPE);
#endif
  }
  return client;
}

bool
jz_socket_wait(jz_socket socket, int milliseconds)
{
#ifdef _WIN32
  WSAPOLLFD item = {.fd = (SOCKET)socket, .events = POLLIN};
  return WSAPoll(&item, 1, milliseconds) > 0;
#else
  struct pollfd item = {.fd = (int)socket, .events = POLLIN};
  return poll(&item, 1, milliseconds) > 0;
#endif
}

static int
jz_socket_limit(size_t size)
{
  return size > INT_MAX ? INT_MAX : (int)size;
}

size_t
jz_socket_read(jz_socket socket, void* data, size_t size)
{
  for (;;) {
    long long count =
      recv((jz_native_socket)socket, data, jz_socket_limit(size), 0);
    if (count >= 0 || !JZ_SOCKET_INTERRUPTED) {
      return count > 0 ? (size_t)count : 0;
    }
  }
}

bool
jz_socket_write(jz_socket socket, const void* data, size_t size)
{
  const char* rest = data;
  while (size > 0) {
    long long count = send((jz_native_socket)socket, rest,
                           jz_socket_limit(size), JZ_SOCKET_FLAGS);
    if (count > 0) {
      rest += count;
      size -= (size_t)count;
    } else if (!JZ_SOCKET_INTERRUPTED) {
      return false;
    }
  }
  return true;
}

void
jz_socket_close(jz_socket socket)
{
  if (socket == JZ_SOCKET_NONE) {
    return;
  }
#ifdef _WIN32
  closesocket((SOCKET)socket);
#else
  close((int)socket);
#endif
}
