// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright 2026 Boto VR contributors

#include <gtest/gtest.h>

#include <fstream>
#include <string>

#include "Hash.h"

namespace OnlineLibrary {
namespace {

std::string Digest(HashKind kind, const std::string& text) {
  Hasher hasher(kind);
  hasher.Update(text.data(), text.size());
  return hasher.Finish();
}

// Reference values from Python's hashlib and zlib.
TEST(Hash, Md5KnownAnswers) {
  EXPECT_EQ(Digest(HashKind::Md5, ""), "d41d8cd98f00b204e9800998ecf8427e");
  EXPECT_EQ(Digest(HashKind::Md5, "abc"), "900150983cd24fb0d6963f7d28e17f72");
  EXPECT_EQ(Digest(HashKind::Md5, std::string(100, 'a')), "36a92cc94a9e0fa21f625f8bfb007adf");
}

TEST(Hash, Sha1KnownAnswers) {
  EXPECT_EQ(Digest(HashKind::Sha1, ""), "da39a3ee5e6b4b0d3255bfef95601890afd80709");
  EXPECT_EQ(Digest(HashKind::Sha1, "abc"), "a9993e364706816aba3e25717850c26c9cd0d89d");
  EXPECT_EQ(Digest(HashKind::Sha1, std::string(100, 'a')), "7f9000257a4918d7072655ea468540cdcbd42e0c");
}

TEST(Hash, Crc32KnownAnswers) {
  EXPECT_EQ(Digest(HashKind::Crc32, ""), "00000000");
  EXPECT_EQ(Digest(HashKind::Crc32, "123456789"), "cbf43926");
  EXPECT_EQ(Digest(HashKind::Crc32, std::string(100, 'a')), "af707a64");
}

TEST(Hash, StreamingMatchesOneShot) {
  const std::string text(1000, 'q');
  Hasher hasher(HashKind::Sha1);
  for (size_t i = 0; i < text.size(); i += 37) {
    hasher.Update(text.data() + i, std::min<size_t>(37, text.size() - i));
  }
  EXPECT_EQ(hasher.Finish(), Digest(HashKind::Sha1, text));
}

TEST(Hash, HashFileReadsAndReportsMissing) {
  const std::string path = testing::TempDir() + "/olib_hash_probe.bin";
  {
    std::ofstream out(path, std::ios::binary);
    out << "abc";
  }
  auto digest = HashFile(path, HashKind::Md5);
  ASSERT_TRUE(digest.ok());
  EXPECT_EQ(digest.value(), "900150983cd24fb0d6963f7d28e17f72");
  std::remove(path.c_str());

  auto missing = HashFile(path, HashKind::Md5);
  ASSERT_FALSE(missing.ok());
  EXPECT_EQ(missing.error().code, ErrorCode::DiskError);
}

TEST(Hash, IsHexDigestChecksLengthAndCharacters) {
  EXPECT_TRUE(IsHexDigest("cbf43926", HashKind::Crc32));
  EXPECT_FALSE(IsHexDigest("cbf4392", HashKind::Crc32));
  EXPECT_FALSE(IsHexDigest(std::string(32, 'g'), HashKind::Md5));
  EXPECT_TRUE(IsHexDigest(std::string(40, 'A'), HashKind::Sha1));
}

}  // namespace
}  // namespace OnlineLibrary
