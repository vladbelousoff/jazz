#include "../src/jz_socket.h"

#include <emscripten.h>

/*
 * Stands in for src/jz_socket.c, because a page has no sockets. The debugger on
 * the page is the only one that connects, and worker.js passes its messages on.
 */

#define HOST_SERVER 1
#define HOST_CLIENT 2

EM_JS(int, host_read, (void* data, int size), {
  const bytes = Module.editor.read(size);
  HEAPU8.set(bytes, data);
  return bytes.length;
});

EM_JS(void, host_write, (const void* data, int size), {
  Module.editor.write(HEAPU8.slice(data, data + size));
});

/* Messages from the page only arrive while the script stands still */
EM_JS(bool, host_has_to_wait, (int milliseconds), {
  return Module.editor.hasToWait(milliseconds);
});

EM_ASYNC_JS(void, host_wait, (int milliseconds), {
  await Module.editor.wait(milliseconds);
});

EM_JS(bool, host_has_input, (void), { return Module.editor.hasInput(); });

jz_socket
jz_socket_listen(const char* address,
                 uint16_t* port,
                 char* message,
                 size_t size)
{
  (void)address;
  (void)message;
  (void)size;
  *port = 1;
  return HOST_SERVER;
}

jz_socket
jz_socket_accept(jz_socket server)
{
  (void)server;
  return HOST_CLIENT;
}

bool
jz_socket_wait(jz_socket socket, int milliseconds)
{
  (void)socket;
  if (host_has_to_wait(milliseconds)) {
    host_wait(milliseconds);
  }
  return host_has_input();
}

size_t
jz_socket_read(jz_socket socket, void* data, size_t size)
{
  (void)socket;
  return (size_t)host_read(data, (int)size);
}

bool
jz_socket_write(jz_socket socket, const void* data, size_t size)
{
  (void)socket;
  host_write(data, (int)size);
  return true;
}

void
jz_socket_close(jz_socket socket)
{
  (void)socket;
}
