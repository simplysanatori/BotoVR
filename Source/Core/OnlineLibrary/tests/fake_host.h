// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright 2026 Boto VR contributors

#pragma once

// Test-only fake of the host's HTTP. Routes are matched by a substring of the URL, in order.

#include <cstdint>
#include <fstream>
#include <functional>
#include <string>
#include <vector>

#include "Common.h"

namespace OnlineLibrary::TestSupport {

struct Route {
  Method method;
  std::string url_part;
  std::function<HttpResponse(const HttpRequest&)> respond;
};

class FakeHost {
 public:
  void Add(Method method, const std::string& url_part, HttpResponse response) {
    routes_.push_back({method, url_part, [response](const HttpRequest&) { return response; }});
  }
  void AddHandler(Method method, const std::string& url_part, std::function<HttpResponse(const HttpRequest&)> fn) {
    routes_.push_back({method, url_part, std::move(fn)});
  }

  HttpFn Fn() {
    return [this](const HttpRequest& request) { return Dispatch(request); };
  }

  const std::vector<HttpRequest>& requests() const { return requests_; }

  // Serves `content` the way a real host does: honours Range (206 and append), writes to output_path.
  // When `break_after` is non-zero, stops after that many bytes and reports a dropped connection.
  static HttpResponse ServeFile(const HttpRequest& request, const std::string& content, uint64_t break_after = 0) {
    HttpResponse response;
    const uint64_t start = request.resume_from;
    if (start > content.size()) {
      response.status = 416;
      return response;
    }
    uint64_t end = content.size();
    bool dropped = false;
    if (break_after != 0 && start + break_after < end) {
      end = start + break_after;
      dropped = true;
    }
    if (!request.output_path.empty()) {
      std::ofstream out(request.output_path, start > 0 ? (std::ios::binary | std::ios::app)
                                                      : (std::ios::binary | std::ios::trunc));
      out.write(content.data() + start, static_cast<std::streamsize>(end - start));
      out.flush();
      response.file_bytes = (start > 0 ? start : 0) + (end - start);
    } else {
      response.body = content.substr(start, end - start);
      response.file_bytes = end;
    }
    response.status = start > 0 ? 206 : 200;
    if (dropped) {
      response.failure = TransportFailure::NoConnection;
    }
    return response;
  }

 private:
  HttpResponse Dispatch(const HttpRequest& request) {
    requests_.push_back(request);
    for (const Route& route : routes_) {
      if (route.method == request.method && request.url.find(route.url_part) != std::string::npos) {
        return route.respond(request);
      }
    }
    HttpResponse missing;
    missing.status = 404;
    missing.body = "{\"detail\":\"no route in test\"}";
    return missing;
  }

  std::vector<Route> routes_;
  std::vector<HttpRequest> requests_;
};

inline HttpResponse Json(int status, const std::string& body) {
  HttpResponse response;
  response.status = status;
  response.body = body;
  return response;
}

}  // namespace OnlineLibrary::TestSupport
