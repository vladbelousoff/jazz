/*
 * Runs a script and compares what it prints with the comments in it:
 *
 *   print(1 + 2); // => 3
 *
 *   let a = 1 + "b";
 *   // error 11: `+` needs two ints, two floats or two strings, not int and string
 *
 *   half(0); // runtime error in `half`: Division by zero
 *
 *   let b = 2 $ 3; // fails: Unexpected character at 1:11 (offset 10)
 *
 *   console.error("Hello"); // stderr: Hello
 *
 *   // stdin: Ada
 *   print(input()); // => Ada
 *
 * The number after `error` is the column. Use `fails` for other errors that stop
 * the program, with their exact text. A comment on a line of its own belongs to
 * the code above it. Errors can come in any order.
 */
#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <regex>
#include <string>
#include <vector>

#ifndef _WIN32
#include <sys/wait.h>
#endif

struct expectations
{
  std::vector<std::string> input;
  std::vector<std::string> output;
  std::vector<std::string> errors;
  bool fails = false;
};

static std::vector<std::string>
read_lines(const std::string& path)
{
  std::ifstream file(path, std::ios::binary);
  if (!file) {
    std::cerr << "Can't read " << path << "\n";
    std::exit(1);
  }

  std::vector<std::string> lines;
  for (std::string line; std::getline(file, line);) {
    if (!line.empty() && line.back() == '\r') {
      line.pop_back();
    }
    lines.push_back(line);
  }
  return lines;
}

static expectations
read_expectations(const std::string& script)
{
  static const std::regex input("// stdin:(?: (.*))?$");
  static const std::regex output("// =>(?: (.*))?$");
  static const std::regex error("// error (\\d+): (.*)$");
  static const std::regex runtime_error("// runtime error (in `.*`: .*)$");
  static const std::regex other_error("// (fails|stderr): (.*)$");
  static const std::regex only_comment("^\\s*//.*");

  expectations expected;
  int number = 0;
  std::string code_line;
  for (const std::string& line : read_lines(script)) {
    ++number;
    if (!std::regex_match(line, only_comment)) {
      code_line = std::to_string(number);
    }

    std::smatch match;
    if (std::regex_search(line, match, input)) {
      expected.input.push_back(match[1]);
    } else if (std::regex_search(line, match, output)) {
      expected.output.push_back(match[1]);
    } else if (std::regex_search(line, match, error)) {
      expected.errors.push_back("Error at " + code_line + ":" + match.str(1)
                                + ": " + match.str(2));
      expected.fails = true;
    } else if (std::regex_search(line, match, runtime_error)) {
      expected.errors.push_back("Runtime error at line " + code_line + " "
                                + match.str(1));
      expected.fails = true;
    } else if (std::regex_search(line, match, other_error)) {
      expected.errors.push_back(match[2]);
      expected.fails |= match[1] == "fails";
    }
  }
  return expected;
}

static void
write_lines(const std::string& path, const std::vector<std::string>& lines)
{
  std::ofstream file(path, std::ios::binary);
  for (const std::string& line : lines) {
    file << line << "\n";
  }
}

/* Debug builds start each message with the time and the place in the C code */
static std::vector<std::string>
read_errors(const std::string& path)
{
  static const std::regex prefix("^ERR\\|\\S+ \\S+ ");
  std::vector<std::string> errors = read_lines(path);
  for (std::string& error : errors) {
    error = std::regex_replace(error, prefix, "");
  }
  return errors;
}

/* Returns the exit code, or -1 when the program crashes */
static int
run(const std::string& program, const std::string& script, const std::string& base)
{
  std::string command = "\"" + program + "\" \"" + script + "\" < \"" + base
                      + ".in\" > \"" + base + ".out\" 2> \"" + base + ".err\"";
#ifdef _WIN32
  /* cmd removes the first and the last quote */
  return std::system(("\"" + command + "\"").c_str());
#else
  int status = std::system(command.c_str());
  return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
#endif
}

static bool
compare(const char* what,
        const std::vector<std::string>& expected,
        const std::vector<std::string>& actual)
{
  for (size_t i = 0; i < std::max(expected.size(), actual.size()); ++i) {
    std::string wanted = i < expected.size() ? expected[i] : "<nothing>";
    std::string got = i < actual.size() ? actual[i] : "<nothing>";
    if (wanted != got) {
      std::cerr << "Wrong " << what << "\n"
                << "  expected: " << wanted << "\n"
                << "  actual:   " << got << "\n";
      return false;
    }
  }
  return true;
}

int
main(int argc, char** argv)
{
  if (argc != 4) {
    std::cerr << "Usage: check_script <jazz> <script> <path for the output>\n";
    return 1;
  }

  expectations expected = read_expectations(argv[2]);
  write_lines(std::string(argv[3]) + ".in", expected.input);
  int exit_code = run(argv[1], argv[2], argv[3]);
  std::vector<std::string> output = read_lines(std::string(argv[3]) + ".out");
  std::vector<std::string> errors = read_errors(std::string(argv[3]) + ".err");
  std::sort(errors.begin(), errors.end());
  std::sort(expected.errors.begin(), expected.errors.end());

  bool ok = compare("output", expected.output, output);
  ok &= compare("errors", expected.errors, errors);
  if (exit_code != (expected.fails ? 1 : 0)) {
    std::cerr << "Wrong exit code: " << exit_code << "\n";
    ok = false;
  }
  return !ok;
}
