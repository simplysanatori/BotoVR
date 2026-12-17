// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright 2026 Boto VR contributors

#include "Common.h"

#include <algorithm>
#include <cctype>
#include <cstdio>

namespace OnlineLibrary {
namespace {

constexpr size_t kMaxUrlLength = 2048;
constexpr size_t kMaxFileNameLength = 200;
constexpr size_t kMaxErrorTextLength = 300;

std::string Trim(const std::string& text) {
  const auto is_space = [](unsigned char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
  size_t begin = 0;
  size_t end = text.size();
  while (begin < end && is_space(static_cast<unsigned char>(text[begin]))) {
    ++begin;
  }
  while (end > begin && is_space(static_cast<unsigned char>(text[end - 1]))) {
    --end;
  }
  return text.substr(begin, end - begin);
}

std::string Lower(std::string text) {
  for (char& c : text) {
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  }
  return text;
}

bool IsControlOrSpace(unsigned char c) {
  return c <= 0x20 || c == 0x7f;
}

bool IsReservedWindowsName(const std::string& name) {
  // Reserved with or without an extension: "CON.txt" is still CON on Windows.
  std::string stem = Lower(name);
  const size_t dot = stem.find('.');
  if (dot != std::string::npos) {
    stem = stem.substr(0, dot);
  }
  static const char* const kReserved[] = {
      "con", "prn", "aux", "nul", "com1", "com2", "com3", "com4", "com5", "com6", "com7", "com8", "com9",
      "lpt1", "lpt2", "lpt3", "lpt4", "lpt5", "lpt6", "lpt7", "lpt8", "lpt9"};
  for (const char* reserved : kReserved) {
    if (stem == reserved) {
      return true;
    }
  }
  return false;
}

}  // namespace

Result<std::string> NormalizeServerUrl(const std::string& input, const ClientOptions& options) {
  const std::string text = Trim(input);
  if (text.empty() || text.size() > kMaxUrlLength) {
    return Error{ErrorCode::InvalidInput, 0, "The server address is empty or too long."};
  }
  for (const unsigned char c : text) {
    if (IsControlOrSpace(c)) {
      return Error{ErrorCode::InvalidInput, 0, "The server address has spaces or control characters."};
    }
  }

  std::string scheme = "https";
  std::string rest = text;
  const size_t separator = text.find("://");
  if (separator != std::string::npos) {
    scheme = Lower(text.substr(0, separator));
    rest = text.substr(separator + 3);
    if (scheme != "http" && scheme != "https") {
      return Error{ErrorCode::InvalidInput, 0, "The server address must start with http or https."};
    }
  }

  if (rest.find('?') != std::string::npos || rest.find('#') != std::string::npos) {
    return Error{ErrorCode::InvalidInput, 0, "The server address must not have a query or fragment."};
  }

  const size_t slash = rest.find('/');
  std::string authority = Lower(slash == std::string::npos ? rest : rest.substr(0, slash));
  std::string path = slash == std::string::npos ? "" : rest.substr(slash);

  if (authority.empty() || authority.find('@') != std::string::npos) {
    // A user name or password in the address would end up in logs; refuse it.
    return Error{ErrorCode::InvalidInput, 0, "The server address is empty or has a user name in it."};
  }
  for (const unsigned char c : authority) {
    const bool allowed = std::isalnum(c) || c == '.' || c == '-' || c == ':' || c == '[' || c == ']' || c == '_';
    if (!allowed) {
      return Error{ErrorCode::InvalidInput, 0, "The server host name has characters that are not allowed."};
    }
  }

  while (!path.empty() && path.back() == '/') {
    path.pop_back();
  }
  if (path.find("/../") != std::string::npos || path.find("/./") != std::string::npos ||
      path.find("//") != std::string::npos || (path.size() >= 3 && path.substr(path.size() - 3) == "/..")) {
    return Error{ErrorCode::InvalidInput, 0, "The server path prefix must not have empty or dot segments."};
  }

  if (scheme == "http" && !options.allow_plain_http) {
    return Error{ErrorCode::Insecure, 0,
                 "This server uses plain http. Turn on the plain http option to allow it, or use https."};
  }

  return scheme + "://" + authority + path;
}

Result<std::string> CheckFileName(const std::string& name) {
  if (name.empty() || name.size() > kMaxFileNameLength) {
    return Error{ErrorCode::BadResponse, 0, "A file name from the server is empty or too long."};
  }
  for (const unsigned char c : name) {
    if (c < 0x20 || c == 0x7f || c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' ||
        c == '<' || c == '>' || c == '|') {
      return Error{ErrorCode::BadResponse, 0, "A file name from the server has characters that are not allowed."};
    }
  }
  if (name.find("..") != std::string::npos) {
    return Error{ErrorCode::BadResponse, 0, "A file name from the server has a \"..\" part."};
  }
  if (name.front() == '.' || name.front() == ' ' || name.back() == '.' || name.back() == ' ') {
    return Error{ErrorCode::BadResponse, 0, "A file name from the server starts or ends with a dot or space."};
  }
  if (IsReservedWindowsName(name)) {
    return Error{ErrorCode::BadResponse, 0, "A file name from the server is a reserved name."};
  }
  return name;
}

std::string RedactText(std::string text, const std::vector<std::string>& secrets) {
  for (const std::string& secret : secrets) {
    if (secret.size() < 4) {
      continue;  // a tiny value would mangle ordinary text
    }
    size_t at = 0;
    while ((at = text.find(secret, at)) != std::string::npos) {
      text.replace(at, secret.size(), "[redacted]");
      at += 10;
    }
  }
  // Keep only printable bytes so a hostile server cannot inject control codes into messages.
  std::string clean;
  clean.reserve(std::min(text.size(), kMaxErrorTextLength));
  for (const unsigned char c : text) {
    if (clean.size() >= kMaxErrorTextLength) {
      clean += "...";
      break;
    }
    clean += (c < 0x20 || c == 0x7f) ? ' ' : static_cast<char>(c);
  }
  return clean;
}

std::string UrlOrigin(const std::string& url) {
  const size_t separator = url.find("://");
  if (separator == std::string::npos || separator == 0) {
    return "";
  }
  const size_t start = separator + 3;
  size_t end = url.find_first_of("/?#", start);
  if (end == std::string::npos) {
    end = url.size();
  }
  if (end == start) {
    return "";
  }
  return Lower(url.substr(0, separator)) + "://" + Lower(url.substr(start, end - start));
}

std::string PercentEncode(const std::string& text) {
  static const char kHex[] = "0123456789ABCDEF";
  std::string out;
  out.reserve(text.size());
  for (const unsigned char c : text) {
    if (std::isalnum(c) || c == '-' || c == '.' || c == '_' || c == '~') {
      out += static_cast<char>(c);
    } else {
      out += '%';
      out += kHex[c >> 4];
      out += kHex[c & 0xf];
    }
  }
  return out;
}

std::string FindHeader(const std::vector<Header>& headers, const std::string& name) {
  const std::string wanted = Lower(name);
  for (const Header& header : headers) {
    if (Lower(header.name) == wanted) {
      return header.value;
    }
  }
  return "";
}

}  // namespace OnlineLibrary
