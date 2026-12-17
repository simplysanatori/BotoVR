// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright 2026 Boto VR contributors

#pragma once

// Internal. Hides picojson behind a small read-only node type, so no public header
// needs picojson. Every accessor checks the type first and never throws.

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "Common.h"

namespace OnlineLibrary {

class JsonNode {
 public:
  struct Impl;

  JsonNode();  // a null node

  // Refuses text over 16 MiB or nested deeper than 64 levels.
  static Result<JsonNode> Parse(const std::string& text);

  bool IsNull() const;
  bool IsObject() const;
  bool IsArray() const;
  bool IsString() const;
  bool IsNumber() const;
  bool IsBool() const;

  bool HasMember(const std::string& key) const;
  JsonNode Member(const std::string& key) const;  // null node when absent or not an object

  // Typed member reads. Each returns false when the member is absent or the wrong type.
  bool GetString(const std::string& key, std::string* out) const;
  bool GetInt(const std::string& key, int64_t* out) const;
  bool GetBool(const std::string& key, bool* out) const;
  // The array's elements. Returns false (and leaves out empty) when this is not an array or has more than max_items.
  bool Items(size_t max_items, std::vector<JsonNode>* out) const;

  bool StringValue(std::string* out) const;
  bool IntValue(int64_t* out) const;

 private:
  explicit JsonNode(std::shared_ptr<const Impl> impl);
  std::shared_ptr<const Impl> impl_;
};

}  // namespace OnlineLibrary
