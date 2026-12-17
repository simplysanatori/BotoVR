// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright 2026 Boto VR contributors

#include "Json.h"

#include <cmath>

// Picojson is renamed for this library so it cannot clash with a host's own copy.
// Only this file includes it.
#define picojson OnlineLibraryPicojson
#include "third_party/picojson/picojson.h"

namespace OnlineLibrary {
namespace {

constexpr size_t kMaxJsonBytes = 16 * 1024 * 1024;
constexpr int kMaxJsonDepth = 64;
// Integers above 2^53 are not exact in a double, so refuse them rather than round.
constexpr double kMaxExactInteger = 9007199254740992.0;

// Counts how deep the nesting goes, ignoring brackets inside strings.
bool NestingWithinLimit(const std::string& text) {
  int depth = 0;
  bool in_string = false;
  bool escaped = false;
  for (const char c : text) {
    if (in_string) {
      if (escaped) {
        escaped = false;
      } else if (c == '\\') {
        escaped = true;
      } else if (c == '"') {
        in_string = false;
      }
      continue;
    }
    if (c == '"') {
      in_string = true;
    } else if (c == '[' || c == '{') {
      if (++depth > kMaxJsonDepth) {
        return false;
      }
    } else if (c == ']' || c == '}') {
      --depth;
    }
  }
  return true;
}

}  // namespace

struct JsonNode::Impl {
  picojson::value value;
};

JsonNode::JsonNode() = default;

JsonNode::JsonNode(std::shared_ptr<const Impl> impl) : impl_(std::move(impl)) {}

Result<JsonNode> JsonNode::Parse(const std::string& text) {
  if (text.size() > kMaxJsonBytes || !NestingWithinLimit(text)) {
    return Error{ErrorCode::BadResponse, 0, "The server sent a JSON body that is too large or too deep."};
  }
  try {
    auto impl = std::make_shared<Impl>();
    const std::string error = picojson::parse(impl->value, text);
    if (!error.empty()) {
      return Error{ErrorCode::BadResponse, 0, "The server sent a body that is not valid JSON."};
    }
    return JsonNode(std::move(impl));
  } catch (...) {
    return Error{ErrorCode::BadResponse, 0, "The server sent a body that could not be read."};
  }
}

bool JsonNode::IsNull() const { return !impl_ || impl_->value.is<picojson::null>(); }
bool JsonNode::IsObject() const { return impl_ && impl_->value.is<picojson::object>(); }
bool JsonNode::IsArray() const { return impl_ && impl_->value.is<picojson::array>(); }
bool JsonNode::IsString() const { return impl_ && impl_->value.is<std::string>(); }
bool JsonNode::IsNumber() const { return impl_ && impl_->value.is<double>(); }
bool JsonNode::IsBool() const { return impl_ && impl_->value.is<bool>(); }

bool JsonNode::HasMember(const std::string& key) const {
  if (!IsObject()) {
    return false;
  }
  return impl_->value.get<picojson::object>().count(key) != 0;
}

JsonNode JsonNode::Member(const std::string& key) const {
  if (!IsObject()) {
    return JsonNode();
  }
  const picojson::object& object = impl_->value.get<picojson::object>();
  const auto found = object.find(key);
  if (found == object.end()) {
    return JsonNode();
  }
  auto child = std::make_shared<Impl>();
  child->value = found->second;
  return JsonNode(std::move(child));
}

bool JsonNode::GetString(const std::string& key, std::string* out) const {
  const JsonNode node = Member(key);
  return node.StringValue(out);
}

bool JsonNode::GetInt(const std::string& key, int64_t* out) const {
  const JsonNode node = Member(key);
  return node.IntValue(out);
}

bool JsonNode::GetBool(const std::string& key, bool* out) const {
  if (!IsObject()) {
    return false;
  }
  const JsonNode node = Member(key);
  if (!node.IsBool()) {
    return false;
  }
  *out = impl_->value.get<picojson::object>().at(key).get<bool>();
  return true;
}

bool JsonNode::Items(size_t max_items, std::vector<JsonNode>* out) const {
  out->clear();
  if (!IsArray()) {
    return false;
  }
  const picojson::array& array = impl_->value.get<picojson::array>();
  if (array.size() > max_items) {
    return false;
  }
  out->reserve(array.size());
  for (const picojson::value& element : array) {
    auto child = std::make_shared<Impl>();
    child->value = element;
    out->push_back(JsonNode(std::move(child)));
  }
  return true;
}

bool JsonNode::StringValue(std::string* out) const {
  if (!IsString()) {
    return false;
  }
  *out = impl_->value.get<std::string>();
  return true;
}

bool JsonNode::IntValue(int64_t* out) const {
  if (!IsNumber()) {
    return false;
  }
  const double number = impl_->value.get<double>();
  if (!std::isfinite(number) || std::floor(number) != number || std::fabs(number) > kMaxExactInteger) {
    return false;
  }
  *out = static_cast<int64_t>(number);
  return true;
}

}  // namespace OnlineLibrary
