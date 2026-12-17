// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright 2026 Boto VR contributors

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "Common.h"
#include "SteamGridDB.h"

namespace OnlineLibrary {
namespace {

ClientOptions Https() { return ClientOptions{}; }
ClientOptions AllowHttp() { return ClientOptions{true}; }

TEST(NormalizeServerUrl, AddsHttpsAndTrimsSlash) {
  auto url = NormalizeServerUrl("  romm.example.net:8080/  ", Https());
  ASSERT_TRUE(url.ok());
  EXPECT_EQ(url.value(), "https://romm.example.net:8080");
}

TEST(NormalizeServerUrl, KeepsPathPrefix) {
  auto url = NormalizeServerUrl("https://Host.Example/romm/", Https());
  ASSERT_TRUE(url.ok());
  EXPECT_EQ(url.value(), "https://host.example/romm");
}

TEST(NormalizeServerUrl, RefusesPlainHttpUnlessAllowed) {
  auto refused = NormalizeServerUrl("http://192.168.1.5:8080", Https());
  ASSERT_FALSE(refused.ok());
  EXPECT_EQ(refused.error().code, ErrorCode::Insecure);

  auto allowed = NormalizeServerUrl("http://192.168.1.5:8080", AllowHttp());
  ASSERT_TRUE(allowed.ok());
  EXPECT_EQ(allowed.value(), "http://192.168.1.5:8080");
}

TEST(NormalizeServerUrl, RefusesCredentialsQueriesAndOtherSchemes) {
  EXPECT_EQ(NormalizeServerUrl("https://user:pw@host", Https()).error().code, ErrorCode::InvalidInput);
  EXPECT_EQ(NormalizeServerUrl("https://host/?token=x", Https()).error().code, ErrorCode::InvalidInput);
  EXPECT_EQ(NormalizeServerUrl("ftp://host", Https()).error().code, ErrorCode::InvalidInput);
  EXPECT_EQ(NormalizeServerUrl("https://host/a/../b", Https()).error().code, ErrorCode::InvalidInput);
  EXPECT_EQ(NormalizeServerUrl("   ", Https()).error().code, ErrorCode::InvalidInput);
  EXPECT_EQ(NormalizeServerUrl("https://ho st", Https()).error().code, ErrorCode::InvalidInput);
}

TEST(CheckFileName, AcceptsOrdinaryNames) {
  EXPECT_TRUE(CheckFileName("Super Mario Bros. 3 (USA).nes").ok());
  EXPECT_TRUE(CheckFileName("Game [!].cue").ok());
}

TEST(CheckFileName, RejectsHostileNames) {
  const std::vector<std::string> hostile = {
      "../evil.nes",       "a/b.nes",        "a\\b.nes",         "..",
      "x..y.nes",          "C:evil.nes",     "stream.nes:ads",   "CON",
      "nul.txt",           "com1.bin",       "LPT9.rom",         "trailing.",
      " leading.nes",      "tail ",          "",                 "with*star.nes",
      "quote\".nes",       "ctrl\x01.nes",   std::string("nul\0x", 5),
      std::string(201, 'a'),
  };
  for (const std::string& name : hostile) {
    auto checked = CheckFileName(name);
    EXPECT_FALSE(checked.ok()) << "accepted: " << name;
  }
  EXPECT_FALSE(CheckFileName(std::string("nul\0x", 5)).ok());
}

TEST(RedactText, RemovesSecretsAndControlCharacters) {
  const std::string secret = "rmm_SECRET_TOKEN_9999";
  const std::string text = RedactText("failed with " + secret + " and\nnewline", {secret});
  EXPECT_EQ(text.find(secret), std::string::npos);
  EXPECT_NE(text.find("[redacted]"), std::string::npos);
  EXPECT_EQ(text.find('\n'), std::string::npos);
}

TEST(RedactText, CapsLength) {
  const std::string text = RedactText(std::string(5000, 'x'), {});
  EXPECT_LE(text.size(), 310u);
}

TEST(UrlOrigin, ComparesSchemeHostAndPort) {
  EXPECT_EQ(UrlOrigin("https://Host.example:8443/a?b"), "https://host.example:8443");
  EXPECT_EQ(UrlOrigin("https://evil.example/a"), "https://evil.example");
  EXPECT_EQ(UrlOrigin("/relative"), "");
  EXPECT_EQ(UrlOrigin("https://"), "");
}

TEST(NormalizeTitle, DropsTagsArticlesAndPunctuation) {
  using SteamGridDB::NormalizeTitle;
  EXPECT_EQ(NormalizeTitle("The Legend of Zelda: Ocarina of Time (USA) [!]"), "legend of zelda ocarina of time");
  EXPECT_EQ(NormalizeTitle("Legend, The"), "legend");
  EXPECT_EQ(NormalizeTitle("Super Mario Bros. 3"), NormalizeTitle("super mario bros 3 (Europe)"));
  EXPECT_EQ(NormalizeTitle("Tom & Jerry"), "tom and jerry");
  EXPECT_EQ(NormalizeTitle("  "), "");
}

TEST(NormalizeTitle, AccentedNamesDoNotMatchPlainOnes) {
  using SteamGridDB::NormalizeTitle;
  EXPECT_NE(NormalizeTitle("Pokémon Red"), NormalizeTitle("Pokemon Red"));
}

TEST(StyleRank, PrefersCleanArtAndRejectsUnknown) {
  using SteamGridDB::StyleRank;
  EXPECT_LT(StyleRank("alternate"), StyleRank("no_logo"));
  EXPECT_LT(StyleRank("no_logo"), StyleRank("blurred"));
  EXPECT_EQ(StyleRank("something_new"), -1);
}

}  // namespace
}  // namespace OnlineLibrary
