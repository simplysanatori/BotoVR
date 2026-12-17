// Copyright 2026 Boto VR contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "UICommon/OnlineHttp.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>

#include <fmt/format.h>

#include "Common/FileUtil.h"
#include "Common/HttpRequest.h"
#include "Common/IOFile.h"
#include "Common/Logging/Log.h"
#include "Common/StringUtil.h"

namespace UICommon
{
namespace
{
constexpr std::chrono::milliseconds CONNECT_TIMEOUT{5000};
// A server may pack a game first.
constexpr std::chrono::milliseconds FILE_TIMEOUT{30000};
constexpr std::chrono::seconds TRANSFER_TIMEOUT{30};

// Tailscale's own example for its proxy without a network device (--socks5-server).
constexpr const char* TAILNET_PROXY = "socks5h://127.0.0.1:1055";
// A tailnet path that has not been used for a while takes a few seconds to come up.
constexpr std::chrono::milliseconds PROXY_TIMEOUT{5000};
constexpr std::chrono::seconds PROXY_ASK_AGAIN{30};

std::mutex s_proxy_mutex;
bool s_proxy_works = false;
std::chrono::steady_clock::time_point s_proxy_asked;
bool s_proxy_was_asked = false;

std::string_view GetHost(std::string_view address)
{
  if (const std::size_t scheme = address.find("://"); scheme != std::string_view::npos)
    address.remove_prefix(scheme + 3);
  address = address.substr(0, address.find_first_of("/?#"));
  if (const std::size_t user = address.rfind('@'); user != std::string_view::npos)
    address.remove_prefix(user + 1);
  if (address.starts_with('['))
    return address.substr(0, address.find(']') + 1);
  return address.substr(0, address.find(':'));
}

// The server answers through the proxy: asked once, and again later after a no.
bool UseTailnetProxy(const std::string& url)
{
  std::lock_guard lock(s_proxy_mutex);
  const auto now = std::chrono::steady_clock::now();
  if (s_proxy_works || (s_proxy_was_asked && now - s_proxy_asked < PROXY_ASK_AGAIN))
    return s_proxy_works;
  const std::size_t path = url.find('/', url.find("://") + 3);
  Common::HttpRequest probe{PROXY_TIMEOUT};
  probe.SetPrivate();
  probe.SetProxy(TAILNET_PROXY);
  s_proxy_works = probe.Get(url.substr(0, path) + '/', {},
                            Common::HttpRequest::AllowedReturnCodes::All).has_value();
  s_proxy_asked = now;
  s_proxy_was_asked = true;
  // (No address: the server may be the player's own.)
  if (s_proxy_works)
    NOTICE_LOG_FMT(COMMON, "A Tailscale server is reached through Tailscale's proxy on this machine.");
  return s_proxy_works;
}
}  // namespace

bool IsTailnetAddress(std::string_view address)
{
  std::string host(GetHost(address));
  Common::ToLower(&host);
  if (host.ends_with(".ts.net"))
    return true;
  // 100.64.0.0/10
  unsigned a = 0, b = 0, c = 0, d = 0;
  char end = 0;
  return std::sscanf(host.c_str(), "%3u.%3u.%3u.%3u%c", &a, &b, &c, &d, &end) == 4 && a == 100 &&
         b >= 64 && b <= 127 && c <= 255 && d <= 255;
}

OnlineLibrary::HttpResponse OnlineRequest(const OnlineLibrary::HttpRequest& request)
{
  using OnlineLibrary::TransportFailure;
  using Clock = std::chrono::steady_clock;

  OnlineLibrary::HttpResponse answer;
  const bool to_file = !request.output_path.empty();
  bool cancelled = false;
  bool too_large = false;
  const auto deadline = Clock::now() + TRANSFER_TIMEOUT;
  const Common::HttpRequest* self = nullptr;
  Common::HttpRequest http{to_file ? FILE_TIMEOUT : CONNECT_TIMEOUT, [&](s64 total, s64 now, s64, s64) {
                             // A 200 to a resumed request is all of it again.
                             const u64 before =
                                 self && self->GetLastResponseCode() == 206 ? request.resume_from : 0;
                             const u64 size = before + static_cast<u64>(std::max(total, now));
                             too_large = request.max_bytes != 0 && size > request.max_bytes;
                             cancelled = request.progress &&
                                         !request.progress(before + static_cast<u64>(now),
                                                           total > 0 ? size : 0);
                             // A game takes as long as it takes; a transfer that stands still ends.
                             return !too_large && !cancelled && (to_file || Clock::now() < deadline);
                           }};
  self = &http;
  http.SetPrivate();
  if (IsTailnetAddress(request.url) && UseTailnetProxy(request.url))
    http.SetProxy(TAILNET_PROXY);
  Common::HttpRequest::Headers headers;
  for (const OnlineLibrary::Header& header : request.headers)
    headers[header.name] = header.value;

  // Redirects are the library's to follow.
  constexpr auto ALL = Common::HttpRequest::AllowedReturnCodes::All;
  Common::HttpRequest::Response body;
  bool wrote = false;
  if (to_file)
  {
    File::IOFile file(request.output_path, request.resume_from != 0 ? "r+b" : "wb");
    if (!file || (request.resume_from != 0 &&
                  !file.Seek(static_cast<s64>(request.resume_from), File::SeekOrigin::Begin)))
    {
      answer.failure = TransportFailure::DiskError;
      return answer;
    }
    if (request.resume_from != 0)
      headers["Range"] = fmt::format("bytes={}-", request.resume_from);
    std::string redirect;
    body = http.GetToFile(request.url, &file, &wrote, &redirect, headers, request.resume_from);
    const bool written = file.IsGood() && file.Close();
    if (!written)
    {
      answer.failure = TransportFailure::DiskError;
      return answer;
    }
    answer.file_bytes = File::GetSize(request.output_path);
    if (!wrote && answer.file_bytes == 0)
      File::Delete(request.output_path, File::IfAbsentBehavior::NoConsoleWarning);
  }
  else if (request.method == OnlineLibrary::Method::Post)
  {
    body = http.Post(request.url, request.body, headers, ALL);
  }
  else
  {
    body = http.Get(request.url, headers, ALL);
  }
  if (!body)
  {
    answer.failure = too_large ? TransportFailure::TooLarge :
                     cancelled ? TransportFailure::Cancelled :
                                 TransportFailure::NoConnection;
    return answer;
  }
  // A web page in place of the file.
  if (to_file && !wrote && http.GetLastResponseCode() == 200 && !body->empty())
  {
    answer.failure = TransportFailure::Other;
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
