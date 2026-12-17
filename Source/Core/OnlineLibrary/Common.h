// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright 2026 Boto VR contributors

#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace OnlineLibrary {

// Typed failures. Every public call returns one of these or a result.
enum class ErrorCode {
  NoConnection,   // the host could not reach the server
  Unauthorized,   // HTTP 401: missing, wrong or expired credentials
  Forbidden,      // HTTP 403: credentials are fine but the scope is not
  NotFound,       // HTTP 404
  RateLimited,    // HTTP 429
  BadResponse,    // the server sent something we cannot use, or a size or hash check failed
  Cancelled,      // the host's progress callback returned false
  DiskError,      // the host could not write or the library could not rename
  Conflict,       // HTTP 409 on a save upload: the server refuses to overwrite
  Insecure,       // plain http without ClientOptions::allow_plain_http
  InvalidInput,   // a value from the host is malformed (address, token, name)
  Redirect,       // a redirect to another origin, which is never followed
  TooLarge,       // a response or file is bigger than the cap
};

struct Error {
  ErrorCode code = ErrorCode::BadResponse;
  int http_status = 0;     // 0 when no HTTP response was involved
  std::string message;     // safe to show: never contains a token, key or secret
};

struct Unit {};

// A value or an Error. No exceptions are thrown across the public API.
template <typename T>
class Result {
 public:
  Result(T value) : data_(std::move(value)) {}  // NOLINT: implicit by design
  Result(Error error) : data_(std::move(error)) {}  // NOLINT: implicit by design

  bool ok() const { return std::holds_alternative<T>(data_); }
  explicit operator bool() const { return ok(); }
  const T& value() const { return std::get<T>(data_); }
  T& value() { return std::get<T>(data_); }
  const Error& error() const { return std::get<Error>(data_); }

 private:
  std::variant<T, Error> data_;
};

using Status = Result<Unit>;

struct Header {
  std::string name;
  std::string value;
};

// Called with bytes done and the total if known (0 when unknown).
// Return false to cancel; the transfer stops and the partial file is kept.
using ProgressFn = std::function<bool(uint64_t done, uint64_t total)>;

enum class Method { Get, Post };

struct HttpRequest {
  Method method = Method::Get;
  std::string url;                 // absolute, already checked by the library
  std::vector<Header> headers;     // auth goes here, never in the URL
  std::string body;                // in-memory request body (JSON or multipart)
  // Empty: the host returns the body in HttpResponse::body.
  // Set: the host streams the body into this file. Append when resume_from > 0.
  std::string output_path;
  uint64_t resume_from = 0;        // send "Range: bytes=N-" and append
  uint64_t max_bytes = 0;          // hard cap on the body or file size; the host stops past it
  ProgressFn progress;             // may be empty
};

// What went wrong on the host's side, if anything. Reported instead of an HTTP status.
enum class TransportFailure {
  None,
  NoConnection,
  Cancelled,
  DiskError,
  TooLarge,
  Other,
};

struct HttpResponse {
  int status = 0;
  std::vector<Header> headers;
  std::string body;                // only when output_path was empty
  uint64_t file_bytes = 0;         // size of output_path after the call
  TransportFailure failure = TransportFailure::None;
};

// The host's HTTP. It must not follow redirects (the library does that, and only
// to the same origin), must enforce max_bytes, and must not log headers or bodies.
// It writes output_path only for a 2xx answer. A 200 answer to a Range request
// means the host restarted the file: truncate it. Errors are reported in
// HttpResponse::failure, not by throwing.
using HttpFn = std::function<HttpResponse(const HttpRequest&)>;

struct ClientOptions {
  // Plain http is refused unless this is true. Certificate checks are never relaxed here.
  bool allow_plain_http = false;
};

// Turns what the user typed into "scheme://host[:port][/prefix]" with no trailing slash.
// Adds https:// when no scheme is given. Refuses credentials, queries and fragments.
Result<std::string> NormalizeServerUrl(const std::string& input, const ClientOptions& options);

// A file name the server gave us, checked before it becomes a local path.
// Rejects separators, "..", NUL and control characters, drive letters, ':',
// Windows reserved names (CON, NUL, COM1...), trailing dots or spaces, and names over 200 bytes.
Result<std::string> CheckFileName(const std::string& name);

// Removes every occurrence of each non-empty secret and caps the length.
std::string RedactText(std::string text, const std::vector<std::string>& secrets);

// The origin (scheme, host, port) of an absolute URL, lower-cased; empty if not absolute.
std::string UrlOrigin(const std::string& url);

// Percent-encodes everything outside the RFC 3986 unreserved set.
std::string PercentEncode(const std::string& text);

// Looks up a header by name, case-insensitively.
std::string FindHeader(const std::vector<Header>& headers, const std::string& name);

}  // namespace OnlineLibrary
