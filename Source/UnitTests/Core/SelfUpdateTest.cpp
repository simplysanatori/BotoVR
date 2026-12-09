// Copyright Azahar for Frame contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <vector>

#include <gtest/gtest.h>

#include "Common/FileUtil.h"
#include "Core/SelfUpdate/Release.h"
#include "Core/SelfUpdate/SelfUpdate.h"
#include "UICommon/UICommon.h"

using namespace SelfUpdate;

namespace
{
int Cmp(std::string_view a, std::string_view b)
{
  const auto x = ParseVersion(a);
  const auto y = ParseVersion(b);
  EXPECT_TRUE(x.has_value()) << a;
  EXPECT_TRUE(y.has_value()) << b;
  if (!x || !y)
    return 0;
  return Compare(*x, *y);
}

constexpr std::string_view RELEASE_JSON = R"({
  "url": "https://api.github.com/repos/simplysanatori/BotoVR/releases/1",
  "tag_name": "v0.1.1",
  "name": "Boto VR 0.1.1",
  "draft": false,
  "prerelease": false,
  "assets": [
    {"name": "botovr-0.1.1-linux-arm64.tar.gz", "size": 251658240,
     "browser_download_url": "https://github.com/simplysanatori/BotoVR/releases/download/v0.1.1/botovr-0.1.1-linux-arm64.tar.gz"},
    {"name": "botovr-0.1.1-quest.apk", "size": 98765432},
    {"name": "botovr-0.1.1-windows-x64.zip", "size": 1234},
    {"name": "botovr-0.1.1-linux-x86_64.AppImage", "size": 4321},
    {"name": "botovr-0.1.1-linux-x86_64.tar.gz"},
    {"name": "SHA256SUMS", "size": 512},
    {"name": "../evil", "size": 1},
    {"name": 5},
    "not an object"
  ]
})";

std::string WithFlags(std::string_view draft, std::string_view prerelease)
{
  std::string json(RELEASE_JSON);
  json.replace(json.find("\"draft\": false"), 14, std::string("\"draft\": ") + std::string(draft));
  json.replace(json.find("\"prerelease\": false"), 19,
               std::string("\"prerelease\": ") + std::string(prerelease));
  return json;
}
}  // namespace

TEST(SelfUpdate, VersionsParse)
{
  for (const char* good : {"0.1.0", "v0.1.0", "1.22.333", "0.2.0-beta.1", "v1.0.0-rc.1",
                           "1.0.0-alpha-1", "1.0.0+build.5", "1.0.0-beta+exp.sha.5114f85"})
  {
    EXPECT_TRUE(ParseVersion(good).has_value()) << good;
  }
  for (const char* bad : {"", "v", "1", "1.0", "1.0.0.0", "01.0.0", "1.00.0", "1.0.0-",
                          "1.0.0-beta..1", "1.0.0-beta.01", "1.0.0+", "V1.0.0", " 1.0.0",
                          "1.0.0 ", "1.0.0-dirty!", "1.2.3-118-g204b92480-dirty?",
                          "1234567890.0.0", "nightly", "1.0.0/../x"})
  {
    EXPECT_FALSE(ParseVersion(bad).has_value()) << bad;
  }
  const auto v = ParseVersion("v0.2.0-beta.1");
  ASSERT_TRUE(v);
  EXPECT_EQ(v->major, 0u);
  EXPECT_EQ(v->minor, 2u);
  EXPECT_EQ(v->patch, 0u);
  EXPECT_EQ(v->pre, (std::vector<std::string>{"beta", "1"}));
}

TEST(SelfUpdate, VersionsCompare)
{
  // semver.org's order, and Boto VR's own.
  const std::vector<std::string_view> order{
      "0.0.9",       "0.1.0-alpha",  "0.1.0-alpha.1", "0.1.0-alpha.beta", "0.1.0-beta",
      "0.1.0-beta.2", "0.1.0-beta.11", "0.1.0-rc.1",   "0.1.0",            "0.1.1-beta.1",
      "0.1.1",       "0.1.10",       "0.2.0",         "1.0.0",            "10.0.0"};
  for (std::size_t i = 0; i < order.size(); ++i)
  {
    for (std::size_t j = 0; j < order.size(); ++j)
    {
      const int expected = i < j ? -1 : i > j ? 1 : 0;
      EXPECT_EQ(Cmp(order[i], order[j]), expected) << order[i] << " vs " << order[j];
    }
  }
  EXPECT_EQ(Cmp("v0.1.0", "0.1.0"), 0);
  EXPECT_EQ(Cmp("0.1.0+a", "0.1.0+b"), 0);
}

TEST(SelfUpdate, IsNewer)
{
  EXPECT_TRUE(IsNewer("0.1.0", "v0.1.1"));
  EXPECT_TRUE(IsNewer("0.1.0", "0.2.0-beta.1"));
  EXPECT_TRUE(IsNewer("0.2.0-beta.1", "v0.2.0"));
  EXPECT_TRUE(IsNewer("0.2.0-beta.1", "v0.2.0-beta.2"));
  EXPECT_FALSE(IsNewer("0.1.0", "v0.1.0"));
  EXPECT_FALSE(IsNewer("0.1.1", "v0.1.0"));
  EXPECT_FALSE(IsNewer("0.2.0", "v0.2.0-rc.1"));
  EXPECT_FALSE(IsNewer("0.1.0", "nightly"));
  EXPECT_FALSE(IsNewer("dev", "v9.9.9"));
  EXPECT_EQ(BareVersion("v0.1.1"), "0.1.1");
  EXPECT_EQ(BareVersion("0.2.0-beta.1"), "0.2.0-beta.1");
  EXPECT_EQ(BareVersion("latest"), "");
}

TEST(SelfUpdate, AssetNames)
{
  EXPECT_EQ(AssetName("v0.1.1", Package::FrameTarball), "botovr-0.1.1-linux-arm64.tar.gz");
  EXPECT_EQ(AssetName("v0.1.1", Package::Apk), "botovr-0.1.1-quest.apk");
  EXPECT_EQ(AssetName("v0.1.1", Package::WindowsZip), "botovr-0.1.1-windows-x64.zip");
  EXPECT_EQ(AssetName("v0.1.1", Package::AppImage), "botovr-0.1.1-linux-x86_64.AppImage");
  EXPECT_EQ(AssetName("v0.1.1", Package::LinuxTarball), "botovr-0.1.1-linux-x86_64.tar.gz");
  EXPECT_EQ(AssetName("0.2.0-beta.1", Package::Apk), "botovr-0.2.0-beta.1-quest.apk");
  EXPECT_EQ(AssetName("v0.1", Package::Apk), "");

  EXPECT_EQ(PackageFor(Platform::Frame, false), Package::FrameTarball);
  EXPECT_EQ(PackageFor(Platform::Quest, false), Package::Apk);
  EXPECT_EQ(PackageFor(Platform::Windows, false), Package::WindowsZip);
  EXPECT_EQ(PackageFor(Platform::LinuxPc, true), Package::AppImage);
  EXPECT_EQ(PackageFor(Platform::LinuxPc, false), Package::LinuxTarball);
  EXPECT_FALSE(PackageFor(Platform::Other, false).has_value());
}

TEST(SelfUpdate, ParsesTheLatestRelease)
{
  const auto release = ParseRelease(RELEASE_JSON);
  ASSERT_TRUE(release);
  EXPECT_EQ(release->tag, "v0.1.1");
  // The odd name and the entries that are not files are left out.
  ASSERT_EQ(release->assets.size(), 6u);
  const auto* frame = release->Find("botovr-0.1.1-linux-arm64.tar.gz");
  ASSERT_NE(frame, nullptr);
  EXPECT_EQ(frame->size, 251658240u);
  const auto* tarball = release->Find("botovr-0.1.1-linux-x86_64.tar.gz");
  ASSERT_NE(tarball, nullptr);
  EXPECT_EQ(tarball->size, 0u);
  EXPECT_EQ(release->Find("../evil"), nullptr);
  EXPECT_NE(release->Find(SUMS_NAME), nullptr);

  // Each platform finds its own file in it.
  for (const auto& [platform, appimage, name] :
       std::vector<std::tuple<Platform, bool, std::string>>{
           {Platform::Frame, false, "botovr-0.1.1-linux-arm64.tar.gz"},
           {Platform::Quest, false, "botovr-0.1.1-quest.apk"},
           {Platform::Windows, false, "botovr-0.1.1-windows-x64.zip"},
           {Platform::LinuxPc, true, "botovr-0.1.1-linux-x86_64.AppImage"},
           {Platform::LinuxPc, false, "botovr-0.1.1-linux-x86_64.tar.gz"}})
  {
    const auto package = PackageFor(platform, appimage);
    ASSERT_TRUE(package);
    EXPECT_EQ(AssetName(release->tag, *package), name);
    EXPECT_NE(release->Find(AssetName(release->tag, *package)), nullptr) << name;
  }
}

TEST(SelfUpdate, RefusesDraftsAndPreReleases)
{
  EXPECT_TRUE(ParseRelease(WithFlags("false", "false")));
  EXPECT_FALSE(ParseRelease(WithFlags("true", "false")));
  EXPECT_FALSE(ParseRelease(WithFlags("false", "true")));
  EXPECT_FALSE(ParseRelease(WithFlags("\"no\"", "false")));
  EXPECT_FALSE(ParseRelease(R"({"tag_name": "v0.1.1", "assets": []})"));
  EXPECT_FALSE(ParseRelease(R"({"tag_name": "nightly", "draft": false, "prerelease": false})"));
  EXPECT_FALSE(ParseRelease(R"({"tag_name": 1, "draft": false, "prerelease": false})"));
  EXPECT_FALSE(ParseRelease(R"(["v0.1.1"])"));
  EXPECT_FALSE(ParseRelease("not json"));
  EXPECT_FALSE(ParseRelease(""));
  const auto no_files =
      ParseRelease(R"({"tag_name": "0.2.0", "draft": false, "prerelease": false})");
  ASSERT_TRUE(no_files);
  EXPECT_TRUE(no_files->assets.empty());
}

TEST(SelfUpdate, Addresses)
{
  EXPECT_EQ(ReleasePageUrl("v0.1.1"), "https://github.com/simplysanatori/BotoVR/releases/tag/v0.1.1");
  EXPECT_EQ(ReleasePageUrl("x y"), "https://github.com/simplysanatori/BotoVR/releases/latest");
  EXPECT_TRUE(IsReleasePageUrl(ReleasePageUrl("v0.1.1")));
  EXPECT_TRUE(IsReleasePageUrl(ReleasePageUrl("bad")));
  EXPECT_FALSE(IsReleasePageUrl("https://github.com/simplysanatori/BotoVR/releases/tag/v0.1.1?x=1"));
  EXPECT_FALSE(IsReleasePageUrl("https://github.com/other/BotoVR/releases/latest"));

  EXPECT_EQ(AssetUrl("v0.1.1", "botovr-0.1.1-quest.apk"),
            "https://github.com/simplysanatori/BotoVR/releases/download/v0.1.1/"
            "botovr-0.1.1-quest.apk");
  EXPECT_EQ(AssetUrl("v0.1.1", "SHA256SUMS", "http://127.0.0.1:8000/x"),
            "http://127.0.0.1:8000/x/v0.1.1/SHA256SUMS");
  EXPECT_EQ(AssetUrl("v0.1.1", "../SHA256SUMS"), "");
  EXPECT_EQ(AssetUrl("v0.1.1", "a/b"), "");
  EXPECT_EQ(AssetUrl("bad tag", "SHA256SUMS"), "");
  EXPECT_FALSE(IsSafeAssetName(".hidden"));
  EXPECT_FALSE(IsSafeAssetName("-rf"));
  EXPECT_TRUE(IsSafeAssetName("botovr-0.1.1-linux-x86_64.AppImage"));

  for (const char* good :
       {"https://github.com/simplysanatori/BotoVR/releases/download/v0.1.1/SHA256SUMS",
        "https://api.github.com/repos/simplysanatori/BotoVR/releases/latest",
        "https://objects.githubusercontent.com/github-production-release-asset/1?sig=a%2Bb&x=y",
        "https://release-assets.githubusercontent.com/github-production-release-asset/2",
        "https://GitHub.com/x"})
  {
    EXPECT_TRUE(IsGitHubUrl(good)) << good;
  }
  for (const char* bad :
       {"http://github.com/x", "https://github.com.evil.example/x", "https://evilgithub.com/x",
        "https://githubusercontent.com/x", "https://user@github.com/x",
        "https://github.com:8443/x", "https://evil.example/github.com/x",
        "https://evil.example?github.com", "https://github.com/a b", "ftp://github.com/x",
        "https://.githubusercontent.com/x", ""})
  {
    EXPECT_FALSE(IsGitHubUrl(bad)) << bad;
  }
}

TEST(SelfUpdate, Sha256Sums)
{
  const std::string a(64, 'a');
  const std::string b = "0123456789ABCDEF0123456789abcdef0123456789abcdef0123456789abcdef";
  const std::string sums = a + "  botovr-0.1.1-linux-arm64.tar.gz\n" + b +
                           " *botovr-0.1.1-quest.apk\r\n" + a.substr(0, 63) +
                           "  short.zip\n" + "zz" + a.substr(2) + "  bad.zip\n" + a +
                           "  ./botovr.framedrop.json\n" + a + "botovr-nospace.zip\n";
  EXPECT_EQ(ParseSha256Sums(sums, "botovr-0.1.1-linux-arm64.tar.gz"), a);
  EXPECT_EQ(ParseSha256Sums(sums, "botovr-0.1.1-quest.apk"),
            "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");
  EXPECT_EQ(ParseSha256Sums(sums, "botovr.framedrop.json"), a);
  EXPECT_FALSE(ParseSha256Sums(sums, "short.zip"));
  EXPECT_FALSE(ParseSha256Sums(sums, "bad.zip"));
  EXPECT_FALSE(ParseSha256Sums(sums, "botovr-nospace.zip"));
  EXPECT_FALSE(ParseSha256Sums(sums, "botovr-0.1.1-windows-x64.zip"));
  EXPECT_FALSE(ParseSha256Sums(sums, ""));
  EXPECT_FALSE(ParseSha256Sums("", "botovr-0.1.1-quest.apk"));
}

TEST(SelfUpdate, Sha256OfDataAndFiles)
{
  EXPECT_EQ(Sha256Hex({}), "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
  const std::string abc = "abc";
  EXPECT_EQ(Sha256Hex({reinterpret_cast<const u8*>(abc.data()), abc.size()}),
            "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");

  const std::string dir = File::CreateTempDir();
  ASSERT_FALSE(dir.empty());
  const std::string path = dir + "/file";
  // Larger than one piece of the reader.
  std::string big(3 * (1 << 20) + 17, '\0');
  for (std::size_t i = 0; i < big.size(); ++i)
    big[i] = static_cast<char>(i * 31 + 7);
  ASSERT_TRUE(File::WriteStringToFile(path, big));
  EXPECT_EQ(FileSha256Hex(path), Sha256Hex({reinterpret_cast<const u8*>(big.data()), big.size()}));
  ASSERT_TRUE(File::WriteStringToFile(path, abc));
  EXPECT_EQ(FileSha256Hex(path),
            "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  EXPECT_FALSE(FileSha256Hex(dir + "/none"));
  File::DeleteDirRecursively(dir);
}

TEST(SelfUpdate, OnceADay)
{
  const CheckRecord record{1'765'000'000, "v0.1.1"};
  EXPECT_EQ(ParseCheckRecord(WriteCheckRecord(record)), record);
  EXPECT_EQ(ParseCheckRecord(WriteCheckRecord({5, ""})), (CheckRecord{5, ""}));
  EXPECT_FALSE(ParseCheckRecord(""));
  EXPECT_FALSE(ParseCheckRecord("checked soon\n"));
  // A tag that does not parse is no update.
  EXPECT_EQ(ParseCheckRecord("checked 7\nnewer nightly\n"), (CheckRecord{7, ""}));

  EXPECT_TRUE(IsCheckDue(std::nullopt, 100));
  EXPECT_FALSE(IsCheckDue(record, record.time));
  EXPECT_FALSE(IsCheckDue(record, record.time + CHECK_EVERY_S - 1));
  EXPECT_TRUE(IsCheckDue(record, record.time + CHECK_EVERY_S));
  // The clock went back.
  EXPECT_TRUE(IsCheckDue(record, record.time - 1));
}

TEST(SelfUpdate, StepsOfAFrameUpdate)
{
  Machine m;
  EXPECT_EQ(m.Get().phase, Phase::Idle);
  EXPECT_FALSE(m.Start());
  ASSERT_TRUE(m.BeginCheck());
  EXPECT_FALSE(m.BeginCheck());
  ASSERT_TRUE(m.EndCheck("v0.1.1"));
  EXPECT_EQ(m.Get().phase, Phase::Available);
  EXPECT_EQ(m.Get().tag, "v0.1.1");
  ASSERT_TRUE(m.Start());
  EXPECT_EQ(m.Get().phase, Phase::Downloading);
  EXPECT_EQ(m.Get().percent, 0);
  EXPECT_TRUE(m.Progress(0, 0));
  EXPECT_EQ(m.Get().percent, 0);
  EXPECT_TRUE(m.Progress(50, 100));
  EXPECT_EQ(m.Get().percent, 47);
  // Never back (a redirect's own small reply), never past 95%.
  EXPECT_TRUE(m.Progress(1, 100));
  EXPECT_EQ(m.Get().percent, 47);
  EXPECT_TRUE(m.Progress(200, 100));
  EXPECT_EQ(m.Get().percent, 95);
  EXPECT_FALSE(m.Extracted());
  ASSERT_TRUE(m.Downloaded());
  EXPECT_EQ(m.Get().phase, Phase::Verifying);
  EXPECT_EQ(m.Get().percent, 97);
  EXPECT_FALSE(m.Progress(1, 2));
  ASSERT_TRUE(m.Verified(true));
  EXPECT_EQ(m.Get().phase, Phase::Extracting);
  EXPECT_EQ(m.Get().percent, 99);
  ASSERT_TRUE(m.Extracted());
  EXPECT_EQ(m.Get().phase, Phase::Ready);
  EXPECT_EQ(m.Get().percent, 100);
  EXPECT_FALSE(m.Cancel());
  EXPECT_FALSE(m.Start());
  EXPECT_EQ(m.Get().failures, 0u);
}

TEST(SelfUpdate, StepsOfAnApk)
{
  Machine m;
  m.BeginCheck();
  m.EndCheck("v0.1.1");
  m.Start();
  m.Downloaded();
  ASSERT_TRUE(m.Verified(false));
  EXPECT_EQ(m.Get().phase, Phase::Ready);
  ASSERT_TRUE(m.HandOver());
  EXPECT_EQ(m.Get().phase, Phase::Installing);
  EXPECT_FALSE(m.HandOver());
  ASSERT_TRUE(m.Fail(Failure::NotInstalled));
  EXPECT_EQ(m.Get().phase, Phase::Available);
  EXPECT_EQ(m.Get().failure, Failure::NotInstalled);
  EXPECT_EQ(m.Get().failures, 1u);
  EXPECT_EQ(m.Get().tag, "v0.1.1");
  // And again.
  ASSERT_TRUE(m.Start());
  ASSERT_TRUE(m.Fail(Failure::NotDownloaded));
  EXPECT_EQ(m.Get().failure, Failure::NotDownloaded);
  EXPECT_EQ(m.Get().failures, 2u);
}

TEST(SelfUpdate, CancelAndNothingNew)
{
  Machine m;
  m.BeginCheck();
  m.EndCheck(std::nullopt);
  EXPECT_EQ(m.Get().phase, Phase::Current);
  EXPECT_FALSE(m.Start());
  EXPECT_FALSE(m.Fail(Failure::NotDownloaded));

  Machine bad;
  bad.BeginCheck();
  bad.EndCheck("nightly");
  EXPECT_EQ(bad.Get().phase, Phase::Current);

  Machine c;
  c.BeginCheck();
  c.EndCheck("0.2.0-beta.1");
  c.Start();
  c.Progress(10, 20);
  ASSERT_TRUE(c.Cancel());
  EXPECT_EQ(c.Get().phase, Phase::Available);
  EXPECT_EQ(c.Get().percent, 0);
  EXPECT_EQ(c.Get().failures, 0u);
  EXPECT_FALSE(c.Cancel());
  ASSERT_TRUE(c.Start());
  c.Downloaded();
  ASSERT_TRUE(c.Cancel());

  Machine r;
  ASSERT_TRUE(r.Restore("v0.1.1"));
  EXPECT_EQ(r.Get().phase, Phase::Ready);
  EXPECT_FALSE(r.Restore("v0.1.2"));
  Machine r2;
  EXPECT_FALSE(r2.Restore("latest"));
  EXPECT_EQ(r2.Get().phase, Phase::Idle);
}

// By hand, against a release server (BOTOVR_UPDATE_TEST_URL, a test build's): one platform a
// process (BOTOVR_UPDATE_TEST_PLATFORM), since the update's state is the process's.
// BOTOVR_UPDATE_E2E names the outcome: "ready" (downloaded, checked, and put in place as the
// process ends), "bad" (a file that is not the one in SHA256SUMS) or "page" (the release page).
TEST(SelfUpdate, EndToEnd)
{
  const char* const want = std::getenv("BOTOVR_UPDATE_E2E");
  if (!want)
    GTEST_SKIP() << "BOTOVR_UPDATE_E2E is not set";
  const std::string outcome = want;
  UICommon::SetUserDirectory({});
  UICommon::CreateDirectories();
  ASSERT_TRUE(IsAvailable());

  const auto wait = [](auto&& done, int seconds) {
    for (int i = 0; i < seconds * 20 && !done(); ++i)
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
    return done();
  };
  std::atomic<bool> checked{false};
  Check([&checked] { checked = true; });
  ASSERT_TRUE(wait([&] { return checked.load(); }, 30));
  View view = GetView();
  ASSERT_EQ(view.phase, Phase::Available);
  EXPECT_FALSE(view.version.empty());
  EXPECT_TRUE(view.Shown());

  if (outcome == "page")
  {
    EXPECT_EQ(view.method, Method::OpenPage);
    EXPECT_EQ(Press(), Pressed::OpenPage);
    EXPECT_TRUE(IsReleasePageUrl(GetReleasePage()));
    EXPECT_EQ(GetView().phase, Phase::Available);
    Shutdown();
    return;
  }

  ASSERT_EQ(view.method, Method::Install);
  ASSERT_EQ(Press(), Pressed::Started);
  int last = 0;
  bool back = false;
  const auto settled = [&] {
    const View now = GetView();
    back = back || now.percent < last;
    last = now.percent;
    return now.phase == Phase::Ready || now.phase == Phase::Available;
  };
  ASSERT_TRUE(wait(settled, 120));
  view = GetView();
  if (outcome == "bad")
  {
    EXPECT_EQ(view.phase, Phase::Available);
    EXPECT_EQ(view.failure, Failure::NotDownloaded);
    EXPECT_EQ(view.failures, 1u);
  }
  else
  {
    EXPECT_EQ(view.phase, Phase::Ready);
    EXPECT_EQ(view.percent, 100);
    EXPECT_EQ(view.failures, 0u);
    EXPECT_FALSE(back) << "the percentage went back";
  }
  Shutdown();
}
