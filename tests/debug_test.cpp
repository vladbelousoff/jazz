/* A small editor that debugs scripts, which run in another thread */
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest.h>

#include "jz.h"

extern "C" {
#include "jz_socket.h"
}

#include <yyjson.h>

#ifdef _WIN32
#include <winsock2.h>

#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#endif

#include <deque>
#include <future>
#include <memory>
#include <string>
#include <thread>

class message
{
public:
  explicit message(const std::string& text = "")
  : doc_(yyjson_read(text.data(), text.size(), 0), yyjson_doc_free)
  {}

  explicit
  operator bool() const { return doc_ != nullptr; }

  /* The path is like "/body/threadId" */
  std::string
  text(const char* path) const
  {
    const char* found = yyjson_get_str(get(path));
    return found ? found : "";
  }

  int
  number(const char* path) const { return yyjson_get_int(get(path)); }

  bool
  flag(const char* path) const { return yyjson_get_bool(get(path)); }

  size_t
  size(const char* path) const { return yyjson_arr_size(get(path)); }

private:
  yyjson_val*
  get(const char* path) const { return yyjson_doc_ptr_get(doc_.get(), path); }

  std::shared_ptr<yyjson_doc> doc_;
};

class editor
{
public:
  explicit editor(uint16_t port)
  {
    sockaddr_in address = {};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    auto raw = ::socket(AF_INET, SOCK_STREAM, 0);
    REQUIRE(::connect(raw, reinterpret_cast<sockaddr*>(&address),
                      sizeof(address))
            == 0);
    socket_ = static_cast<jz_socket>(raw);
  }

  ~editor() { jz_socket_close(socket_); }

  editor(const editor&) = delete;
  editor&
  operator=(const editor&) = delete;

  bool
  write(const std::string& text)
  {
    return jz_socket_write(socket_, text.data(), text.size());
  }

  message
  request(const std::string& command, const std::string& args = "{}")
  {
    std::string body = "{\"seq\":" + std::to_string(++sequence_)
                     + ",\"type\":\"request\",\"command\":\"" + command
                     + "\",\"arguments\":" + args + "}";
    write("Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body);
    for (;;) {
      message next = read();
      if (!next || next.number("/request_seq") == sequence_) {
        return next;
      }
      events_.push_back(next);
    }
  }

  /* Skips other events. Empty when the connection is closed */
  message
  event(const std::string& name)
  {
    for (;;) {
      message next = events_.empty() ? read() : events_.front();
      if (!events_.empty()) {
        events_.pop_front();
      }
      if (!next || next.text("/event") == name) {
        return next;
      }
    }
  }

  void
  attach(const std::string& file,
         const std::string& lines,
         const std::string& args = "{}")
  {
    CHECK(request("initialize").flag("/success"));
    CHECK(request("attach", args).flag("/success"));
    CHECK(event("initialized"));
    breakpoints = request("setBreakpoints", "{\"source\":{\"path\":\"" + file
                                              + "\"},\"breakpoints\":[" + lines
                                              + "]}");
    CHECK(request("configurationDone").flag("/success"));
  }

  /* Where the script stands still, like "add:3" */
  std::string
  place(int frame = 0)
  {
    message trace = request("stackTrace", R"({"threadId":1})");
    std::string path = "/body/stackFrames/" + std::to_string(frame);
    return trace.text((path + "/name").c_str()) + ":"
         + std::to_string(trace.number((path + "/line").c_str()));
  }

  std::string
  step(const std::string& command)
  {
    request(command, R"({"threadId":1})");
    message stopped = event("stopped");
    CHECK(stopped.text("/body/reason") == "step");
    return place();
  }

  std::string
  evaluate(const std::string& expression)
  {
    return request("evaluate", "{\"expression\":\"" + expression + "\"}")
      .text("/body/result");
  }

  message breakpoints;

private:
  message
  read()
  {
    std::string header;
    while (header.size() < 4
           || header.compare(header.size() - 4, 4, "\r\n\r\n") != 0) {
      char c;
      if (!read(&c, 1)) {
        return message();
      }
      header += c;
    }
    std::string body(std::stoul(header.substr(header.find(' '))), ' ');
    return read(body.data(), body.size()) ? message(body) : message();
  }

  bool
  read(char* data, size_t size)
  {
    while (size > 0) {
      size_t count = jz_socket_wait(socket_, 20000)
                     ? jz_socket_read(socket_, data, size)
                     : 0;
      if (count == 0) {
        return false;
      }
      data += count;
      size -= count;
    }
    return true;
  }

  jz_socket socket_;
  int sequence_ = 0;
  std::deque<message> events_;
};

/* Waits for an editor, and then runs the script */
class program
{
public:
  explicit program(std::string text, std::string file = "game.jz")
  {
    std::promise<uint16_t> port;
    std::future<uint16_t> found = port.get_future();
    thread_ = std::thread([this, text, file, &port] {
      jz_vm* vm = jz_vm_new();
      auto ignore = [](const jz_report*, void*) {};
      jz_vm_set_reporter(vm, ignore, nullptr, nullptr);
      port.set_value(jz_vm_debug(vm, "0"));
      jz_script* script =
        jz_script_load_text(vm, file.c_str(), text.data(), text.size());
      ok_ = jz_vm_wait_for_debugger(vm) && jz_script_run(script);
      jz_script_release(script);
      jz_vm_free(vm);
    });
    port_ = found.get();
  }

  ~program()
  {
    if (thread_.joinable()) {
      thread_.join();
    }
  }

  uint16_t
  port() const { return port_; }

  bool
  finish()
  {
    thread_.join();
    return ok_;
  }

private:
  std::thread thread_;
  uint16_t port_ = 0;
  bool ok_ = false;
};

static const char script[] = R"(struct Point { x: int, y: int }
add(point: Point, n: int) -> Point {
  let x = point.x + n;
  return Point { ..point, x: x };
}
let names = ["Ada", "Bob"];
let ages = ["Ada": 36];

let point = add(Point { x: 1, y: 2 }, 3);
print(point.x);
)";

static void
finish(program& running, editor& client)
{
  client.request("setBreakpoints", R"({"source":{"path":"game.jz"}})");
  client.request("continue");
  CHECK(client.event("terminated"));
  client.request("disconnect");
  CHECK(running.finish());
}

TEST_CASE("a breakpoint moves to the next line with code, or isn't there")
{
  program running(script);
  editor client(running.port());
  client.attach("game.jz", R"({"line":4},{"line":8},{"line":99})");
  CHECK(client.breakpoints.flag("/body/breakpoints/0/verified"));
  CHECK(client.breakpoints.number("/body/breakpoints/0/line") == 4);
  CHECK(client.breakpoints.number("/body/breakpoints/1/line") == 9);
  CHECK_FALSE(client.breakpoints.flag("/body/breakpoints/2/verified"));
  client.event("stopped");
  finish(running, client);
}

TEST_CASE("a breakpoint stops the script, which can go on to the next one")
{
  program running(script);
  editor client(running.port());
  client.attach("game.jz", R"({"line":4},{"line":9})");
  CHECK(client.event("stopped").text("/body/reason") == "breakpoint");
  CHECK(client.place() == "<main>:9");
  client.request("continue");
  CHECK(client.event("stopped"));
  CHECK(client.place() == "add:4");
  CHECK(client.place(1) == "<main>:9");
  finish(running, client);
}

TEST_CASE("an expression shows a variable, an item or nothing")
{
  program running(script);
  editor client(running.port());
  client.attach("game.jz", R"({"line":9})");
  client.event("stopped");
  CHECK(client.evaluate("names") == R"(["Ada", "Bob"])");
  CHECK(client.evaluate("names[1]") == R"("Bob")");
  CHECK(client.evaluate(R"(ages[\"Ada\"])") == "36");
  CHECK(client.evaluate("point") == ""); /* Not set yet */
  CHECK(client.evaluate("names[2]") == "");
  CHECK(client.evaluate("names +") == "");
  finish(running, client);
}

TEST_CASE("the variables of a function have names, types and fields")
{
  program running(script);
  editor client(running.port());
  client.attach("game.jz", R"({"line":4})");
  client.event("stopped");
  CHECK(client.evaluate("x") == "4");
  CHECK(client.evaluate("point") == "Point { x: 1, y: 2 }");

  auto variables = [&](const message& from, const char* path) {
    return client.request("variables", "{\"variablesReference\":"
                                         + std::to_string(from.number(path)) + "}");
  };
  message scopes = client.request("scopes", R"({"frameId":2})");
  CHECK(scopes.size("/body/scopes") == 2);
  message locals = variables(scopes, "/body/scopes/0/variablesReference");
  CHECK(locals.size("/body/variables") == 3);
  CHECK(locals.text("/body/variables/0/name") == "point");
  CHECK(locals.text("/body/variables/0/type") == "Point");
  message fields = variables(locals, "/body/variables/0/variablesReference");
  CHECK(fields.text("/body/variables/1/name") == "y");
  CHECK(fields.text("/body/variables/1/value") == "2");
  finish(running, client);
}

TEST_CASE("the editor gets what the script prints")
{
  program running(script);
  editor client(running.port());
  client.attach("game.jz", "");
  CHECK(client.event("output").text("/body/output") == "4\n");
  CHECK(client.event("terminated"));
  client.request("disconnect");
  CHECK(running.finish());
}

TEST_CASE("steps go over, into and out of functions")
{
  program running(script);
  editor client(running.port());
  client.attach("game.jz", "", R"({"stopOnEntry":true})");
  CHECK(client.event("stopped").text("/body/reason") == "entry");
  CHECK(client.place() == "<main>:6");
  CHECK(client.step("next") == "<main>:7");
  CHECK(client.step("stepIn") == "<main>:9");
  CHECK(client.step("stepIn") == "add:3");
  CHECK(client.step("next") == "add:4");
  CHECK(client.step("stepOut") == "<main>:10");
  client.request("disconnect");
  CHECK(running.finish());
}

TEST_CASE("steps go through the calls of a callback")
{
  program running("let all = [1, 2].map((n: int) => n * 2);\nprint(all);\n");
  editor client(running.port());
  client.attach("game.jz", "", R"({"stopOnEntry":true})");
  CHECK(client.event("stopped"));
  CHECK(client.step("stepIn") == "closure:1");
  CHECK(client.evaluate("n") == "1");
  CHECK(client.step("stepIn") == "closure:1");
  CHECK(client.evaluate("n") == "2");
  CHECK(client.step("stepOut") == "<main>:2");
  finish(running, client);
}

TEST_CASE("a range is still no array in a debugger")
{
  program running(R"(let min = -2147483647;
let found = range(min, 2147483647).find((n: int) =>
  n > min);
)");
  editor client(running.port());
  client.attach("game.jz", R"({"line":3})");
  CHECK(client.event("stopped").text("/body/reason") == "breakpoint");
  CHECK(client.place() == "<main>:3");
  CHECK(client.evaluate("n") == "-2147483647");
  finish(running, client);
}

TEST_CASE("an error stops where it happens")
{
  program running(R"(half(n: int) -> int {
  return 10 / n;
}
print(half(0));
)");
  editor client(running.port());
  client.attach("game.jz", "");
  message stopped = client.event("stopped");
  CHECK(stopped.text("/body/reason") == "exception");
  CHECK(stopped.text("/body/text") == "Division by zero");
  CHECK(client.place() == "half:2");
  CHECK(client.evaluate("n") == "0");
  client.request("continue");
  CHECK(client.event("terminated"));
  client.request("disconnect");
  CHECK_FALSE(running.finish());
}

TEST_CASE("a running script can be paused")
{
  program running("let n = 0;\nwhile true {\n  n += 1;\n}\n");
  editor client(running.port());
  client.attach("game.jz", "");
  CHECK_FALSE(client.request("next").flag("/success"));
  CHECK(client.request("pause").flag("/success"));
  CHECK(client.event("stopped").text("/body/reason") == "pause");
  CHECK(client.place() == "<main>:3");
  client.request("terminate");
  client.request("disconnect");
  CHECK_FALSE(running.finish());
}

TEST_CASE("a running script can be stopped")
{
  program running("while true {}");
  editor client(running.port());
  client.attach("game.jz", "");
  client.request("terminate");
  CHECK(client.event("terminated"));
  client.request("disconnect");
  CHECK_FALSE(running.finish());
}

TEST_CASE("a script goes on when the editor is gone")
{
  program running(script);
  {
    editor client(running.port());
    client.attach("game.jz", R"({"line":3})");
    CHECK(client.event("stopped"));
  }
  CHECK(running.finish());
}

TEST_CASE("the files can be somewhere else on the computer of the editor")
{
  program running(script, "/nowhere/game.jz");
  editor client(running.port());
  client.attach("/home/me/game.jz", R"({"line":3})",
                R"({"localRoot":"/home/me/","remoteRoot":"/nowhere"})");
  CHECK(client.breakpoints.flag("/body/breakpoints/0/verified"));
  CHECK(client.event("stopped"));
  CHECK(client.request("stackTrace").text("/body/stackFrames/0/source/path")
        == "/home/me/game.jz");
  client.request("disconnect");
  CHECK(running.finish());
}

TEST_CASE("only an editor can connect")
{
  program running(script);
  const char* wrong[] = {
    "POST / HTTP/1.1\r\nContent-Length: 2\r\n\r\n{}",
    "Content-Length: 99999999999999999999\r\n\r\n",
    "Content-Length: 2\r\r\n\r\n{}",
    "Content-Length: 1\r\n\r\n{",
  };
  for (const char* text : wrong) {
    editor client(running.port());
    CHECK(client.write(text));
    CHECK_FALSE(client.event("initialized"));
  }

  editor client(running.port());
  client.attach("game.jz", "");
  CHECK(client.event("terminated"));
  client.request("disconnect");
  CHECK(running.finish());
}

TEST_CASE("a wrong address is reported")
{
  jz_vm* vm = jz_vm_new();
  int reports = 0;
  auto count = [](const jz_report*, void* user) { ++*static_cast<int*>(user); };
  jz_vm_set_reporter(vm, count, &reports, nullptr);
  const char* wrong[] = {"", "jazz", ":25299", "127.0.0.1:", "127.0.0.1:65536"};
  for (const char* address : wrong) {
    CHECK_MESSAGE(jz_vm_debug(vm, address) == 0, address);
  }
  CHECK(reports == 5);
  CHECK_FALSE(jz_vm_wait_for_debugger(vm));
  jz_vm_free(vm);
}

TEST_CASE("an address can have a host")
{
  jz_vm* vm = jz_vm_new();
  CHECK(jz_vm_debug(vm, "127.0.0.1:0") != 0);
  jz_vm_free(vm);
}
