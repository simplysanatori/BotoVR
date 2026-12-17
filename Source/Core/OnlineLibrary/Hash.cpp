// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright 2026 Boto VR contributors

#include "Hash.h"

#include <cmath>
#include <cstring>
#include <fstream>
#include <vector>

namespace OnlineLibrary {
namespace {

constexpr size_t kReadChunk = 1024 * 1024;

constexpr std::array<uint32_t, 256> MakeCrcTable() {
  std::array<uint32_t, 256> table{};
  for (uint32_t i = 0; i < 256; ++i) {
    uint32_t value = i;
    for (int bit = 0; bit < 8; ++bit) {
      value = (value & 1) ? (0xedb88320u ^ (value >> 1)) : (value >> 1);
    }
    table[i] = value;
  }
  return table;
}

constexpr std::array<uint32_t, 256> kCrcTable = MakeCrcTable();

uint32_t RotateLeft(uint32_t value, unsigned bits) {
  return (value << bits) | (value >> (32 - bits));
}

// The MD5 sine table, as RFC 1321 defines it.
const std::array<uint32_t, 64>& Md5Constants() {
  static const std::array<uint32_t, 64> table = [] {
    std::array<uint32_t, 64> out{};
    for (int i = 0; i < 64; ++i) {
      out[i] = static_cast<uint32_t>(std::fabs(std::sin(i + 1.0)) * 4294967296.0);
    }
    return out;
  }();
  return table;
}

constexpr unsigned kMd5Shifts[64] = {7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
                                     5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20,
                                     4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
                                     6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21};

std::string ToHex(const uint8_t* bytes, size_t count) {
  static const char kDigits[] = "0123456789abcdef";
  std::string out;
  out.reserve(count * 2);
  for (size_t i = 0; i < count; ++i) {
    out += kDigits[bytes[i] >> 4];
    out += kDigits[bytes[i] & 0xf];
  }
  return out;
}

}  // namespace

Hasher::Hasher(HashKind kind) : kind_(kind) {
  if (kind_ == HashKind::Md5) {
    md5_state_ = {0x67452301u, 0xefcdab89u, 0x98badcfeu, 0x10325476u};
  } else if (kind_ == HashKind::Sha1) {
    sha1_state_ = {0x67452301u, 0xefcdab89u, 0x98badcfeu, 0x10325476u, 0xc3d2e1f0u};
  }
}

void Hasher::Update(const void* data, size_t size) {
  const auto* bytes = static_cast<const uint8_t*>(data);
  total_bytes_ += size;
  if (kind_ == HashKind::Crc32) {
    for (size_t i = 0; i < size; ++i) {
      crc_ = kCrcTable[(crc_ ^ bytes[i]) & 0xff] ^ (crc_ >> 8);
    }
    return;
  }
  for (size_t i = 0; i < size; ++i) {
    buffer_[buffered_++] = bytes[i];
    if (buffered_ == buffer_.size()) {
      if (kind_ == HashKind::Md5) {
        Md5Block(buffer_.data());
      } else {
        Sha1Block(buffer_.data());
      }
      buffered_ = 0;
    }
  }
}

std::string Hasher::Finish() {
  if (kind_ == HashKind::Crc32) {
    const uint32_t value = ~crc_;
    const uint8_t bytes[4] = {static_cast<uint8_t>(value >> 24), static_cast<uint8_t>(value >> 16),
                              static_cast<uint8_t>(value >> 8), static_cast<uint8_t>(value)};
    return ToHex(bytes, 4);
  }

  // Pad with 0x80, zeros, then the message length in bits (little-endian for MD5, big-endian for SHA-1).
  const uint64_t bit_length = total_bytes_ * 8;
  buffer_[buffered_++] = 0x80;
  if (buffered_ > 56) {
    std::memset(buffer_.data() + buffered_, 0, buffer_.size() - buffered_);
    buffered_ = buffer_.size();
    if (kind_ == HashKind::Md5) {
      Md5Block(buffer_.data());
    } else {
      Sha1Block(buffer_.data());
    }
    buffered_ = 0;
  }
  std::memset(buffer_.data() + buffered_, 0, 56 - buffered_);
  for (int i = 0; i < 8; ++i) {
    const int shift = kind_ == HashKind::Md5 ? 8 * i : 56 - 8 * i;
    buffer_[56 + i] = static_cast<uint8_t>(bit_length >> shift);
  }
  if (kind_ == HashKind::Md5) {
    Md5Block(buffer_.data());
    uint8_t out[16];
    for (int word = 0; word < 4; ++word) {
      for (int i = 0; i < 4; ++i) {
        out[word * 4 + i] = static_cast<uint8_t>(md5_state_[word] >> (8 * i));
      }
    }
    return ToHex(out, 16);
  }
  Sha1Block(buffer_.data());
  uint8_t out[20];
  for (int word = 0; word < 5; ++word) {
    for (int i = 0; i < 4; ++i) {
      out[word * 4 + i] = static_cast<uint8_t>(sha1_state_[word] >> (24 - 8 * i));
    }
  }
  return ToHex(out, 20);
}

void Hasher::Md5Block(const uint8_t* block) {
  uint32_t m[16];
  for (int i = 0; i < 16; ++i) {
    m[i] = static_cast<uint32_t>(block[i * 4]) | (static_cast<uint32_t>(block[i * 4 + 1]) << 8) |
           (static_cast<uint32_t>(block[i * 4 + 2]) << 16) | (static_cast<uint32_t>(block[i * 4 + 3]) << 24);
  }
  const auto& k = Md5Constants();
  uint32_t a = md5_state_[0];
  uint32_t b = md5_state_[1];
  uint32_t c = md5_state_[2];
  uint32_t d = md5_state_[3];
  for (int i = 0; i < 64; ++i) {
    uint32_t f;
    int g;
    if (i < 16) {
      f = (b & c) | (~b & d);
      g = i;
    } else if (i < 32) {
      f = (d & b) | (~d & c);
      g = (5 * i + 1) % 16;
    } else if (i < 48) {
      f = b ^ c ^ d;
      g = (3 * i + 5) % 16;
    } else {
      f = c ^ (b | ~d);
      g = (7 * i) % 16;
    }
    const uint32_t next = d;
    d = c;
    c = b;
    b = b + RotateLeft(a + f + k[i] + m[g], kMd5Shifts[i]);
    a = next;
  }
  md5_state_[0] += a;
  md5_state_[1] += b;
  md5_state_[2] += c;
  md5_state_[3] += d;
}

void Hasher::Sha1Block(const uint8_t* block) {
  uint32_t w[80];
  for (int i = 0; i < 16; ++i) {
    w[i] = (static_cast<uint32_t>(block[i * 4]) << 24) | (static_cast<uint32_t>(block[i * 4 + 1]) << 16) |
           (static_cast<uint32_t>(block[i * 4 + 2]) << 8) | static_cast<uint32_t>(block[i * 4 + 3]);
  }
  for (int i = 16; i < 80; ++i) {
    w[i] = RotateLeft(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
  }
  uint32_t a = sha1_state_[0];
  uint32_t b = sha1_state_[1];
  uint32_t c = sha1_state_[2];
  uint32_t d = sha1_state_[3];
  uint32_t e = sha1_state_[4];
  for (int i = 0; i < 80; ++i) {
    uint32_t f;
    uint32_t k;
    if (i < 20) {
      f = (b & c) | (~b & d);
      k = 0x5a827999u;
    } else if (i < 40) {
      f = b ^ c ^ d;
      k = 0x6ed9eba1u;
    } else if (i < 60) {
      f = (b & c) | (b & d) | (c & d);
      k = 0x8f1bbcdcu;
    } else {
      f = b ^ c ^ d;
      k = 0xca62c1d6u;
    }
    const uint32_t temp = RotateLeft(a, 5) + f + e + k + w[i];
    e = d;
    d = c;
    c = RotateLeft(b, 30);
    b = a;
    a = temp;
  }
  sha1_state_[0] += a;
  sha1_state_[1] += b;
  sha1_state_[2] += c;
  sha1_state_[3] += d;
  sha1_state_[4] += e;
}

Result<std::string> HashFile(const std::string& path, HashKind kind) {
  std::ifstream in(path, std::ios::binary);
  if (!in) {
    return Error{ErrorCode::DiskError, 0, "The downloaded file could not be read for its hash."};
  }
  Hasher hasher(kind);
  std::vector<char> chunk(kReadChunk);
  while (in) {
    in.read(chunk.data(), static_cast<std::streamsize>(chunk.size()));
    const std::streamsize got = in.gcount();
    if (got > 0) {
      hasher.Update(chunk.data(), static_cast<size_t>(got));
    }
  }
  if (in.bad()) {
    return Error{ErrorCode::DiskError, 0, "The downloaded file could not be read for its hash."};
  }
  return hasher.Finish();
}

bool IsHexDigest(const std::string& text, HashKind kind) {
  const size_t expected = kind == HashKind::Crc32 ? 8 : kind == HashKind::Md5 ? 32 : 40;
  if (text.size() != expected) {
    return false;
  }
  for (const char c : text) {
    const bool hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
    if (!hex) {
      return false;
    }
  }
  return true;
}

}  // namespace OnlineLibrary
