// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright 2026 Boto VR contributors

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

#include "Common.h"

namespace OnlineLibrary {

enum class HashKind { Crc32, Md5, Sha1 };

// Streaming hash. Finish() returns lower-case hex.
class Hasher {
 public:
  explicit Hasher(HashKind kind);
  void Update(const void* data, size_t size);
  std::string Finish();

 private:
  void Md5Block(const uint8_t* block);
  void Sha1Block(const uint8_t* block);

  HashKind kind_;
  uint64_t total_bytes_ = 0;
  std::array<uint8_t, 64> buffer_{};
  size_t buffered_ = 0;
  uint32_t crc_ = 0xffffffffu;
  std::array<uint32_t, 4> md5_state_{};
  std::array<uint32_t, 5> sha1_state_{};
};

// Hashes a file the host gave us, in chunks. Fails with DiskError if it cannot be read.
Result<std::string> HashFile(const std::string& path, HashKind kind);

// Checks that text is the right length of lower- or upper-case hex for the kind.
bool IsHexDigest(const std::string& text, HashKind kind);

}  // namespace OnlineLibrary
