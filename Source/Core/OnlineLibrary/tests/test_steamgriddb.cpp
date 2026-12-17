// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright 2026 Boto VR contributors

#include <gtest/gtest.h>

#include <string>

#include "SteamGridDB.h"
#include "fake_host.h"

namespace OnlineLibrary {
namespace {

using TestSupport::FakeHost;
using TestSupport::Json;

constexpr const char* kKey = "sgdb_TEST_key_000000000000";
constexpr const char* kSearchPath = "/api/v2/search/autocomplete/";
constexpr const char* kGridPath = "/api/v2/grids/game/";

Result<SteamGridDB::Client> MakeClient(FakeHost& host) {
  return SteamGridDB::Client::Create(kKey, host.Fn());
}

TEST(SteamGridDBKey, ShapeIsCheckedLocally) {
  FakeHost host;
  EXPECT_EQ(SteamGridDB::Client::Create("short", host.Fn()).error().code, ErrorCode::InvalidInput);
  EXPECT_EQ(SteamGridDB::Client::Create("has space in the key!", host.Fn()).error().code, ErrorCode::InvalidInput);
  EXPECT_TRUE(host.requests().empty());
}

TEST(SteamGridDBKey, CheckKeyUsesBearerAndReportsRejection) {
  FakeHost host;
  host.Add(Method::Get, kSearchPath, Json(200, R"({"success":true,"data":[]})"));
  auto client = MakeClient(host);
  ASSERT_TRUE(client.ok());
  EXPECT_TRUE(client.value().CheckKey().ok());
  EXPECT_EQ(FindHeader(host.requests()[0].headers, "Authorization"), std::string("Bearer ") + kKey);
  EXPECT_EQ(host.requests()[0].url.find(kKey), std::string::npos);

  FakeHost rejecting;
  rejecting.Add(Method::Get, kSearchPath, Json(401, R"({"success":false,"errors":["Invalid API key"]})"));
  auto refused = MakeClient(rejecting);
  const Status status = refused.value().CheckKey();
  ASSERT_FALSE(status.ok());
  EXPECT_EQ(status.error().code, ErrorCode::Unauthorized);
  EXPECT_EQ(status.error().message.find(kKey), std::string::npos);
}

TEST(SteamGridDBSearch, ExactUniqueMatchOnly) {
  FakeHost host;
  host.Add(Method::Get, kSearchPath,
           Json(200, R"({"success":true,"data":[{"id":5001,"name":"The Legend of Zelda: Ocarina of Time","verified":true},{"id":5002,"name":"Ocarina of Time Remake"}]})"));
  auto client = MakeClient(host);
  auto game = client.value().FindGame("Legend of Zelda - Ocarina of Time (USA) [!]");
  ASSERT_TRUE(game.ok());
  ASSERT_TRUE(game.value().has_value());
  EXPECT_EQ(game.value()->id, 5001);
}

TEST(SteamGridDBSearch, NoMatchIsNothingNotAGuess) {
  FakeHost host;
  host.Add(Method::Get, kSearchPath,
           Json(200, R"({"success":true,"data":[{"id":1,"name":"Super Mario Bros. 2"},{"id":2,"name":"Super Mario Bros"}]})"));
  auto client = MakeClient(host);
  auto game = client.value().FindGame("Super Mario Bros. 3");
  ASSERT_TRUE(game.ok());
  EXPECT_FALSE(game.value().has_value());
}

TEST(SteamGridDBSearch, TwoExactMatchesAreAmbiguousAndGiveNothing) {
  FakeHost host;
  host.Add(Method::Get, kSearchPath,
           Json(200, R"({"success":true,"data":[{"id":10,"name":"DOOM"},{"id":11,"name":"Doom"}]})"));
  auto client = MakeClient(host);
  auto game = client.value().FindGame("Doom");
  ASSERT_TRUE(game.ok());
  EXPECT_FALSE(game.value().has_value());
}

TEST(SteamGridDBSearch, EmptyTitleSendsNothing) {
  FakeHost host;
  auto client = MakeClient(host);
  auto game = client.value().FindGame(" (USA) ");
  ASSERT_TRUE(game.ok());
  EXPECT_FALSE(game.value().has_value());
  EXPECT_TRUE(host.requests().empty());
}

TEST(SteamGridDBSearch, WrongTypesAreBadResponses) {
  FakeHost host;
  host.Add(Method::Get, kSearchPath, Json(200, R"({"success":true,"data":[{"id":"5","name":"Doom"}]})"));
  auto client = MakeClient(host);
  EXPECT_EQ(client.value().FindGame("Doom").error().code, ErrorCode::BadResponse);

  FakeHost not_object;
  not_object.Add(Method::Get, kSearchPath, Json(200, R"("oops")"));
  auto client2 = MakeClient(not_object);
  EXPECT_EQ(client2.value().FindGame("Doom").error().code, ErrorCode::BadResponse);
}

constexpr const char* kGrids = R"({"success":true,"data":[
  {"id":1,"url":"https://cdn2.steamgriddb.com/grid/1.png","style":"blurred","width":600,"height":900,"nsfw":false,"humor":false,"mime":"image/png"},
  {"id":2,"url":"https://cdn2.steamgriddb.com/grid/2.png","style":"no_logo","width":600,"height":900,"nsfw":false,"humor":false,"mime":"image/png"},
  {"id":3,"url":"https://cdn2.steamgriddb.com/grid/3.jpg","style":"alternate","width":600,"height":900,"nsfw":false,"humor":false,"mime":"image/jpeg"},
  {"id":4,"url":"https://cdn2.steamgriddb.com/grid/4.png","style":"alternate","width":600,"height":900,"nsfw":true,"humor":false,"mime":"image/png"},
  {"id":5,"url":"https://cdn2.steamgriddb.com/grid/5.png","style":"animated_thing","width":600,"height":900,"nsfw":false,"humor":false,"mime":"image/png"},
  {"id":6,"url":"https://evil.example.net/grid/6.png","style":"alternate","width":600,"height":900,"nsfw":false,"humor":false,"mime":"image/png"},
  {"id":7,"url":"https://cdn2.steamgriddb.com/grid/7.gif","style":"alternate","width":600,"height":900,"nsfw":false,"humor":false,"mime":"image/gif"}
]})";

TEST(SteamGridDBGrids, RequestAsksForStaticNonAdultGrids) {
  FakeHost host;
  host.Add(Method::Get, kGridPath, Json(200, kGrids));
  auto client = MakeClient(host);
  auto grids = client.value().ListGrids(5001);
  ASSERT_TRUE(grids.ok());
  const std::string url = host.requests()[0].url;
  EXPECT_NE(url.find("dimensions=600x900"), std::string::npos);
  EXPECT_NE(url.find("types=static"), std::string::npos);
  EXPECT_NE(url.find("nsfw=false"), std::string::npos);
  EXPECT_NE(url.find("humor=false"), std::string::npos);
  // Adult, off-site and non-image entries are dropped on our side too: ids 4, 6 and 7 go.
  ASSERT_EQ(grids.value().size(), 4u);
}

TEST(SteamGridDBGrids, BestGridPrefersCleanStyleThenServerOrder) {
  FakeHost host;
  host.Add(Method::Get, kGridPath, Json(200, kGrids));
  auto client = MakeClient(host);
  auto best = client.value().BestGrid(5001);
  ASSERT_TRUE(best.ok());
  ASSERT_TRUE(best.value().has_value());
  EXPECT_EQ(best.value()->id, 3);  // "alternate" beats "no_logo" and "blurred"
  EXPECT_EQ(best.value()->mime, "image/jpeg");
}

TEST(SteamGridDBGrids, NothingUsableGivesNothing) {
  FakeHost host;
  host.Add(Method::Get, kGridPath, Json(200, R"({"success":true,"data":[]})"));
  auto client = MakeClient(host);
  auto best = client.value().BestGrid(5001);
  ASSERT_TRUE(best.ok());
  EXPECT_FALSE(best.value().has_value());
}

TEST(SteamGridDBGrids, WrongTypesAreBadResponses) {
  FakeHost host;
  host.Add(Method::Get, kGridPath, Json(200, R"({"success":true,"data":[{"id":1,"url":"https://cdn2.steamgriddb.com/x.png","width":"600","height":900,"nsfw":false,"humor":false,"mime":"image/png"}]})"));
  auto client = MakeClient(host);
  EXPECT_EQ(client.value().ListGrids(5001).error().code, ErrorCode::BadResponse);
  EXPECT_EQ(client.value().ListGrids(0).error().code, ErrorCode::InvalidInput);
}

TEST(SteamGridDBPicture, DownloadsPngOrJpegWithoutTheKey) {
  FakeHost host;
  host.AddHandler(Method::Get, "cdn2.steamgriddb.com", [](const HttpRequest&) {
    HttpResponse response;
    response.status = 200;
    response.body = std::string("\x89PNG\r\n\x1a\n", 8) + "rest-of-image";
    return response;
  });
  auto client = MakeClient(host);
  SteamGridDB::Grid grid;
  grid.id = 2;
  grid.url = "https://cdn2.steamgriddb.com/grid/2.png";
  auto bytes = client.value().DownloadPicture(grid);
  ASSERT_TRUE(bytes.ok());
  EXPECT_EQ(bytes.value().substr(0, 4), std::string("\x89PNG", 4));
  ASSERT_EQ(host.requests().size(), 1u);
  EXPECT_TRUE(FindHeader(host.requests()[0].headers, "Authorization").empty());
  EXPECT_EQ(host.requests()[0].max_bytes, 8ull * 1024 * 1024);
}

TEST(SteamGridDBPicture, RefusesNonImagesOtherHostsAndRedirects) {
  FakeHost host;
  host.AddHandler(Method::Get, "cdn2.steamgriddb.com", [](const HttpRequest&) {
    HttpResponse response;
    response.status = 200;
    response.body = "<html>not a picture</html>";
    return response;
  });
  auto client = MakeClient(host);
  SteamGridDB::Grid grid;
  grid.url = "https://cdn2.steamgriddb.com/grid/2.png";
  EXPECT_EQ(client.value().DownloadPicture(grid).error().code, ErrorCode::BadResponse);

  SteamGridDB::Grid off_site;
  off_site.url = "https://steamgriddb.com.evil.example.net/x.png";
  EXPECT_EQ(client.value().DownloadPicture(off_site).error().code, ErrorCode::BadResponse);
  EXPECT_EQ(host.requests().size(), 1u);  // only the first picture request was sent

  FakeHost redirecting;
  HttpResponse redirect;
  redirect.status = 302;
  redirect.headers.push_back({"Location", "https://evil.example.net/x.png"});
  redirecting.Add(Method::Get, "cdn2.steamgriddb.com", redirect);
  auto client2 = MakeClient(redirecting);
  EXPECT_EQ(client2.value().DownloadPicture(grid).error().code, ErrorCode::Redirect);
}

TEST(SteamGridDBPicture, SizeCapIsEnforcedByTheHost) {
  FakeHost host;
  host.AddHandler(Method::Get, "cdn2.steamgriddb.com", [](const HttpRequest&) {
    HttpResponse response;
    response.failure = TransportFailure::TooLarge;
    return response;
  });
  auto client = MakeClient(host);
  SteamGridDB::Grid grid;
  grid.url = "https://cdn2.steamgriddb.com/grid/2.png";
  EXPECT_EQ(client.value().DownloadPicture(grid, 1024).error().code, ErrorCode::TooLarge);
  EXPECT_EQ(host.requests()[0].max_bytes, 1024u);
}

TEST(SteamGridDBErrors, KeyNeverAppearsInErrorText) {
  FakeHost host;
  host.Add(Method::Get, kGridPath, Json(500, std::string(R"({"errors":["echo )") + kKey + R"("]})"));
  auto client = MakeClient(host);
  auto result = client.value().ListGrids(5001);
  ASSERT_FALSE(result.ok());
  EXPECT_EQ(result.error().message.find(kKey), std::string::npos);
  for (const HttpRequest& request : host.requests()) {
    EXPECT_EQ(request.url.find(kKey), std::string::npos);
  }
}

}  // namespace
}  // namespace OnlineLibrary
