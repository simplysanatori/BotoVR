// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright 2026 Boto VR contributors

#include "curl_host.h"

#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace OnlineLibrary::TestSupport {
namespace {

std::atomic<unsigned> g_counter{0};

// Runs curl with an argument vector (no shell), returns its exit code and stdout.
int RunCurl(const std::vector<std::string>& args, std::string* out) {
  int pipe_fds[2];
  if (pipe(pipe_fds) != 0) {
    return -1;
  }
  const pid_t pid = fork();
  if (pid < 0) {
    return -1;
  }
  if (pid == 0) {
    dup2(pipe_fds[1], 1);
    close(pipe_fds[0]);
    close(pipe_fds[1]);
    const int devnull = open("/dev/null", O_WRONLY);
    if (devnull >= 0) {
      dup2(devnull, 2);  // curl's stderr could echo headers; keep it out of the test log
    }
    std::vector<char*> argv;
    for (const std::string& arg : args) {
      argv.push_back(const_cast<char*>(arg.c_str()));
    }
    argv.push_back(nullptr);
    execvp("curl", argv.data());
    _exit(127);
  }
  close(pipe_fds[1]);
  std::string text;
  char buffer[4096];
  ssize_t got = 0;
  while ((got = read(pipe_fds[0], buffer, sizeof(buffer))) > 0) {
    text.append(buffer, static_cast<size_t>(got));
  }
  close(pipe_fds[0]);
  int status = 0;
  waitpid(pid, &status, 0);
  if (out) {
    *out = text;
  }
  return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

std::string ReadFile(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

std::vector<Header> ParseHeaders(const std::string& raw) {
  // Keep only the last response block (curl may print several for interim responses).
  std::vector<Header> headers;
  std::istringstream lines(raw);
  std::string line;
  while (std::getline(lines, line)) {
    if (!line.empty() && line.back() == '\r') {
      line.pop_back();
    }
    if (line.rfind("HTTP/", 0) == 0) {
      headers.clear();
      continue;
    }
    const size_t colon = line.find(':');
    if (colon == std::string::npos) {
      continue;
    }
    std::string value = line.substr(colon + 1);
    while (!value.empty() && value.front() == ' ') {
      value.erase(value.begin());
    }
    headers.push_back({line.substr(0, colon), value});
  }
  return headers;
}

}  // namespace

HttpFn MakeCurlHost() {
  return [](const HttpRequest& request) {
    HttpResponse response;
    const auto dir = std::filesystem::temp_directory_path() /
                     ("olib_curl_" + std::to_string(getpid()) + "_" + std::to_string(g_counter++));
    std::filesystem::create_directories(dir);
    const std::string body_file = (dir / "body").string();
    const std::string header_file = (dir / "headers").string();

    std::vector<std::string> args = {"curl", "-sS", "--max-time", "30", "-o", body_file, "-D", header_file,
                                     "-w", "%{http_code}"};
    if (request.max_bytes > 0) {
      args.push_back("--max-filesize");
      args.push_back(std::to_string(request.max_bytes));
    }
    if (request.method == Method::Post) {
      const std::string post_file = (dir / "post").string();
      std::ofstream(post_file, std::ios::binary) << request.body;
      args.push_back("-X");
      args.push_back("POST");
      args.push_back("--data-binary");
      args.push_back("@" + post_file);
    }
    for (const Header& header : request.headers) {
      args.push_back("-H");
      args.push_back(header.name + ": " + header.value);
    }
    if (request.resume_from > 0) {
      args.push_back("-H");
      args.push_back("Range: bytes=" + std::to_string(request.resume_from) + "-");
    }
    args.push_back("--");
    args.push_back(request.url);

    std::string status_text;
    const int exit_code = RunCurl(args, &status_text);
    response.headers = ParseHeaders(ReadFile(header_file));
    response.status = std::atoi(status_text.c_str());
    if (exit_code == 6 || exit_code == 7 || exit_code == 18 || exit_code == 28 || exit_code == 35 ||
        exit_code == 52 || exit_code == 56) {
      response.failure = TransportFailure::NoConnection;
    } else if (exit_code == 63) {
      response.failure = TransportFailure::TooLarge;
    } else if (exit_code != 0) {
      response.failure = TransportFailure::Other;
    }

    // Only a 2xx answer writes the file; a 200 to a Range request restarts it.
    const std::string body = ReadFile(body_file);
    if (request.output_path.empty()) {
      response.body = body;  // error bodies are needed too, e.g. the device flow's "detail"
      response.file_bytes = body.size();
    } else if (response.status >= 200 && response.status < 300) {
      {
        const bool append = request.resume_from > 0 && response.status == 206;
        std::ofstream out(request.output_path, std::ios::binary | (append ? std::ios::app : std::ios::trunc));
        out.write(body.data(), static_cast<std::streamsize>(body.size()));
        out.close();
        response.file_bytes = static_cast<uint64_t>(std::filesystem::file_size(request.output_path));
      }
    }
    if (response.failure == TransportFailure::None && request.progress && !request.progress(body.size(), 0)) {
      response.failure = TransportFailure::Cancelled;
    }
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
    return response;
  };
}

}  // namespace OnlineLibrary::TestSupport
