// Copyright 2026 Boto VR contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "UICommon/OnlineHttp.h"

#include <algorithm>
#include <chrono>
#include <string>
#include <utility>

#include "Common/HttpRequest.h"

namespace UICommon
{
namespace
{
constexpr std::chrono::milliseconds CONNECT_TIMEOUT{5000};
constexpr std::chrono::seconds TRANSFER_TIMEOUT{30};
}  // namespace

OnlineLibrary::HttpResponse OnlineRequest(const OnlineLibrary::HttpRequest& request)
{
  using OnlineLibrary::TransportFailure;
  using Clock = std::chrono::steady_clock;

  OnlineLibrary::HttpResponse answer;
  if (!request.output_path.empty())
  {
    answer.failure = TransportFailure::Other;
    return answer;
  }

  bool cancelled = false;
  bool too_large = false;
  const auto deadline = Clock::now() + TRANSFER_TIMEOUT;
  Common::HttpRequest http{CONNECT_TIMEOUT, [&](s64 total, s64 now, s64, s64) {
                             too_large = request.max_bytes != 0 &&
                                         static_cast<u64>(std::max(total, now)) > request.max_bytes;
                             cancelled = request.progress &&
                                         !request.progress(static_cast<u64>(now),
                                                           static_cast<u64>(std::max<s64>(total, 0)));
                             return !too_large && !cancelled && Clock::now() < deadline;
                           }};
  Common::HttpRequest::Headers headers;
  for (const OnlineLibrary::Header& header : request.headers)
    headers[header.name] = header.value;

  // Redirects are the library's to follow.
  constexpr auto ALL = Common::HttpRequest::AllowedReturnCodes::All;
  const Common::HttpRequest::Response body =
      request.method == OnlineLibrary::Method::Post ? http.Post(request.url, request.body, headers, ALL) :
                                                      http.Get(request.url, headers, ALL);
  if (!body)
  {
    answer.failure = too_large ? TransportFailure::TooLarge :
                     cancelled ? TransportFailure::Cancelled :
                                 TransportFailure::NoConnection;
    return answer;
  }
  if (request.max_bytes != 0 && body->size() > request.max_bytes)
  {
    answer.failure = TransportFailure::TooLarge;
    return answer;
  }
  answer.status = http.GetLastResponseCode();
  answer.body.assign(body->begin(), body->end());
  // HTTP/2's are in lower case.
  for (const auto& [name, lower] : {std::pair{"Location", "location"},
                                    {"Content-Type", "content-type"},
                                    {"Retry-After", "retry-after"}})
  {
    std::string value = http.GetHeaderValue(name);
    if (value.empty())
      value = http.GetHeaderValue(lower);
    if (!value.empty())
      answer.headers.push_back({name, std::move(value)});
  }
  return answer;
}
}  // namespace UICommon
