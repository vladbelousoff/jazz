#pragma once

#include "jz.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* A TCP connection, or a server that waits for one */
typedef intptr_t jz_socket;

#define JZ_SOCKET_NONE ((jz_socket) - 1)

/*
 * The address is like "25299", "0.0.0.0:25299" or "[::1]:25299", and without a
 * host only this computer can connect. The port is the one that port 0 stands
 * for. On failure, the message says why.
 */
jz_socket
jz_socket_listen(const char* address,
                 uint16_t* port,
                 char* message,
                 size_t size);

jz_socket
jz_socket_accept(jz_socket server);

/* Until there is something to read or to accept, and forever with -1 */
JZ_API bool
jz_socket_wait(jz_socket socket, int milliseconds);

/* Returns 0 when the other side is gone */
JZ_API size_t
jz_socket_read(jz_socket socket, void* data, size_t size);

JZ_API bool
jz_socket_write(jz_socket socket, const void* data, size_t size);

JZ_API void
jz_socket_close(jz_socket socket);
