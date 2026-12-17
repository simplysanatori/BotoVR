// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright 2026 Boto VR contributors

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include "RomM.h"
#include "fake_host.h"

namespace OnlineLibrary {
namespace {

using TestSupport::FakeHost;
using TestSupport::Json;

constexpr const char* kToken = "rmm_TEST_token_0001";
constexpr const char* kSha1 = "daf3880d2a5190735a0b37924dc3d98969008723";
constexpr const char* kMd5 = "a639f24b2f2ecd1457eec6a7af942894";
constexpr const char* kCrc = "b641f5c8";

// The 5000-byte test ROM, the same bytes the Python test server serves.
std::string Payload(size_t size = 5000) {
  std::string out;
  for (size_t i = 0; i < size; ++i) {
    out.push_back(static_cast<char>((i * 7) % 256));
  }
  return out;
}

// Answers with each response in turn, then keeps repeating the last one.
std::function<HttpResponse(const HttpRequest&)> Sequence(std::vector<HttpResponse> responses) {
  auto state = std::make_shared<size_t>(0);
  return [responses, state](const HttpRequest&) {
    const size_t index = std::min(*state, responses.size() - 1);
    ++*state;
    return responses[index];
  };
}

std::string TempDir(const std::string& name) {
  const auto dir = std::filesystem::temp_directory_path() / ("olib_romm_" + name);
  std::filesystem::remove_all(dir);
  std::filesystem::create_directories(dir);
  return dir.string();
}

bool Exists(const std::string& path) {
  return std::filesystem::exists(path);
}

std::string ReadAll(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

Result<RomM::Client> MakeClient(FakeHost& host, bool with_token = true) {
  auto client = RomM::Client::Create("https://romm.example.test", host.Fn());
  if (client.ok() && with_token) {
    EXPECT_TRUE(client.value().SetToken(kToken).ok());
  }
  return client;
}

RomM::Rom SampleRom(bool multi = false) {
  RomM::Rom rom;
  rom.id = 2;
  rom.platform_id = 7;
  rom.fs_name = "Sample Game (USA).bin";
  rom.size_bytes = 5000;
  rom.sha1 = kSha1;
  rom.md5 = kMd5;
  rom.crc32 = kCrc;
  rom.multi_file = multi;
  return rom;
}

// Asserts that no recorded request carries the token anywhere except the Authorization header.
void ExpectTokenOnlyInAuthorization(const FakeHost& host) {
  for (const HttpRequest& request : host.requests()) {
    EXPECT_EQ(request.url.find(kToken), std::string::npos);
    EXPECT_EQ(request.body.find(kToken), std::string::npos);
    EXPECT_EQ(request.output_path.find(kToken), std::string::npos);
  }
}

TEST(RomMHeartbeat, ReadsVersion) {
  FakeHost host;
  host.Add(Method::Get, "/api/heartbeat", Json(200, R"({"SYSTEM":{"VERSION":"5.5.2","SHOW_SETUP_WIZARD":false}})"));
  auto client = MakeClient(host, false);
  ASSERT_TRUE(client.ok());
  auto info = client.value().Heartbeat();
  ASSERT_TRUE(info.ok());
  EXPECT_EQ(info.value().version, "5.5.2");
}

TEST(RomMHeartbeat, WrongTypesAndRootShapeAreBadResponses) {
  FakeHost host;
  host.Add(Method::Get, "/api/heartbeat", Json(200, R"({"SYSTEM":{"VERSION":5}})"));
  auto client = MakeClient(host, false);
  ASSERT_TRUE(client.ok());
  EXPECT_EQ(client.value().Heartbeat().error().code, ErrorCode::BadResponse);

  FakeHost array_host;
  array_host.Add(Method::Get, "/api/heartbeat", Json(200, R"([1,2,3])"));
  auto array_client = MakeClient(array_host, false);
  EXPECT_EQ(array_client.value().Heartbeat().error().code, ErrorCode::BadResponse);

  FakeHost deep_host;
  deep_host.Add(Method::Get, "/api/heartbeat", Json(200, std::string(200, '[') + std::string(200, ']')));
  auto deep_client = MakeClient(deep_host, false);
  EXPECT_EQ(deep_client.value().Heartbeat().error().code, ErrorCode::BadResponse);
}

TEST(RomMHeartbeat, ConnectionFailureIsTyped) {
  FakeHost host;
  host.AddHandler(Method::Get, "/api/heartbeat", [](const HttpRequest&) {
    HttpResponse response;
    response.failure = TransportFailure::NoConnection;
    return response;
  });
  auto client = MakeClient(host, false);
  EXPECT_EQ(client.value().Heartbeat().error().code, ErrorCode::NoConnection);
}

TEST(RomMDeviceAuth, StartAsksOnlyForRequestedScopes) {
  FakeHost host;
  host.Add(Method::Post, "/api/auth/device/init",
           Json(201, R"({"device_code":"dc_test_0123456789","user_code":"ABCD-1234","verification_path":"/pair/device","verification_path_complete":"/pair/device?user_code=ABCD-1234","expires_in":600,"interval":5})"));
  auto client = MakeClient(host, false);
  ASSERT_TRUE(client.ok());
  RomM::DeviceInfo device{"install-7f3a", "Test Frame", "example-client", "steamframe", "0.1.0"};
  auto start = client.value().StartDeviceAuth(device, {"me.read", "roms.read", "platforms.read"});
  ASSERT_TRUE(start.ok());
  EXPECT_EQ(start.value().user_code, "ABCD-1234");
  EXPECT_EQ(start.value().verification_url, "https://romm.example.test/pair/device?user_code=ABCD-1234");
  EXPECT_EQ(start.value().interval, 5u);
  ASSERT_EQ(host.requests().size(), 1u);
  EXPECT_NE(host.requests()[0].body.find(R"("requested_scopes":["me.read","roms.read","platforms.read"])"), std::string::npos);
  EXPECT_EQ(host.requests()[0].body.find("assets"), std::string::npos);
  EXPECT_TRUE(FindHeader(host.requests()[0].headers, "Authorization").empty());
}

TEST(RomMDeviceAuth, AssetScopesOnlyWhenAsked) {
  FakeHost host;
  host.Add(Method::Post, "/api/auth/device/init",
           Json(201, R"({"device_code":"dc_test_0123456789","user_code":"ABCD-1234","verification_path_complete":"/pair/device?user_code=ABCD-1234","expires_in":600,"interval":5})"));
  auto client = MakeClient(host, false);
  RomM::DeviceInfo device{"install-7f3a", "Test Frame", "example-client", "", ""};
  ASSERT_TRUE(client.value().StartDeviceAuth(device, {"me.read", "assets.read", "assets.write"}).ok());
  EXPECT_NE(host.requests()[0].body.find("assets.write"), std::string::npos);
}

TEST(RomMDeviceAuth, RejectsScopesTheClientDoesNotAsk) {
  FakeHost host;
  auto client = MakeClient(host, false);
  RomM::DeviceInfo device{"install-7f3a", "Test Frame", "example-client", "", ""};
  auto refused = client.value().StartDeviceAuth(device, {"me.read", "users.write"});
  ASSERT_FALSE(refused.ok());
  EXPECT_EQ(refused.error().code, ErrorCode::InvalidInput);
  EXPECT_TRUE(host.requests().empty());
}

TEST(RomMDeviceAuth, RejectsAVerificationPathThatLeavesTheServer) {
  FakeHost host;
  host.Add(Method::Post, "/api/auth/device/init",
           Json(201, R"({"device_code":"dc_test_0123456789","user_code":"ABCD-1234","verification_path_complete":"//evil.example/pair","expires_in":600,"interval":5})"));
  auto client = MakeClient(host, false);
  RomM::DeviceInfo device{"install-7f3a", "Test Frame", "example-client", "", ""};
  EXPECT_EQ(client.value().StartDeviceAuth(device, {"me.read"}).error().code, ErrorCode::BadResponse);
}

TEST(RomMDeviceAuth, PollReportsEachState) {
  FakeHost host;
  host.AddHandler(Method::Post, "/api/auth/device/token",
                  Sequence({Json(400, R"({"detail":"authorization_pending"})"),
                            Json(400, R"({"detail":"slow_down"})"),
                            Json(400, R"({"detail":"access_denied"})"),
                            Json(400, R"({"detail":"expired_token"})"),
                            Json(200, R"({"id":42,"access_token":"rmm_TEST_token_0001","device_id":"dev-1","scopes":["me.read","roms.read"],"expires_at":null})")}));
  auto client = MakeClient(host, false);
  auto pending = client.value().PollDeviceAuth("dc_test_0123456789", 5);
  ASSERT_TRUE(pending.ok());
  EXPECT_EQ(pending.value().state, RomM::DevicePollState::Pending);
  EXPECT_EQ(pending.value().interval, 5u);

  auto slow = client.value().PollDeviceAuth("dc_test_0123456789", 5);
  EXPECT_EQ(slow.value().state, RomM::DevicePollState::SlowDown);
  EXPECT_EQ(slow.value().interval, 10u);

  EXPECT_EQ(client.value().PollDeviceAuth("dc_test_0123456789", 5).value().state, RomM::DevicePollState::Denied);
  EXPECT_EQ(client.value().PollDeviceAuth("dc_test_0123456789", 5).value().state, RomM::DevicePollState::Expired);

  auto approved = client.value().PollDeviceAuth("dc_test_0123456789", 5);
  ASSERT_TRUE(approved.ok());
  EXPECT_EQ(approved.value().state, RomM::DevicePollState::Approved);
  EXPECT_EQ(approved.value().token.access_token, kToken);
  EXPECT_EQ(approved.value().token.id, 42);
  EXPECT_EQ(approved.value().token.device_id, "dev-1");
  ASSERT_EQ(approved.value().token.scopes.size(), 2u);
  EXPECT_TRUE(approved.value().token.expires_at.empty());

  // The device code is sent in the body, never in the URL.
  for (const HttpRequest& request : host.requests()) {
    EXPECT_EQ(request.url.find("dc_test"), std::string::npos);
    EXPECT_NE(request.body.find("dc_test_0123456789"), std::string::npos);
  }
}

TEST(RomMDeviceAuth, PollFailuresAreTyped) {
  FakeHost host;
  host.AddHandler(Method::Post, "/api/auth/device/token",
                  Sequence({Json(400, R"({"detail":"something_new"})"), Json(429, "{}"),
                            Json(200, R"({"id":"42","access_token":"rmm_TEST_token_0001","device_id":"d","scopes":[]})")}));
  auto client = MakeClient(host, false);
  EXPECT_EQ(client.value().PollDeviceAuth("dc_test_0123456789", 5).error().code, ErrorCode::BadResponse);
  EXPECT_EQ(client.value().PollDeviceAuth("dc_test_0123456789", 5).error().code, ErrorCode::RateLimited);
  EXPECT_EQ(client.value().PollDeviceAuth("dc_test_0123456789", 5).error().code, ErrorCode::BadResponse);
  EXPECT_EQ(client.value().PollDeviceAuth("", 5).error().code, ErrorCode::InvalidInput);
}

TEST(RomMToken, PastedTokenIsCheckedAndSentOnlyAsBearer) {
  FakeHost host;
  host.Add(Method::Get, "/api/platforms", Json(401, R"({"detail":"Not authenticated"})"));
  auto client = MakeClient(host, false);
  EXPECT_EQ(client.value().SetToken("has space in it").error().code, ErrorCode::InvalidInput);
  EXPECT_EQ(client.value().SetToken("short").error().code, ErrorCode::InvalidInput);
  ASSERT_TRUE(client.value().SetToken(kToken).ok());

  const Status checked = client.value().CheckToken();
  ASSERT_FALSE(checked.ok());
  EXPECT_EQ(checked.error().code, ErrorCode::Unauthorized);
  ASSERT_EQ(host.requests().size(), 1u);
  EXPECT_EQ(FindHeader(host.requests()[0].headers, "Authorization"), std::string("Bearer ") + kToken);
  ExpectTokenOnlyInAuthorization(host);
}

TEST(RomMPlatforms, ListsAndRejectsWrongTypes) {
  FakeHost host;
  host.Add(Method::Get, "/api/platforms",
           Json(200, R"([{"id":7,"slug":"nes","fs_slug":"nes","name":"Nintendo Entertainment System","rom_count":120},{"id":9,"slug":"snes","fs_slug":"snes","name":"Super Nintendo","rom_count":88}])"));
  auto client = MakeClient(host);
  auto platforms = client.value().ListPlatforms();
  ASSERT_TRUE(platforms.ok());
  ASSERT_EQ(platforms.value().size(), 2u);
  EXPECT_EQ(platforms.value()[0].slug, "nes");
  EXPECT_EQ(platforms.value()[1].rom_count, 88);

  FakeHost bad;
  bad.Add(Method::Get, "/api/platforms", Json(200, R"([{"id":"7","slug":"nes"}])"));
  auto bad_client = MakeClient(bad);
  EXPECT_EQ(bad_client.value().ListPlatforms().error().code, ErrorCode::BadResponse);
}

TEST(RomMRoms, PagedListWithSearchAndMultiFile) {
  FakeHost host;
  host.Add(Method::Get, "/api/roms?",
           Json(200, R"({"items":[
             {"id":2,"platform_id":7,"name":"Super Mario Bros.","fs_name":"Super Mario Bros. (USA).nes","fs_size_bytes":40976,
              "md5_hash":"A639F24B2F2ECD1457EEC6A7AF942894","sha1_hash":null,"crc_hash":"b641f5c8",
              "path_cover_large":"/assets/romm/cover.png","url_cover":"https://images.example/cover.jpg","has_multiple_files":false,"files":[]},
             {"id":3,"platform_id":7,"name":"Disc Game","fs_name":"Disc Game.cue","fs_size_bytes":9000,
              "md5_hash":null,"sha1_hash":null,"crc_hash":null,"path_cover_large":null,"url_cover":null,"has_multiple_files":true,
              "files":[{"id":10,"rom_id":3,"file_name":"Disc Game (Track 1).bin","file_size_bytes":8000}]}],
             "total":2,"limit":20,"offset":0}
           )"));
  auto client = MakeClient(host);
  RomM::RomQuery query;
  query.platform_id = 7;
  query.search = "Super Mario";
  query.limit = 20;
  auto page = client.value().ListRoms(query);
  ASSERT_TRUE(page.ok());
  EXPECT_EQ(page.value().total, 2u);
  ASSERT_EQ(page.value().items.size(), 2u);

  const std::string url = host.requests()[0].url;
  EXPECT_NE(url.find("platform_ids=7"), std::string::npos);
  EXPECT_NE(url.find("search_term=Super%20Mario"), std::string::npos);
  EXPECT_NE(url.find("limit=20"), std::string::npos);

  const RomM::Rom& first = page.value().items[0];
  EXPECT_EQ(first.cover_url, "https://romm.example.test/assets/romm/cover.png");
  EXPECT_EQ(first.md5, kMd5);  // lower-cased
  EXPECT_TRUE(first.sha1.empty());
  EXPECT_FALSE(first.multi_file);

  const RomM::Rom& disc = page.value().items[1];
  EXPECT_TRUE(disc.multi_file);
  ASSERT_EQ(disc.files.size(), 1u);
  EXPECT_EQ(disc.files[0].file_name, "Disc Game (Track 1).bin");
  EXPECT_TRUE(disc.cover_url.empty());
}

TEST(RomMRoms, HostileOrWrongRomDataIsBadResponse) {
  const char* const bodies[] = {
      R"({"items":[{"id":2,"platform_id":7,"fs_name":"x.nes","fs_size_bytes":"big"}],"total":1})",
      R"({"items":[{"id":2,"platform_id":7,"fs_name":"x.nes","sha1_hash":"xyz"}],"total":1})",
      R"({"items":[{"id":2,"platform_id":7,"fs_name":"x.nes"}],"total":"1"})",
      R"({"items":[{"id":2,"platform_id":7}],"total":1})",
      R"({"items":{"id":2},"total":1})",
      R"({"items":[{"id":2,"platform_id":7,"fs_name":"x.nes"},{"id":3,"platform_id":7,"fs_name":"y.nes"}],"total":2})",
  };
  for (const char* body : bodies) {
    FakeHost host;
    host.Add(Method::Get, "/api/roms?", Json(200, body));
    auto client = MakeClient(host);
    RomM::RomQuery query;
    query.limit = 1;
    auto page = client.value().ListRoms(query);
    EXPECT_FALSE(page.ok()) << body;
    if (!page.ok()) {
      EXPECT_EQ(page.error().code, ErrorCode::BadResponse) << body;
    }
  }

  FakeHost host;
  auto client = MakeClient(host);
  RomM::RomQuery too_many;
  too_many.limit = 500;
  EXPECT_EQ(client.value().ListRoms(too_many).error().code, ErrorCode::InvalidInput);
  EXPECT_TRUE(host.requests().empty());
}

TEST(RomMDownload, WritesThroughPartAndRenamesWhenWhole) {
  const std::string dir = TempDir("ok");
  const std::string payload = Payload();
  FakeHost host;
  host.AddHandler(Method::Get, "/api/roms/2/content/", [&](const HttpRequest& r) { return FakeHost::ServeFile(r, payload); });
  auto client = MakeClient(host);
  auto result = client.value().DownloadRom(SampleRom(), dir, nullptr);
  ASSERT_TRUE(result.ok());
  EXPECT_FALSE(result.value().already_present);
  EXPECT_EQ(result.value().size_bytes, 5000u);
  EXPECT_EQ(ReadAll(dir + "/Sample Game (USA).bin"), payload);
  EXPECT_FALSE(Exists(dir + "/Sample Game (USA).bin.part"));

  ASSERT_EQ(host.requests().size(), 1u);
  EXPECT_NE(host.requests()[0].url.find("Sample%20Game%20%28USA%29.bin?purpose=download"), std::string::npos);
  EXPECT_EQ(host.requests()[0].resume_from, 0u);
  EXPECT_EQ(host.requests()[0].max_bytes, 5000u);
  ExpectTokenOnlyInAuthorization(host);
}

TEST(RomMDownload, NeverOverwritesAnExistingGame) {
  const std::string dir = TempDir("exists");
  { std::ofstream out(dir + "/Sample Game (USA).bin", std::ios::binary); out << "mine"; }
  FakeHost host;
  auto client = MakeClient(host);
  auto result = client.value().DownloadRom(SampleRom(), dir, nullptr);
  ASSERT_TRUE(result.ok());
  EXPECT_TRUE(result.value().already_present);
  EXPECT_TRUE(host.requests().empty());
  EXPECT_EQ(ReadAll(dir + "/Sample Game (USA).bin"), "mine");
}

TEST(RomMDownload, HashMismatchRemovesThePartFile) {
  const std::string dir = TempDir("hash");
  FakeHost host;
  host.AddHandler(Method::Get, "/api/roms/2/content/", [&](const HttpRequest& r) { return FakeHost::ServeFile(r, Payload()); });
  auto client = MakeClient(host);
  RomM::Rom rom = SampleRom();
  rom.sha1 = "0000000000000000000000000000000000000000";
  auto result = client.value().DownloadRom(rom, dir, nullptr);
  ASSERT_FALSE(result.ok());
  EXPECT_EQ(result.error().code, ErrorCode::BadResponse);
  EXPECT_FALSE(Exists(dir + "/Sample Game (USA).bin"));
  EXPECT_FALSE(Exists(dir + "/Sample Game (USA).bin.part"));
}

TEST(RomMDownload, ResumesAfterADroppedConnection) {
  const std::string dir = TempDir("resume");
  const std::string payload = Payload();
  FakeHost host;
  host.AddHandler(Method::Get, "/api/roms/2/content/", [&](const HttpRequest& r) {
    // The first call drops after 1000 bytes; later calls honour Range.
    const bool first = host.requests().size() == 1;
    return FakeHost::ServeFile(r, payload, first ? 1000 : 0);
  });
  auto client = MakeClient(host);
  auto dropped = client.value().DownloadRom(SampleRom(), dir, nullptr);
  ASSERT_FALSE(dropped.ok());
  EXPECT_EQ(dropped.error().code, ErrorCode::NoConnection);
  EXPECT_EQ(std::filesystem::file_size(dir + "/Sample Game (USA).bin.part"), 1000u);
  EXPECT_FALSE(Exists(dir + "/Sample Game (USA).bin"));

  auto resumed = client.value().DownloadRom(SampleRom(), dir, nullptr);
  ASSERT_TRUE(resumed.ok());
  ASSERT_EQ(host.requests().size(), 2u);
  EXPECT_EQ(host.requests()[1].resume_from, 1000u);
  EXPECT_EQ(host.requests()[1].output_path, dir + "/Sample Game (USA).bin.part");
  EXPECT_EQ(ReadAll(dir + "/Sample Game (USA).bin"), payload);
}

TEST(RomMDownload, CancelKeepsThePartialFile) {
  const std::string dir = TempDir("cancel");
  const std::string payload = Payload();
  FakeHost host;
  host.AddHandler(Method::Get, "/api/roms/2/content/", [&](const HttpRequest& r) {
    HttpResponse response = FakeHost::ServeFile(r, payload, 1000);
    if (r.progress && !r.progress(1000, payload.size())) {
      response.failure = TransportFailure::Cancelled;
    }
    return response;
  });
  auto client = MakeClient(host);
  auto result = client.value().DownloadRom(SampleRom(), dir, [](uint64_t, uint64_t) { return false; });
  ASSERT_FALSE(result.ok());
  EXPECT_EQ(result.error().code, ErrorCode::Cancelled);
  EXPECT_TRUE(Exists(dir + "/Sample Game (USA).bin.part"));
  EXPECT_FALSE(Exists(dir + "/Sample Game (USA).bin"));
}

TEST(RomMDownload, OversizeAndShortFilesAreHandled) {
  const std::string dir = TempDir("sizes");
  FakeHost host;
  host.AddHandler(Method::Get, "/api/roms/2/content/", [&](const HttpRequest& r) { return FakeHost::ServeFile(r, Payload(5000)); });
  auto client = MakeClient(host);

  RomM::Rom too_small = SampleRom();
  too_small.size_bytes = 4000;
  too_small.sha1.clear();
  auto oversize = client.value().DownloadRom(too_small, dir, nullptr);
  EXPECT_EQ(oversize.error().code, ErrorCode::BadResponse);
  EXPECT_FALSE(Exists(dir + "/Sample Game (USA).bin.part"));

  RomM::Rom too_big = SampleRom();
  too_big.size_bytes = 6000;
  too_big.sha1.clear();
  auto shortfall = client.value().DownloadRom(too_big, dir, nullptr);
  EXPECT_EQ(shortfall.error().code, ErrorCode::NoConnection);
  EXPECT_TRUE(Exists(dir + "/Sample Game (USA).bin.part"));
}

TEST(RomMDownload, MultiFileIsServedAsZipWithoutSingleFileChecks) {
  const std::string dir = TempDir("multi");
  FakeHost host;
  host.AddHandler(Method::Get, "/api/roms/2/content/", [&](const HttpRequest& r) { return FakeHost::ServeFile(r, "PK-zip-bytes"); });
  auto client = MakeClient(host);
  RomM::Rom rom = SampleRom(true);
  rom.fs_name = "Sample Game (Disc).cue";
  rom.size_bytes = 1;  // not the zip's size; it must not be enforced
  rom.sha1 = "0000000000000000000000000000000000000000";
  auto result = client.value().DownloadRom(rom, dir, nullptr);
  ASSERT_TRUE(result.ok());
  EXPECT_NE(host.requests()[0].url.find("Sample%20Game%20%28Disc%29.zip"), std::string::npos);
  EXPECT_EQ(ReadAll(dir + "/Sample Game (Disc).zip"), "PK-zip-bytes");
}

TEST(RomMDownload, HostileFileNamesNeverReachTheDisk) {
  const std::string dir = TempDir("hostile");
  const char* const names[] = {"../../etc/passwd", "sub/dir.nes", "CON", "C:boot.ini", "..", "a..b.nes", ""};
  for (const char* name : names) {
    FakeHost host;
    auto client = MakeClient(host);
    RomM::Rom rom = SampleRom();
    rom.fs_name = name;
    auto result = client.value().DownloadRom(rom, dir, nullptr);
    EXPECT_FALSE(result.ok()) << name;
    EXPECT_TRUE(host.requests().empty()) << name;
  }
  FakeHost host;
  auto client = MakeClient(host);
  EXPECT_EQ(client.value().DownloadRom(SampleRom(), "", nullptr).error().code, ErrorCode::InvalidInput);
}

TEST(RomMRedirects, OtherHostsAreRefusedBeforeTheTokenIsSent) {
  FakeHost off_site;
  HttpResponse redirect;
  redirect.status = 302;
  redirect.headers.push_back({"Location", "https://evil.example.net/steal"});
  off_site.Add(Method::Get, "/api/platforms", redirect);
  auto client = MakeClient(off_site);
  auto result = client.value().ListPlatforms();
  ASSERT_FALSE(result.ok());
  EXPECT_EQ(result.error().code, ErrorCode::Redirect);
  ASSERT_EQ(off_site.requests().size(), 1u);  // nothing was sent to evil.example.net
  ExpectTokenOnlyInAuthorization(off_site);
}

TEST(RomMRedirects, SameOriginRedirectIsFollowedWithTheToken) {
  FakeHost host;
  HttpResponse redirect;
  redirect.status = 307;
  redirect.headers.push_back({"Location", "/api/platforms"});
  host.Add(Method::Get, "/api/roms?", redirect);
  host.Add(Method::Get, "/api/platforms", Json(200, "[]"));
  auto client = MakeClient(host);
  RomM::RomQuery query;
  auto page = client.value().ListRoms(query);
  ASSERT_FALSE(page.ok());  // the redirect target is a list of platforms, not a page
  ASSERT_EQ(host.requests().size(), 2u);
  EXPECT_EQ(FindHeader(host.requests()[1].headers, "Authorization"), std::string("Bearer ") + kToken);
}

TEST(RomMSecrets, TokenNeverAppearsInErrorsOrRequestLines) {
  FakeHost host;
  host.Add(Method::Get, "/api/platforms", Json(500, R"({"detail":"boom rmm_TEST_token_0001 here"})"));
  auto client = MakeClient(host);
  auto result = client.value().ListPlatforms();
  ASSERT_FALSE(result.ok());
  EXPECT_EQ(result.error().message.find(kToken), std::string::npos);
  ExpectTokenOnlyInAuthorization(host);
}

TEST(RomMSaves, ListDownloadAndUploadAsNewVersion) {
  const std::string dir = TempDir("saves");
  const std::string payload = Payload();
  FakeHost host;
  host.Add(Method::Get, "/api/saves?rom_id=2",
           Json(200, R"([{"id":77,"rom_id":2,"file_name":"Sample.sav","file_size_bytes":5000,"emulator":"mednafen_psx_hw","slot":null,"updated_at":"2026-12-01T10:00:00Z"}])"));
  host.AddHandler(Method::Get, "/api/saves/77/content", [&](const HttpRequest& r) { return FakeHost::ServeFile(r, payload); });
  HttpResponse created = Json(201, R"({"id":78,"rom_id":2,"file_name":"Sample.sav","file_size_bytes":5000,"emulator":"mednafen_psx_hw","slot":"autosave","updated_at":"2026-12-16T10:00:00Z"})");
  host.Add(Method::Post, "/api/saves?", created);

  auto client = MakeClient(host);
  auto saves = client.value().ListSaves(2);
  ASSERT_TRUE(saves.ok());
  ASSERT_EQ(saves.value().size(), 1u);
  EXPECT_EQ(saves.value()[0].emulator, "mednafen_psx_hw");
  EXPECT_TRUE(saves.value()[0].slot.empty());

  auto downloaded = client.value().DownloadSave(saves.value()[0], dir + "/Sample.sav", nullptr);
  ASSERT_TRUE(downloaded.ok());
  EXPECT_EQ(ReadAll(dir + "/Sample.sav"), payload);

  const std::string local = dir + "/local.sav";
  { std::ofstream out(local, std::ios::binary); out << payload; }
  RomM::SaveUpload upload{"Sample.sav", "mednafen_psx_hw", "autosave", ""};
  auto uploaded = client.value().UploadSave(2, local, upload);
  ASSERT_TRUE(uploaded.ok());
  EXPECT_EQ(uploaded.value().id, 78);
  const HttpRequest& post = host.requests().back();
  EXPECT_NE(post.url.find("rom_id=2"), std::string::npos);
  EXPECT_NE(post.url.find("slot=autosave"), std::string::npos);
  EXPECT_EQ(post.url.find("overwrite"), std::string::npos);
  EXPECT_NE(post.body.find("filename=\"Sample.sav\""), std::string::npos);
  EXPECT_EQ(post.body.rfind("--OnlineLibraryBoundary7d1f", 0), 0u);
  EXPECT_NE(FindHeader(post.headers, "Content-Type").find("multipart/form-data; boundary=OnlineLibraryBoundary7d1f"), std::string::npos);
  ExpectTokenOnlyInAuthorization(host);
}

TEST(RomMSaves, UploadConflictIsReportedNotOverwritten) {
  const std::string dir = TempDir("conflict");
  const std::string local = dir + "/local.sav";
  { std::ofstream out(local, std::ios::binary); out << "save"; }
  FakeHost host;
  host.Add(Method::Post, "/api/saves?", Json(409, R"({"detail":"conflict"})"));
  auto client = MakeClient(host);
  auto result = client.value().UploadSave(2, local, {"Sample.sav", "", "", ""});
  ASSERT_FALSE(result.ok());
  EXPECT_EQ(result.error().code, ErrorCode::Conflict);
  EXPECT_EQ(host.requests().size(), 1u);
  EXPECT_EQ(host.requests()[0].url.find("overwrite=true"), std::string::npos);
}

TEST(RomMSaves, UploadRefusesHostileNamesAndMissingFiles) {
  FakeHost host;
  auto client = MakeClient(host);
  const std::string dir = TempDir("upload_guard");
  const std::string local = dir + "/local.sav";
  { std::ofstream out(local, std::ios::binary); out << "save"; }
  EXPECT_FALSE(client.value().UploadSave(2, local, {"../x.sav", "", "", ""}).ok());
  EXPECT_EQ(client.value().UploadSave(2, dir + "/missing.sav", {"Sample.sav", "", "", ""}).error().code, ErrorCode::DiskError);
  EXPECT_TRUE(host.requests().empty());
}

TEST(RomMCreate, PlainHttpNeedsTheExplicitFlag) {
  FakeHost host;
  auto refused = RomM::Client::Create("http://192.168.1.20:8080", host.Fn());
  ASSERT_FALSE(refused.ok());
  EXPECT_EQ(refused.error().code, ErrorCode::Insecure);
  auto allowed = RomM::Client::Create("http://192.168.1.20:8080", host.Fn(), ClientOptions{true});
  EXPECT_TRUE(allowed.ok());
}

}  // namespace
}  // namespace OnlineLibrary
