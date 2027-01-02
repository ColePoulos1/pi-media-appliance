/*
 *  Copyright (C) 2026 Team Kodi
 *  This file is part of Kodi - https://kodi.tv
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSES/README.md for more information.
 */

#include "FileItem.h"
#include "cores/VideoPlayer/Interface/StreamInfo.h"
#include "filesystem/DirectoryCache.h"
#include "filesystem/SpecialProtocol.h"
#include "guilib/GUIControlGroup.h"
#include "guilib/GUIScrollHeader.h"
#include "utils/JSONVariantParser.h"
#include "video/ApplianceBackup.h"
#include "video/AppliancePlayback.h"
#include "video/ApplianceState.h"
#include "video/ApplianceTorrent.h"
#include "video/ApplianceWatch.h"
#include "video/VideoInfoTag.h"
#include "windows/AppliancePosterLayout.h"
#include "windows/ApplianceSlideshow.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <set>

#include <gtest/gtest.h>

using namespace KODI::APPLIANCE;
using namespace std::chrono_literals;

namespace
{
FileCandidate Remote(const TitleContext& title, char hashDigit, FileSize size)
{
  FileEvidence report;
  report.titleKey = title.key;
  report.size = size;
  report.resolution = 1080;
  report.codec = "h264";
  report.source = Source::WebDl;
  return {{Tier::Remote, std::string(40, hashDigit), "video.mkv"}, {}, {report}};
}
} // namespace

TEST(TestAppliancePlayback, ResponsivePosterRows)
{
  const auto home = PosterLayout::Calculate(1658, 942, true);
  const auto grid = PosterLayout::Calculate(1686, 916, false);
  EXPECT_EQ(7, home.columns);
  EXPECT_EQ(2, 942 / home.pitchY);
  EXPECT_EQ(7, grid.columns);
  // Collections, search results and inset shelves share one column pitch.
  for (int viewport : {916, 886, 878})
  {
    EXPECT_EQ(2, viewport / grid.pitchY);
    EXPECT_GE(5 * (viewport % grid.pitchY), grid.posterHeight);
    EXPECT_LT(5 * (viewport % grid.pitchY), 4 * grid.posterHeight);
  }

  for (const bool shelf : {false, true})
  {
    for (const int width : {1200, 1552, 1694, 1780, 2300})
    {
      for (int height = 600; height <= 1440; ++height)
      {
        const auto layout = PosterLayout::Calculate(width, height, shelf);
        const int visible = height % layout.pitchY - layout.headerHeight;
        EXPECT_GE(5 * visible, layout.posterHeight);
        EXPECT_LT(5 * visible, 4 * layout.posterHeight);
        EXPECT_GE(layout.posterWidth, 200);
        EXPECT_EQ(3 * layout.posterWidth, 2 * layout.posterHeight);
        EXPECT_GE(layout.pitchX - layout.posterWidth, 10);
        EXPECT_LT(layout.pitchX - layout.posterWidth, 34);
        EXPECT_LE(layout.left + (layout.columns - 1) * layout.pitchX + layout.posterWidth, width);
        if (shelf)
        {
          // The next poster extends into Home's right margin and leaves room for the grid.
          const int visibleWidth = width + 98 - (layout.left + layout.columns * layout.pitchX);
          EXPECT_GE(visibleWidth, 64);
          EXPECT_LT(visibleWidth, layout.posterWidth);
        }
      }
    }
  }
}

TEST(TestAppliancePlayback, HeaderFollowsRowsThroughScrollReversal)
{
  CGUIControlGroup page;
  auto* rows = new CGUIControlGroup(0, 20, 8, 146, 1600, 916);
  auto* header = new CGUIControlGroup(0, 62, 4, 0, 1600, 194);
  page.AddControl(rows);
  page.AddControl(header);

  for (float offset : {0.f, 32.5f, 74.f, 45.f, 194.f, 370.f, 90.5f, 0.f})
  {
    UpdateScrollHeader(*rows, header->GetID(), offset);
    EXPECT_EQ(offset < 194.f, header->IsVisible());
    if (header->IsVisible())
    {
      EXPECT_FLOAT_EQ(4.f, header->GetXPosition());
      EXPECT_FLOAT_EQ(-offset, header->GetYPosition());
    }
  }
}

TEST(TestAppliancePlayback, SourceDetails)
{
  EXPECT_EQ(" (4.25 GB) (1st Pick)", SourceDetails(4'250'000'000, 1));
  EXPECT_EQ(" (<0.01 GB) (2nd Pick)", SourceDetails(1024, 2));
  EXPECT_EQ(" (3rd Pick)", SourceDetails(-1, 3));
  EXPECT_EQ(" (11th Pick)", SourceDetails(0, 11));
  EXPECT_EQ(" (12th Pick)", SourceDetails(0, 12));
  EXPECT_EQ(" (13th Pick)", SourceDetails(0, 13));
  EXPECT_EQ(" (21st Pick)", SourceDetails(0, 21));
  EXPECT_EQ(" (0.50 GB)", SourceDetails(500'000'000, 0));
}

TEST(TestAppliancePlayback, TrailersPreferOfficialEnglishAndKeepOriginalLanguageFallback)
{
  CVariant videos;
  ASSERT_TRUE(CJSONVariantParser::Parse(R"([
    {"key":"hhhhhhhhhhh","name":"Official Trailer","type":"Trailer","site":"YouTube","iso_639_1":"en","official":true},
    {"key":"aaaaaaaaaaa","name":"Trailer","type":"Trailer","site":"YouTube","iso_639_1":"en"},
    {"key":"bbbbbbbbbbb","name":"Teaser","type":"Teaser","site":"YouTube","iso_639_1":"en","official":true},
    {"key":"ccccccccccc","name":"Trailer","type":"Trailer","site":"YouTube","iso_639_1":"en","official":true},
    {"key":"ddddddddddd","name":"Main Trailer","type":"Trailer","site":"YouTube","iso_639_1":"en","official":true},
    {"key":"ee_ee-eeeee","name":"Theatrical Trailer","type":"Trailer","site":"YouTube","iso_639_1":"en","official":true},
    {"key":"aaaaaaaaaaa","name":"Trailer","type":"Trailer","site":"YouTube","iso_639_1":"en"},
    {"key":"fffffffffff","name":"Trailer","type":"Trailer","site":"YouTube","iso_639_1":"ja","official":true},
    {"key":"ggggggggggg","name":"Trailer","type":"Trailer","site":"YouTube","iso_639_1":"fr","official":true}
  ])", videos));
  const std::vector<std::string> expected{"hhhhhhhhhhh", "ee_ee-eeeee", "ddddddddddd",
                                           "ccccccccccc", "bbbbbbbbbbb", "fffffffffff",
                                           "aaaaaaaaaaa"};
  EXPECT_EQ(RankTrailerVideos(videos, "ja", true, -1), expected);
}

TEST(TestAppliancePlayback, TrailersRejectNonTrailersAndUntrustedIds)
{
  CVariant videos;
  ASSERT_TRUE(CJSONVariantParser::Parse(R"([
    {"key":"aaaaaaaaaaa","name":"Teaser","type":"Teaser","site":"YouTube","iso_639_1":"en"},
    {"key":"bbbbbbbbbbb","name":"Trailer","type":"Trailer","site":"Vimeo","iso_639_1":"en"},
    {"key":"ccccccccccc","name":"Trailer Recap","type":"Trailer","site":"YouTube","iso_639_1":"en"},
    {"key":"ddddddddddd","name":"Clip","type":"Clip","site":"YouTube","iso_639_1":"en","official":true},
    {"key":"eeeeeeee&=x","name":"Trailer","type":"Trailer","site":"YouTube","iso_639_1":"en"},
    {"key":"short","name":"Trailer","type":"Trailer","site":"YouTube","iso_639_1":"en"}
  ])", videos));
  EXPECT_TRUE(RankTrailerVideos(videos, "en", true, -1).empty());
  const std::atomic_bool cancelled{true};
  EXPECT_FALSE(QueryTrailers(123, true, -1, cancelled));
}

TEST(TestAppliancePlayback, SeriesTrailersAvoidLaterSeasons)
{
  CVariant videos;
  ASSERT_TRUE(CJSONVariantParser::Parse(R"([
    {"key":"aaaaaaaaaaa","name":"Season 1 Trailer","type":"Trailer","site":"YouTube","iso_639_1":"en"},
    {"key":"bbbbbbbbbbb","name":"S02 Trailer","type":"Trailer","site":"YouTube","iso_639_1":"en"},
    {"key":"ccccccccccc","name":"Season 10 Trailer","type":"Trailer","site":"YouTube","iso_639_1":"en"},
    {"key":"ddddddddddd","name":"Trailer","type":"Trailer","site":"YouTube","iso_639_1":"en","published_at":"2022-03-04T12:00:00Z"},
    {"key":"eeeeeeeeeee","name":"Trailer","type":"Trailer","site":"YouTube","iso_639_1":"en","published_at":"2025-04-05T12:00:00Z"}
  ])", videos));
  EXPECT_EQ(RankTrailerVideos(videos, "en", false, -1, "2022-04-01"),
            (std::vector<std::string>{"aaaaaaaaaaa", "ddddddddddd"}));
  EXPECT_EQ(RankTrailerVideos(videos, "en", false, -1),
            (std::vector<std::string>{"aaaaaaaaaaa"}));
  EXPECT_EQ(RankTrailerVideos(videos, "en", false, 2, {}, true),
            (std::vector<std::string>{"bbbbbbbbbbb"}));
  // Unnumbered videos returned by the season-specific endpoint are already scoped.
  EXPECT_EQ(RankTrailerVideos(videos, "en", false, 2),
            (std::vector<std::string>{"bbbbbbbbbbb", "ddddddddddd", "eeeeeeeeeee"}));
}

TEST(TestAppliancePlayback, HomeMoviesRequireKnownReleaseOnOrBeforeCutoff)
{
  EXPECT_TRUE(ReleasedBy("2024-02-29", "2024-02-29"));
  EXPECT_TRUE(ReleasedBy("2023-12-31", "2024-02-29"));
  EXPECT_FALSE(ReleasedBy("2024-03-01", "2024-02-29"));
  EXPECT_FALSE(ReleasedBy("2023-02-29", "2024-02-29"));
  EXPECT_FALSE(ReleasedBy("", "2024-02-29"));
}

TEST(TestAppliancePlayback, SlideshowRepeatsOneShufflePerSession)
{
  namespace fs = std::filesystem;
  const fs::path root = CSpecialProtocol::TranslatePath("special://temp/slideshow-test/");
  fs::remove_all(root);
  Slideshow slides;
  const Slideshow::Clock::time_point start{};
  slides.Start(root, start);
  EXPECT_TRUE(slides.Current().empty());
  fs::create_directories(root / "folder.jpg");
  fs::create_directories(root / "holiday");
  std::ofstream(root / "holiday" / "photo.JPG") << "fixture";
  slides.Start(root, start);
  EXPECT_TRUE(slides.Current().empty());
  fs::rename(root / "holiday" / "photo.JPG", root / "photo.JPG");
  for (const char* name : {"notes.txt", "._photo.jpg"})
    std::ofstream(root / name) << "fixture";
  slides.Start(root, start);
  EXPECT_EQ(slides.Current(), (root / "photo.JPG").string());
  EXPECT_FALSE(slides.Advance(start + 1h, false));

  std::ofstream(root / "second.png") << "fixture";
  std::ofstream(root / "third.webp") << "fixture";
  slides.Start(root, start);
  EXPECT_FALSE(slides.Advance(start + 5min - 1ms, false));
  EXPECT_TRUE(slides.Advance(start + 5min, false));
  slides.Start(root, start, 12h);
  EXPECT_FALSE(slides.Advance(start + 12h - 1ms, false));
  EXPECT_TRUE(slides.Advance(start + 12h, false));
  EXPECT_TRUE(slides.Advance(start + 12h, true));
  EXPECT_FALSE(slides.Advance(start + 24h - 1ms, false));
  EXPECT_TRUE(slides.Advance(start + 24h, false));

  slides.Start(root, start, 1min);
  EXPECT_FALSE(slides.Advance(start + 59999ms, false));
  std::vector<std::string> order;
  for (int minute = 0; minute < 6; ++minute)
  {
    order.push_back(slides.Current());
    EXPECT_TRUE(slides.Advance(start + (minute + 1) * 1min, false));
  }
  EXPECT_EQ(std::set<std::string>(order.begin(), order.begin() + 3).size(), 3u);
  EXPECT_TRUE(std::equal(order.begin(), order.begin() + 3, order.begin() + 3));
  for (int i = 0; i < 3; ++i)
    EXPECT_TRUE(slides.Advance(start + 6min, true));
  EXPECT_TRUE(slides.Current().empty());
  fs::remove_all(root);
}

TEST(TestAppliancePlayback, ScreensaverLogoFadesBetweenBottomCorners)
{
  const ScreensaverLogo::Clock::time_point start{};
  ScreensaverLogo logo(start);
  EXPECT_EQ(logo.Left(238), 98);
  EXPECT_EQ(logo.Top(), 946);
  EXPECT_EQ(logo.Opacity(start + 1s), 1);
  EXPECT_EQ(logo.Opacity(start + 10min - 500ms), 0.5f);
  EXPECT_EQ(logo.Left(238), 98);
  EXPECT_EQ(logo.Opacity(start + 10min), 0);
  const float right = logo.Left(238);
  const float top = logo.Top();
  EXPECT_GT(right, 1400);
  EXPECT_LE(right + 238, 1840);
  EXPECT_GE(top, 874);
  EXPECT_LE(top + 70, 1020);
  EXPECT_EQ(logo.Opacity(start + 10min + 500ms), 0.5f);
  EXPECT_EQ(logo.Opacity(start + 19min), 1);
  EXPECT_EQ(logo.Left(238), right);
  EXPECT_EQ(logo.Top(), top);
  EXPECT_EQ(logo.Opacity(start + 20min), 0);
  EXPECT_GE(logo.Left(238), 80);
  EXPECT_LE(logo.Left(238), 212);
}

TEST(TestAppliancePlayback, WatchProgressUsesPlayCountAndResume)
{
  CVideoInfoTag title;
  title.m_lastPlayed.SetFromDBDateTime("2000-01-01 10:00:00");
  title.SetResumePoint(15, 60, "");
  EXPECT_DOUBLE_EQ(GetWatchProgress(title).fraction, 0.25);
  EXPECT_FALSE(GetWatchProgress(title).watched);
  EXPECT_EQ(GetWatchProgress(title).activity, title.m_lastPlayed);

  title.SetResumePoint({});
  title.SetPlayCount(1);
  EXPECT_DOUBLE_EQ(GetWatchProgress(title).fraction, 1.0);
  EXPECT_TRUE(GetWatchProgress(title).watched);

  title.SetPlayCount(0);
  EXPECT_DOUBLE_EQ(GetWatchProgress(title).fraction, 0.0);
  EXPECT_FALSE(GetWatchProgress(title).watched);
  EXPECT_FALSE(GetWatchProgress(title).activity.IsValid());
}

TEST(TestAppliancePlayback, SeriesProgressAndContinueWatching)
{
  CVariant catalog;
  ASSERT_TRUE(CJSONVariantParser::Parse(R"({
    "number_of_seasons": 2, "number_of_episodes": 4,
    "seasons": [{"season_number": 1, "episode_count": 2},
                {"season_number": 2, "episode_count": 2}]
  })", catalog));
  CDateTime older, newer;
  older.SetFromDBDateTime("2000-01-01 10:00:00");
  newer.SetFromDBDateTime("2000-01-01 11:00:00");
  const WatchProgress finished{true, 1.0, older};
  EpisodeProgress episodes{{1, {{1, finished}, {2, {false, 0.5, newer}}}},
                           {2, {{1, {false, 0.75, older}}, {2, {}}}}};

  auto result = SummarizeWatchProgress(episodes, catalog);
  EXPECT_DOUBLE_EQ(result.seasons.at(1).fraction, 0.75);
  EXPECT_DOUBLE_EQ(result.seasons.at(2).fraction, 0.375);
  EXPECT_DOUBLE_EQ(result.show.fraction, 0.5625);
  EXPECT_EQ(result.card, SeriesProgress::Card::Episode);
  EXPECT_EQ(std::make_pair(result.season, result.episode), std::make_pair(1, 2));

  episodes.at(1).at(2) = {};
  episodes.erase(2); // The second season is entirely unindexed.
  result = SummarizeWatchProgress(episodes, catalog);
  EXPECT_DOUBLE_EQ(result.show.fraction, 0.25);
  EXPECT_EQ(result.card, SeriesProgress::Card::Season);
  EXPECT_EQ(result.season, 1);

  episodes.at(1).at(2) = finished;
  result = SummarizeWatchProgress(episodes, catalog);
  EXPECT_TRUE(result.seasons.at(1).watched);
  EXPECT_FALSE(result.show.watched);
  EXPECT_EQ(result.card, SeriesProgress::Card::Show);

  episodes[2] = {{1, finished}, {2, finished}};
  result = SummarizeWatchProgress(episodes, catalog);
  EXPECT_TRUE(result.show.watched);
  EXPECT_EQ(result.card, SeriesProgress::Card::None);
}

TEST(TestAppliancePlayback, FirstEpisodeProgressAfterCatalogScan)
{
  namespace fs = std::filesystem;
  const auto root = CSpecialProtocol::TranslatePath("special://temp/watch-catalog-test/");
  fs::remove_all(root);
  fs::create_directories(root);
  // An idle cleanup listed the directory before the viewer opened this show.
  g_directoryCache.SetDirectory(root, CFileItemList{}, XFILE::DIR_CACHE_ONCE);
  const auto path = root + "tv-123.json";
  ASSERT_TRUE(WriteState(path, R"({
    "number_of_seasons": 2, "number_of_episodes": 5,
    "seasons": [{"season_number": 1, "episode_count": 3},
                {"season_number": 2, "episode_count": 2}]
  })"));
  EpisodeProgress episodes{{1, {{1, {true, 1.0, {}}}}}};
  auto result = SummarizeWatchProgress(episodes, ReadJson(path));
  EXPECT_DOUBLE_EQ(result.seasons.at(1).fraction, 1.0 / 3.0);
  EXPECT_DOUBLE_EQ(result.show.fraction, 0.2);
  EXPECT_EQ(result.card, SeriesProgress::Card::Season);
  // A second completion must reuse the same totals, including unindexed episodes.
  episodes[1][2] = {true, 1.0, {}};
  result = SummarizeWatchProgress(episodes, ReadJson(path));
  EXPECT_DOUBLE_EQ(result.seasons.at(1).fraction, 2.0 / 3.0);
  EXPECT_DOUBLE_EQ(result.show.fraction, 0.4);
  EXPECT_FALSE(result.seasons.at(1).watched);
  EXPECT_FALSE(result.show.watched);
  g_directoryCache.ClearDirectory(root);
  fs::remove_all(root);
}

TEST(TestAppliancePlayback, IncompleteCatalogCannotFinishAGroup)
{
  const EpisodeProgress episodes{{1, {{1, {true, 1.0, {}}}}}};
  auto result = SummarizeWatchProgress(episodes, {});
  EXPECT_FALSE(result.seasons.at(1).watched);
  EXPECT_FALSE(result.show.watched);
  EXPECT_DOUBLE_EQ(result.show.fraction, 0.0);
  EXPECT_EQ(result.card, SeriesProgress::Card::Show);

  CVariant catalog;
  ASSERT_TRUE(CJSONVariantParser::Parse(R"({
    "number_of_seasons": 2, "number_of_episodes": 6,
    "seasons": [{"season_number": 1, "episode_count": 3}]
  })", catalog));
  result = SummarizeWatchProgress(episodes, catalog);
  EXPECT_DOUBLE_EQ(result.seasons.at(1).fraction, 1.0 / 3.0);
  EXPECT_FALSE(result.show.watched);
  EXPECT_EQ(result.card, SeriesProgress::Card::Season);
}

TEST(TestAppliancePlayback, StaleCatalogSuppressesInconsistentProgress)
{
  CVariant catalog;
  ASSERT_TRUE(CJSONVariantParser::Parse(R"({
    "number_of_seasons": 1, "number_of_episodes": 1,
    "seasons": [{"season_number": 1, "episode_count": 1}]
  })", catalog));
  EpisodeProgress episodes{{1, {{1, {true, 1.0, {}}}, {2, {false, 0.5, {}}}}}};
  auto result = SummarizeWatchProgress(episodes, catalog);
  EXPECT_DOUBLE_EQ(result.seasons.at(1).fraction, 0.0);
  EXPECT_DOUBLE_EQ(result.show.fraction, 0.0);
  EXPECT_FALSE(result.show.watched);
  EXPECT_EQ(result.card, SeriesProgress::Card::Episode);

  episodes[2] = {{1, {true, 1.0, {}}}};
  episodes[1].erase(2);
  result = SummarizeWatchProgress(episodes, catalog);
  EXPECT_TRUE(result.seasons.at(1).watched);
  EXPECT_DOUBLE_EQ(result.show.fraction, 0.0);
  EXPECT_EQ(result.card, SeriesProgress::Card::Show);
}

TEST(TestAppliancePlayback, DISABLED_MeasureRankOnly)
{
  const TitleContext title{"episode:tmdb:900000002", 45min};
  std::vector<FileCandidate> inputs;
  for (unsigned int i = 0; i < 160; ++i)
  {
    auto file = Remote(title, 'a', {SizeKind::Exact, 600000000 + 10000000ULL * i});
    file.identity.member = "synthetic/episode-" + std::to_string(i) + ".mkv";
    file.routes.push_back({"fixture", "1", std::to_string(i)});
    file.evidence.front().is3D = i >= 140;
    inputs.push_back(std::move(file));
  }
  for (unsigned int i = 0; i < 20; ++i)
  {
    auto duplicate = inputs[i];
    duplicate.routes.front().provider = "alternate";
    inputs.push_back(std::move(duplicate));
    auto local = inputs[i];
    local.identity = {Tier::Local, {}, "/synthetic/local-" + std::to_string(i) + ".mkv"};
    local.routes.clear();
    inputs.push_back(std::move(local));
  }
  ASSERT_EQ(inputs.size(), 200u);
  for (unsigned int i = 0; i < 10; ++i)
    ASSERT_EQ(RankFiles(inputs, title, {}, {}).size(), 160u);

#ifdef __linux__
  const auto residentKiB = [](const std::string& field)
  {
    std::ifstream status("/proc/self/status");
    std::string line;
    while (std::getline(status, line))
    {
      if (line.compare(0, field.size(), field) == 0)
        return std::stol(line.substr(field.size()));
    }
    return -1L;
  };
  const long baseline = residentKiB("VmRSS:");
  std::ofstream reset("/proc/self/clear_refs");
  const bool resetPeak = static_cast<bool>(reset << '5' << std::flush);
#endif

  std::array<double, 120> elapsed{};
  for (auto& sample : elapsed)
  {
    // RankFiles takes ownership. Prepare its mutable input before starting the clock.
    auto candidates = inputs;
    const auto start = PlaybackClock::now();
    const auto result = RankFiles(std::move(candidates), title, {}, {});
    sample = std::chrono::duration<double, std::milli>(PlaybackClock::now() - start).count();
    ASSERT_EQ(result.size(), 160u);
  }

#ifdef __linux__
  const long peak = residentKiB("VmHWM:");
  if (resetPeak && baseline >= 0 && peak > baseline)
    std::cout << "Warmed RSS " << baseline << " KiB, peak " << peak << " KiB, delta "
              << peak - baseline << " KiB\n";
  else
    std::cout << "Incremental RSS unresolved (baseline " << baseline << " KiB, peak " << peak
              << " KiB, reset " << resetPeak << ")\n";
#endif
  std::sort(elapsed.begin(), elapsed.end());
  std::cout << "Rank-only p95 " << elapsed[113] << " ms over " << elapsed.size() << " samples\n";
}

TEST(TestAppliancePlayback, BoundsRecoveryByAttemptsAndMonotonicTime)
{
  const PlaybackClock::time_point opened{};
  RetryBudget budget;
  EXPECT_TRUE(budget.CanTry(opened + 3h));
  const auto failed = opened + 3h;
  budget.Start(failed);
  budget.Start(failed + 10s);
  EXPECT_TRUE(budget.CanTry(failed + RETRY_TIME - 1ms));
  EXPECT_FALSE(budget.CanTry(failed + RETRY_TIME));
  budget.attempts = MAX_SOURCE_ATTEMPTS - 1;
  EXPECT_TRUE(budget.CanTry(failed));
  ++budget.attempts;
  EXPECT_FALSE(budget.CanTry(failed));
}

TEST(TestAppliancePlayback, ScopesCooldownByProfileAndRoute)
{
  const PlaybackClock::time_point failed{};
  PlaybackHistory history;
  const ResolverRoute route{"torbox", "11", "4"};
  history.CoolRoute(1, route, failed);
  EXPECT_TRUE(history.RouteCoolingDown(1, route, failed + ROUTE_COOLDOWN - 1ms));
  EXPECT_FALSE(history.RouteCoolingDown(1, route, failed + ROUTE_COOLDOWN));
  EXPECT_FALSE(history.RouteCoolingDown(2, route, failed));
  EXPECT_FALSE(history.RouteCoolingDown(1, {"torbox", "11", "7"}, failed));
}

TEST(TestAppliancePlayback, PrefersLastWorkingFileOnlyAfterEligibility)
{
  const TitleContext title{"episode:tmdb:900000002", 40min};
  auto first = Remote(title, 'a', {SizeKind::Exact, 2400000000});
  auto second = Remote(title, 'b', {SizeKind::Exact, 1200000000});
  auto local = first;
  local.identity = {Tier::Local, {}, "local.mkv"};
  SelectionPreferences preferences;
  auto remote = RankFiles({first, second}, title, preferences, {});
  ASSERT_EQ(remote.size(), 2u);
  EXPECT_EQ(remote.front().file.identity.torrentHash, first.identity.torrentHash);
  const auto preferred = StableFileKey(second.identity);
  PreferWorkingFile(remote, preferred);
  EXPECT_EQ(remote.front().file.identity.torrentHash, second.identity.torrentHash);
  auto locals = RankFiles({local}, title, preferences, {});
  PreferWorkingFile(locals, preferred);
  ASSERT_EQ(locals.size(), 1u);
  EXPECT_EQ(locals.front().file.identity.member, local.identity.member);
  preferences.skipped.insert(second.identity);
  remote = RankFiles({first, second}, title, preferences, {});
  PreferWorkingFile(remote, preferred);
  ASSERT_EQ(remote.size(), 1u);
  EXPECT_EQ(remote.front().file.identity.torrentHash, first.identity.torrentHash);
}

TEST(TestAppliancePlayback, LocalTierWinsAgainstPreferredHdrRemote)
{
  const TitleContext title{"movie:tmdb:900000001", 120min};
  auto remote = Remote(title, 'a', {SizeKind::Exact, 7200000000});
  remote.evidence.front().hdr = "hdr10";
  remote.evidence.front().source = Source::BluRay;
  auto local = Remote(title, 'b', {SizeKind::Unknown, 0});
  local.identity = {Tier::Local, {}, "/synthetic/movie.mkv"};
  local.evidence.front().resolution = 720;
  const DeviceCapabilities device{1080, std::nullopt, std::set<std::string>{"hdr10"}};
  const auto ranked = RankFiles({remote, local}, title, {}, device);
  ASSERT_EQ(ranked.size(), 2u);
  EXPECT_EQ(ranked.front().file.identity.tier, Tier::Local);
  EXPECT_EQ(ranked.back().file.identity.tier, Tier::Remote);
}

TEST(TestAppliancePlayback, PrefersCredibleMovieEncodeInBalancedAndHighQuality)
{
  const TitleContext movie{"movie:tmdb:900000001", 7200s};
  auto bluray = Remote(movie, 'a', {SizeKind::Exact, 1200000000});
  bluray.evidence.front().source = Source::BluRay;
  const auto web = Remote(movie, 'b', {SizeKind::Exact, 7200000000});

  SelectionPreferences preferences;
  for (const auto profile : {Profile::Balanced, Profile::HighQuality})
  {
    preferences.profile = profile;
    const auto ranked = RankFiles({bluray, web}, movie, preferences, {});
    ASSERT_EQ(ranked.size(), 2u);
    EXPECT_EQ(ranked.front().file.identity.torrentHash, web.identity.torrentHash);
    ASSERT_TRUE(ranked.front().mbPerMinute);
    EXPECT_DOUBLE_EQ(*ranked.front().mbPerMinute, 60.0);
  }

  bluray.evidence.front().size = web.evidence.front().size;
  for (const auto profile : {Profile::Balanced, Profile::HighQuality})
  {
    preferences.profile = profile;
    const auto ranked = RankFiles({web, bluray}, movie, preferences, {});
    ASSERT_EQ(ranked.size(), 2u);
    EXPECT_EQ(ranked.front().file.identity.torrentHash, bluray.identity.torrentHash);
  }
}

TEST(TestAppliancePlayback, RanksAnimationByProfileWithBoundedBalancedSizeBenefit)
{
  const TitleContext episode{"episode:tmdb:900000002", 1320s, true};
  const auto small = Remote(episode, 'a', {SizeKind::Exact, 550000000});
  const auto large = Remote(episode, 'b', {SizeKind::Exact, 2200000000});
  const auto tooSmall = Remote(episode, 'c', {SizeKind::Exact, 88000000});
  SelectionPreferences preferences;

  auto ranked = RankFiles({large, small}, episode, preferences, {});
  ASSERT_EQ(ranked.size(), 2u);
  EXPECT_DOUBLE_EQ(ranked[0].sizeScore, 1.0);
  EXPECT_DOUBLE_EQ(ranked[0].sizeScore, ranked[1].sizeScore);

  preferences.profile = Profile::DataSaver;
  ranked = RankFiles({large, small, tooSmall}, episode, preferences, {});
  ASSERT_EQ(ranked.size(), 3u);
  EXPECT_EQ(ranked.front().file.identity.torrentHash, small.identity.torrentHash);
  EXPECT_EQ(ranked.back().file.identity.torrentHash, tooSmall.identity.torrentHash);

  preferences.profile = Profile::HighQuality;
  ranked = RankFiles({small, large}, episode, preferences, {});
  ASSERT_EQ(ranked.size(), 2u);
  EXPECT_EQ(ranked.front().file.identity.torrentHash, large.identity.torrentHash);
}

TEST(TestAppliancePlayback, ExplicitAnimeKeywordForAnimatedCoProductions)
{
  CVariant details;
  ASSERT_TRUE(CJSONVariantParser::Parse(R"({
    "genres":[{"id":80},{"id":16}], "original_language":"en",
    "keywords":{"results":[{"id":42},{"id":210024}]}
  })", details));
  EXPECT_TRUE(IsAnime(details));
  details["keywords"]["keywords"] = details["keywords"]["results"];
  details["keywords"].erase("results");
  EXPECT_TRUE(IsAnime(details));
  details.erase("keywords");
  EXPECT_FALSE(IsAnime(details));
  details["original_language"] = "ja";
  EXPECT_TRUE(IsAnime(details));
  details["original_language"] = "zh";
  EXPECT_TRUE(IsAnime(details));
  details.erase("genres");
  EXPECT_FALSE(IsAnime(details));
}

TEST(TestAppliancePlayback, EnglishDefaultsAndAnimeOriginalAudio)
{
  CVariant entry;
  entry["originalLanguage"] = "ja-JP";
  EXPECT_EQ(PreferredAudio(entry, true), "eng");
  entry["anime"] = true;
  EXPECT_EQ(PreferredAudio(entry, false), "eng");
  EXPECT_EQ(PreferredAudio(entry, true), "jpn");
  entry["originalLanguage"] = "zh-CN";
  EXPECT_EQ(PreferredAudio(entry, true), "chi");
  EXPECT_GT(AudioPriority("ja", "jpn"), AudioPriority("eng", "jpn"));
  EXPECT_GT(AudioPriority("zh", "chi"), AudioPriority("jpn", "chi"));
  EXPECT_GT(AudioPriority("en", "eng"), AudioPriority("jpn", "eng"));
}

TEST(TestAppliancePlayback, OverrideSubtitlesOnlyForConfirmedForeignAudio)
{
  for (const auto* language : {"", "und", "und-US", "zxx", "mul", "mis", "???", "en-US", "eng"})
  {
    EXPECT_FALSE(EnableSubtitles(language, false)) << language;
    EXPECT_TRUE(EnableSubtitles(language, true)) << language;
  }
  for (const auto* language : {"ja", "jpn", "zh-CN", "zho", "cmn", "yue", "spa", "de"})
    EXPECT_TRUE(EnableSubtitles(language, false)) << language;
}

TEST(TestAppliancePlayback, RanksEnglishAudioThenFullSubtitlesWithoutExcludingFallbacks)
{
  const TitleContext episode{"episode:tmdb:900000002", 2700s};
  auto forced = Remote(episode, 'a', {});
  auto foreign = Remote(episode, 'b', {});
  auto preferred = Remote(episode, 'c', {});
  forced.evidence.front().audio = {{"eng"}, true};
  forced.evidence.front().subtitles = {{}, true};
  forced.evidence.front().forcedSubtitles = {"eng"};
  foreign.evidence.front().audio = {{"jpn"}, true};
  foreign.evidence.front().subtitles = {{"eng"}, true};
  preferred.evidence.front().audio = {{"eng"}, true};
  preferred.evidence.front().subtitles = {{"eng"}, true};

  const auto ranked = RankFiles({forced, foreign, preferred}, episode, {}, {});
  ASSERT_EQ(ranked.size(), 3u);
  EXPECT_EQ(ranked[0].file.identity.torrentHash, preferred.identity.torrentHash);
  EXPECT_EQ(ranked[1].file.identity.torrentHash, forced.identity.torrentHash);
  EXPECT_EQ(ranked[2].file.identity.torrentHash, foreign.identity.torrentHash);
}

TEST(TestAppliancePlayback, VerifiedForeignOnlyAudioRanksBelowUnverifiedCopies)
{
  const TitleContext episode{"episode:tmdb:900000002", 2700s};
  auto foreign = Remote(episode, 'a', {SizeKind::Exact, 1800000000});
  foreign.evidence.front().audio = {{"jpn"}, true};
  foreign.evidence.front().subtitles = {{"eng"}, true};
  auto hint = foreign;
  hint.evidence.front().audio = {{"eng"}, false};
  const auto unknown = Remote(episode, 'b', {});
  for (auto files : {std::vector{foreign, hint, unknown}, std::vector{hint, foreign, unknown}})
  {
    const auto ranked = RankFiles(files, episode, {}, {});
    ASSERT_EQ(ranked.size(), 2u);
    EXPECT_EQ(ranked[0].file.identity.torrentHash, unknown.identity.torrentHash);
    EXPECT_EQ(ranked[1].file.identity.torrentHash, foreign.identity.torrentHash);
  }
}

TEST(TestAppliancePlayback, ScoresEpisodeMemberBytesAndAppliesRemoteCaps)
{
  TitleContext episode{"episode:tmdb:900000002", 2700s};
  const auto exact = Remote(episode, 'a', FileSize::FromMemberBytes(CVariant{1800000000}));
  const auto estimate = Remote(episode, 'b', {SizeKind::Estimate, 1800000000});
  const auto pack = Remote(episode, 'c', {SizeKind::PackTotal, 40000000000ULL});
  const auto malformed = Remote(episode, 'd', FileSize::FromMemberBytes(CVariant{-1}));

  auto ranked = RankFiles({pack, estimate, exact, malformed}, episode, {}, {});
  ASSERT_EQ(ranked.size(), 4u);
  EXPECT_EQ(ranked[0].file.identity.torrentHash, exact.identity.torrentHash);
  ASSERT_TRUE(ranked[0].mbPerMinute);
  EXPECT_DOUBLE_EQ(*ranked[0].mbPerMinute, 40.0);
  EXPECT_DOUBLE_EQ(ranked[1].sizeScore, ranked[0].sizeScore * 0.5);
  EXPECT_FALSE(ranked[2].mbPerMinute);
  EXPECT_EQ(ranked[2].file.evidence.front().size.kind, SizeKind::PackTotal);
  EXPECT_FALSE(ranked[3].mbPerMinute);
  EXPECT_EQ(ranked[3].file.evidence.front().size.kind, SizeKind::Unknown);
  EXPECT_EQ(FileSize::FromMemberBytes(CVariant{1.2}).kind, SizeKind::Unknown);
  EXPECT_EQ(FileSize::FromMemberBytes(CVariant{"1800000000"}).kind, SizeKind::Unknown);

  SelectionPreferences preferences;
  preferences.maxStreamBytes = 1799999999;
  ranked = RankFiles({exact, estimate, pack}, episode, preferences, {});
  ASSERT_EQ(ranked.size(), 1u);
  EXPECT_EQ(ranked[0].file.identity.torrentHash, pack.identity.torrentHash);
  preferences.allowUnknownSize = false;
  EXPECT_TRUE(RankFiles({exact, estimate, pack}, episode, preferences, {}).empty());

  preferences.maxStreamBytes = 1800000000;
  preferences.maxStreamBitsPerSecond = 5000000;
  EXPECT_TRUE(RankFiles({exact}, episode, preferences, {}).empty());
  preferences.maxStreamBitsPerSecond = 6000000;
  ASSERT_EQ(RankFiles({exact}, episode, preferences, {}).size(), 1u);

  episode.runtime = 0s;
  ranked = RankFiles({exact}, episode, {}, {});
  ASSERT_EQ(ranked.size(), 1u);
  EXPECT_FALSE(ranked[0].mbPerMinute);
  EXPECT_DOUBLE_EQ(ranked[0].sizeScore, 0.0);
}

TEST(TestAppliancePlayback, KeepsLocalOrderAndMergesOnlyTheSameTorrentMember)
{
  const TitleContext episode{"episode:tmdb:900000002", 2700s};
  auto first = Remote(episode, 'A', {SizeKind::PackTotal, 40000000000ULL});
  first.routes = {{"one", "101", "7"}};
  first.evidence.front().reportedBy = "one";
  auto alternate = Remote(episode, 'a', {SizeKind::Exact, 1800000000});
  alternate.routes = {{"one", "101", "7"}, {"two", "008", "4"}};
  alternate.evidence.front().reportedBy = "two";
  auto otherMember = alternate;
  otherMember.identity.member = "alternate.mkv";
  auto otherTorrent = alternate;
  otherTorrent.identity.torrentHash = std::string(40, 'b');

  auto wrongEpisode = Remote(episode, 'c', {SizeKind::Exact, 1800000000});
  wrongEpisode.evidence.front().titleKey = "episode:tmdb:900000003";
  auto unsupported = Remote(episode, 'd', {SizeKind::Exact, 1800000000});
  unsupported.evidence.front().codec = "av1";
  auto unavailable = Remote(episode, 'e', {SizeKind::Exact, 1800000000});
  unavailable.evidence.front().availability = Availability::Unavailable;
  auto unconfirmed = Remote(episode, 'f', {SizeKind::Exact, 1800000000});
  unconfirmed.evidence.front().titleKey.clear();

  auto local = Remote(episode, '0', {SizeKind::Exact, 9999999999ULL});
  local.identity = {Tier::Local, {}, "/test/z.mkv"};
  auto otherLocal = local;
  otherLocal.identity.member = "/test/a.mkv";
  const DeviceCapabilities device{1080, std::set<std::string>{"h264"}, std::nullopt};
  SelectionPreferences preferences;
  preferences.maxStreamBytes = 2000000000;

  std::vector<FileCandidate> input{first,        alternate,   otherMember, otherTorrent,
                                   wrongEpisode, unsupported, unavailable, unconfirmed,
                                   local,        otherLocal};
  for (const auto profile : {Profile::Balanced, Profile::HighQuality, Profile::DataSaver})
  {
    preferences.profile = profile;
    const auto ranked = RankFiles(input, episode, preferences, device);
    ASSERT_EQ(ranked.size(), 5u);
    EXPECT_EQ(ranked[0].file.identity.member, local.identity.member);
    EXPECT_EQ(ranked[1].file.identity.member, otherLocal.identity.member);
    EXPECT_EQ(ranked[2].file.identity.member, otherMember.identity.member);
    EXPECT_EQ(ranked[3].file.identity.member, first.identity.member);
    ASSERT_EQ(ranked[3].file.evidence.size(), 2u);
    EXPECT_NE(ranked[3].file.evidence[0].reportedBy, ranked[3].file.evidence[1].reportedBy);
    ASSERT_EQ(ranked[3].file.routes.size(), 2u);
    EXPECT_EQ(ranked[3].file.routes[0].fileId, "7");
    EXPECT_EQ(ranked[3].file.routes[1].provider, "two");
    ASSERT_TRUE(ranked[3].mbPerMinute);
    EXPECT_DOUBLE_EQ(*ranked[3].mbPerMinute, 40.0);
    EXPECT_EQ(ranked[4].file.identity.torrentHash, otherTorrent.identity.torrentHash);

    std::reverse(input.begin(), input.begin() + 8);
    const auto shuffled = RankFiles(input, episode, preferences, device);
    ASSERT_EQ(ranked.size(), shuffled.size());
    for (size_t i = 0; i < ranked.size(); ++i)
    {
      EXPECT_EQ(ranked[i].file.identity.torrentHash, shuffled[i].file.identity.torrentHash);
      EXPECT_EQ(ranked[i].file.identity.member, shuffled[i].file.identity.member);
    }
  }

  preferences.skipped.insert(first.identity);
  const auto ranked = RankFiles({first, alternate, otherMember}, episode, preferences, device);
  ASSERT_EQ(ranked.size(), 1u);
  EXPECT_EQ(ranked.front().file.identity.member, otherMember.identity.member);

  wrongEpisode.identity = otherMember.identity;
  EXPECT_TRUE(RankFiles({otherMember, wrongEpisode}, episode, preferences, device).empty());
}

TEST(TestAppliancePlayback, AppliesCapabilitiesAndPrefersVerifiedTracks)
{
  const TitleContext movie{"movie:tmdb:900000001", 7200s};
  auto hinted = Remote(movie, 'a', {SizeKind::Exact, 7200000000});
  hinted.evidence.front().audio.languages = {"jpn"};
  auto verified = Remote(movie, 'b', {SizeKind::Exact, 7200000000});
  verified.evidence.front().audio = {{"jpn"}, true};
  verified.evidence.front().subtitles = {{"eng"}, true};
  auto forcedOnly = verified;
  forcedOnly.identity.torrentHash = std::string(40, 'c');
  forcedOnly.evidence.front().subtitles.languages.clear();
  forcedOnly.evidence.front().forcedSubtitles = {"eng"};
  auto hdr = hinted;
  hdr.identity.torrentHash = std::string(40, 'd');
  hdr.evidence.front().hdr = "hdr10";
  hdr.evidence.front().resolution = 2160;
  auto stereo3D = verified;
  stereo3D.identity.torrentHash = std::string(40, 'e');
  stereo3D.evidence.front().is3D = true;

  const DeviceCapabilities device{1080, std::nullopt, std::set<std::string>{}, false};
  SelectionPreferences preferences;
  preferences.preferredAudio = "jpn";
  const auto ranked =
      RankFiles({hinted, verified, forcedOnly, hdr, stereo3D}, movie, preferences, device);
  ASSERT_EQ(ranked.size(), 3u);
  EXPECT_EQ(ranked.front().file.identity.torrentHash, verified.identity.torrentHash);

  preferences.capabilityOverrides = {2160, std::nullopt, std::set<std::string>{"hdr10"}};
  ASSERT_EQ(RankFiles({hdr}, movie, preferences, device).size(), 1u);
  EXPECT_TRUE(RankFiles({stereo3D}, movie, preferences, {}).empty());
  preferences.allow3D = true;
  EXPECT_TRUE(RankFiles({stereo3D}, movie, preferences, device).empty());
  preferences.capabilityOverrides.supports3D = true;
  ASSERT_EQ(RankFiles({stereo3D}, movie, preferences, device).size(), 1u);
  preferences.excludedResolutions.insert(2160);
  EXPECT_TRUE(RankFiles({hdr}, movie, preferences, device).empty());
  preferences.excludedCodecs.insert("h264");
  EXPECT_TRUE(RankFiles({hinted}, movie, preferences, device).empty());
}

TEST(TestAppliancePlayback, PrefersSupportedHdrAndUsesSavedProviderSortForQualityTies)
{
  const TitleContext movie{"movie:tmdb:900000001", 7200s};
  auto sdr = Remote(movie, 'a', {SizeKind::Exact, 7200000000});
  sdr.evidence.front().hdr = "sdr";
  sdr.routes = {{"preferred", "11", "0"}};
  auto hdr = Remote(movie, 'b', {SizeKind::Exact, 7200000000});
  hdr.evidence.front().hdr = "hdr10";
  hdr.routes = {{"other", "22", "0"}};

  SelectionPreferences preferences;
  preferences.providerOrder = {"preferred"};
  DeviceCapabilities device;
  device.hdrFormats = std::set<std::string>{"hdr10"};
  auto ranked = RankFiles({sdr, hdr}, movie, preferences, device);
  ASSERT_EQ(ranked.size(), 2u);
  EXPECT_EQ(ranked.front().file.identity.torrentHash, hdr.identity.torrentHash);

  preferences.providerOrder = {"other"};
  ranked = RankFiles({sdr, hdr}, movie, preferences, {});
  ASSERT_EQ(ranked.size(), 2u);
  EXPECT_EQ(ranked.front().file.identity.torrentHash, hdr.identity.torrentHash);
  preferences.providerOrder.clear();
  ranked = RankFiles({hdr, sdr}, movie, preferences, {});
  ASSERT_EQ(ranked.size(), 2u);
  EXPECT_EQ(ranked.front().file.identity.torrentHash, sdr.identity.torrentHash);
}

TEST(TestAppliancePlayback, HomeUsesOriginalLanguageAndAnimatedAnimeOnly)
{
  CVariant row;
  ASSERT_TRUE(CJSONVariantParser::Parse(R"({"genre_ids":[35,16]})", row));
  EXPECT_FALSE(IsHomeCatalogTitle(row, false));
  EXPECT_FALSE(IsHomeCatalogTitle(row, true));
  row["original_language"] = "en";
  EXPECT_TRUE(IsHomeCatalogTitle(row, false));
  EXPECT_FALSE(IsHomeCatalogTitle(row, true));
  row["original_language"] = "fr";
  EXPECT_FALSE(IsHomeCatalogTitle(row, false));
  EXPECT_FALSE(IsHomeCatalogTitle(row, true));
  row["original_language"] = "ja";
  EXPECT_FALSE(IsHomeCatalogTitle(row, false));
  EXPECT_TRUE(IsHomeCatalogTitle(row, true));
  row["original_language"] = "zh";
  EXPECT_TRUE(IsHomeCatalogTitle(row, true));
  row.erase("genre_ids");
  EXPECT_FALSE(IsHomeCatalogTitle(row, true));
}

TEST(TestAppliancePlayback, CalendarDatesMustIdentifyOneEpisodeInTheSeason)
{
  CVariant season;
  ASSERT_TRUE(CJSONVariantParser::Parse(R"({"episodes":[
    {"air_date":"2026-01-03"}, {"air_date":"2026-01-04"}, {"air_date":null},
    {"air_date":"2026-01-03"}, {"air_date":"2026-02-30"}, {}
  ]})", season));
  IdentifyUniqueAirDates(season);
  const auto& episodes = season["episodes"];
  for (unsigned int i = 0; i < episodes.size(); ++i)
    EXPECT_EQ(episodes[i]["uniqueAirDate"].asBoolean(), i == 1) << i;
}

TEST(TestAppliancePlayback, VerifiesDailyShowsByDateAndGuest)
{
  CVariant episode;
  ASSERT_TRUE(CJSONVariantParser::Parse(R"({
    "query":"Nightly Starring Alex Reed","title":"Jane Doe, Chris Smith",
    "episode":"s12e103","airDate":"2026-01-03","talkShow":true
  })", episode));
  CVariant files;
  ASSERT_TRUE(CJSONVariantParser::Parse(R"([
    {"id":1,"name":"Nightly.Starring.Alex.Reed.2026.01.04.Jane.Doe.mkv"},
    {"id":2,"name":"Nightly.Starring.Alex.Reed.2026.01.03.S12E104.mkv"},
    {"id":3,"name":"Nightly.Starring.Alex.Reed.2026.01.03.Wrong.Guest.mkv"},
    {"id":4,"name":"Alex.Reed.2026.01.03.1080p.mkv"},
    {"id":5,"name":"Other.Show.2026.01.03.Jane.Doe.mkv"},
    {"id":6,"name":"Alex.Reed.2026.01.03.Jane.Doe.720p.Sample.mkv"},
    {"id":7,"name":"Season 11/Alex.Reed.2026.01.03.Jane.Doe.mkv"}
  ])", files));
  EXPECT_TRUE(SelectFile(files, episode).isNull());
  for (const auto* name : {"Nightly.Starring.Alex.Reed.2026-01-03.1080p.mkv",
                           "Nightly.Starring.Alex.Reed.2026.01.03.Jane.Doe.Chris.Smith.mkv",
                           "Alex.Reed.2026.01.03.Jane.Doe.720p.WEB-DL.mkv"})
  {
    auto pack = files;
    CVariant member;
    member["id"] = 8;
    member["name"] = name;
    pack.push_back(member);
    EXPECT_EQ(SelectFile(pack, episode)["id"].asInteger(-1), 8) << name;
    auto unknown = episode;
    unknown.erase("airDate");
    EXPECT_TRUE(SelectFile(pack, unknown).isNull());
    member["id"] = 9;
    member["name"] = "Nightly.Starring.Alex.Reed.S12E103.720p.mkv";
    pack.push_back(member);
    EXPECT_TRUE(SelectFile(pack, episode).isNull());
    EXPECT_EQ(SelectFile(pack, unknown)["id"].asInteger(-1), 9);
  }
}

TEST(TestAppliancePlayback, AcceptsOnlyVerifiedEpisodeAndKeepsExactFileBytes)
{
  CVariant episode;
  ASSERT_TRUE(CJSONVariantParser::Parse(R"({"episode":"s01e02","title":"Return","query":"Show"})",
                                        episode));
  CVariant pack;
  ASSERT_TRUE(CJSONVariantParser::Parse(R"([
    {"id":1,"name":"Show/Show.S01E02.Arrival.mkv","size":40000000000},
    {"id":2,"name":"Show/Show.S01E02.Return.Again.mkv","size":1900000000},
    {"id":3,"name":"Show/Show.S01E03.Return.mkv","size":1700000000},
    {"id":5,"name":"Other.S01E02.Return.mkv","size":1800000000}
  ])",
                                        pack));
  EXPECT_TRUE(SelectFile(pack, episode).isNull());

  CVariant confirmed;
  ASSERT_TRUE(CJSONVariantParser::Parse(
      R"({"id":4,"name":"Show/Show.S01E02.Return.1080p.mkv","size":1800000000})", confirmed));
  pack.push_back(confirmed);
  const auto selected = SelectFile(pack, episode);
  EXPECT_EQ(selected["id"].asInteger(), 4);
  EXPECT_EQ(FileSize::FromMemberBytes(selected["size"]).bytes, 1800000000u);

  confirmed["id"] = 5;
  pack.push_back(confirmed);
  EXPECT_TRUE(SelectFile(pack, episode).isNull());
}

TEST(TestAppliancePlayback, AcceptsMissingEpisodeTitleOnlyWithExactShowAndMarker)
{
  CVariant episode;
  ASSERT_TRUE(CJSONVariantParser::Parse(R"({"episode":"s01e02","title":"Return","query":"Show"})",
                                        episode));
  CVariant pack;
  ASSERT_TRUE(CJSONVariantParser::Parse(R"([
    {"id":0,"name":"Other.Show.S01E02.1080p.mkv"},
    {"id":1,"name":"Show.S01E02-E03.WEB-DL.mkv"},
    {"id":2,"name":"Show.1x02.Arrival.1080p.mkv"},
    {"id":3,"name":"Show.S01E03.720p.mkv"},
    {"id":4,"name":"Show/Season 1/02.mkv"},
    {"id":5,"name":"Show/Season 2/S01E02.mkv"},
    {"id":6,"name":"S01E02.mkv"},
    {"id":8,"name":"Show.S01E02.1080p.Sample.mkv"},
    {"id":9,"name":"Sample/Show.S01E02.1080p.mkv"}
  ])", pack));
  EXPECT_TRUE(SelectFile(pack, episode).isNull());
  CVariant file;
  file["id"] = 7;
  for (const auto* name : {"Show.S01E02.1080p.WEB-DL.mkv", "Show/Season 1/S01E02.mkv",
                           "Show.1x02.720p.mkv"})
  {
    file["name"] = name;
    auto files = pack;
    files.push_back(file);
    EXPECT_EQ(SelectFile(files, episode)["id"].asInteger(-1), 7) << name;
    file["name"] = "Show.S01E02.Return.mkv";
    files.push_back(file);
    EXPECT_TRUE(SelectFile(files, episode).isNull());
  }
}

TEST(TestAppliancePlayback, VerifiesAlternateEpisodeLabelsAndPackRoots)
{
  CVariant episode;
  ASSERT_TRUE(CJSONVariantParser::Parse(R"({"episode":"s01e02","title":"Return","query":"Show"})",
                                        episode));
  CVariant files;
  ASSERT_TRUE(CJSONVariantParser::Parse(R"([
    {"id":1,"name":"Show.Season.1.Episode.3.Return.mkv"},
    {"id":2,"name":"Show.01x02-03.mkv"},
    {"id":3,"name":"Show.S1.E2.Arrival.1080p.mkv"},
    {"id":4,"name":"Show.Season.2.Episode.2.Return.mkv"},
    {"id":5,"name":"Show.S1E2E3.mkv"},
    {"id":6,"name":"Season 2/Show.S1.E2.Return.mkv"},
    {"id":7,"name":"S1.E2.Return.mkv"}
  ])", files));
  EXPECT_TRUE(SelectFile(files, episode).isNull());
  EXPECT_TRUE(SelectFile(files, episode, "Other.Show.S01.1080p").isNull());
  EXPECT_TRUE(SelectFile(files, episode, "Show.S02.1080p").isNull());
  EXPECT_EQ(SelectFile(files, episode, "Show.S01.Complete.1080p")["id"].asInteger(-1), 7);

  for (const auto* name : {"Show.Season.1.Episode.2.Return.720p.mkv", "Show.01x02.mkv",
                           "Show.S1.Ep2.mkv", "Show/Season 01/1x2.Return.mkv"})
  {
    auto pack = files;
    CVariant member;
    member["id"] = 8;
    member["name"] = name;
    pack.push_back(member);
    EXPECT_EQ(SelectFile(pack, episode)["id"].asInteger(-1), 8) << name;
  }
}

TEST(TestAppliancePlayback, MovieIdentityDoesNotDependOnMemberBytes)
{
  CVariant movie;
  ASSERT_TRUE(CJSONVariantParser::Parse(R"json({"title":"Pilot Movie (2026)"})json", movie));
  CVariant files;
  ASSERT_TRUE(CJSONVariantParser::Parse(R"([
    {"id":0,"name":"Other.Movie.(2026).1080p.mkv","size":7200000123},
    {"id":1,"name":"Pilot.Movie.2026.1080p.mkv","size":-1},
    {"id":3,"name":"Pilot.Movie.1990.1080p.mkv","size":7200000123}
  ])",
                                        files));
  const auto selected = SelectFile(files, movie);
  EXPECT_EQ(selected["id"].asInteger(-1), 1);
  EXPECT_EQ(FileSize::FromMemberBytes(selected["size"]).kind, SizeKind::Unknown);

  movie["title"] = "Pilot Movie";
  movie["query"] = "Pilot Movie (2026)";
  EXPECT_EQ(SelectFile(files, movie)["id"].asInteger(-1), 1);

  CVariant duplicate = selected;
  duplicate["id"] = 2;
  duplicate["size"] = uint64_t{7200000123};
  files.push_back(duplicate);
  EXPECT_TRUE(SelectFile(files, movie).isNull());
}

TEST(TestAppliancePlayback, ResolvesHashesFromTorrentMetadataAndMagnets)
{
  const std::string info = "d6:lengthi4e4:name5:a.mkv12:piece lengthi4e6:pieces20:ABCDEFGHIJKLMNOPQRSTe";
  const auto expected = "71013138af21f905df2fa7e3dd0a250c2cd31025";
  EXPECT_EQ(TorrentInfoHash("d4:info" + info + "e"), expected);
  EXPECT_EQ(TorrentInfoHash("d7:comment6:4:info4:info" + info + "e"), expected);
  EXPECT_TRUE(TorrentInfoHash("d4:info" + info + "4:info" + info + "e").empty());
  EXPECT_TRUE(TorrentInfoHash("d4:infod4:name5:a.mkvee").empty());
  EXPECT_TRUE(TorrentInfoHash("d4:info" + info).empty());
  EXPECT_TRUE(TorrentInfoHash("d4:info" + std::string(100, 'l')).empty());
  const auto hex = "0123456789abcdef0123456789abcdef01234567";
  EXPECT_EQ(MagnetInfoHash("magnet:?dn=fixture&xt=urn%3Abtih%3AAERUKZ4JVPG66AJDIVTYTK6N54ASGRLH"), hex);
  EXPECT_EQ(MagnetInfoHash(std::string("magnet:?xt=urn:btih:") + hex), hex);
  EXPECT_TRUE(MagnetInfoHash("https://example.invalid/file").empty());
  EXPECT_TRUE(MagnetInfoHash("magnet:?xt=urn:btih:bad").empty());
}

TEST(TestAppliancePlayback, ConfirmsMembersWithDirectoryEvidenceAndReleasePunctuation)
{
  CVariant episode;
  ASSERT_TRUE(CJSONVariantParser::Parse(R"({"query":"Pilot: Show","title":"The Return","episode":"s01e02"})", episode));
  CVariant files;
  ASSERT_TRUE(CJSONVariantParser::Parse(R"([
    {"id":0,"name":"Pilot.Show/Season 02/02.The.Return.mkv"},
    {"id":1,"name":"Pilot.Show/Season 01/03.The.Return.mkv"},
    {"id":2,"name":"Pilot.Show/Season 01/02.Arrival.mkv"},
    {"id":3,"name":"Other.Show/Season 01/02.The.Return.mkv"},
    {"id":4,"name":"Pilot.Show/Season 01/02.The.Return.[1080p].mkv"}
  ])", files));
  EXPECT_EQ(SelectFile(files, episode)["id"].asInteger(-1), 4);
  CVariant movie;
  ASSERT_TRUE(CJSONVariantParser::Parse(R"json({"query":"Pilot: Return (2026)","title":"Pilot: Return"})json", movie));
  ASSERT_TRUE(CJSONVariantParser::Parse(R"([
    {"id":0,"name":"Pilot.Return.1996-GROUP.mkv"},
    {"id":1,"name":"Pilot.Return.2026-GROUP.mkv"}
  ])", files));
  EXPECT_EQ(SelectFile(files, movie)["id"].asInteger(-1), 1);
  files[1]["name"] = "  Pilot.._ -Return---2026..._[1080p].mkv";
  EXPECT_EQ(SelectFile(files, movie)["id"].asInteger(-1), 1);
}

TEST(TestAppliancePlayback, LocalCatalogQueryRemovesReleaseGroupsButPreservesTitleAndYear)
{
  for (const auto* stem : {"[Team] Local.Movie.2026.[WEB-DL 1080p][x265]",
                           "Local Movie (2026) {edition-Extended Cut}",
                           "Local.Movie.2026.1080p.BluRay.x264-Group"})
  {
    const auto query = ParseLocalTitle(stem);
    EXPECT_EQ("local movie", query.name) << stem;
    EXPECT_EQ("2026", query.year) << stem;
  }
  EXPECT_EQ("local movie", ParseLocalTitle("Local.Movie.WEB.DL.AV1").name);
  EXPECT_EQ("local movie", ParseLocalTitle("Local.Movie.Directors.Cut.2026.BluRay").name);
  EXPECT_EQ("local movie", ParseLocalTitle("Local Movie (2026) - [Bluray-2160p][DV HDR10]").name);
  EXPECT_EQ("local movie", ParseLocalTitle("Local Movie {edition-Extended Cut}").name);
  EXPECT_EQ("2001 a space odyssey", ParseLocalTitle("2001.A.Space.Odyssey.1968").name);
  EXPECT_TRUE(ParseLocalTitle(std::string(256, 'x')).name.empty());
}

TEST(TestAppliancePlayback, LocalEpisodeRecognizesReleaseTagsAndSeasonFolders)
{
  const std::string folder = "/media/";
  for (const auto* path :
       {"Fixture Series (2023)/Season 04/Fixture Series (2023) - S04E03 - Third "
        "[Bluray-720p][OPUS 2.0][AV1]-Group.mkv",
        "Fixture Series (2023)/Season 04/S04E03 [WEBDL-1080p][DTS-HD].mkv",
        "Fixture.Series.(2023).4x03.mkv", "Fixture Series (2023).Season 4.Episode 3.mkv",
        "Fixture Series (2023)/Season 4/Ep03 - Third.mkv",
        "Fixture Series (2023) S04 Complete/03 - Third.mp4"})
  {
    const auto episode = ParseLocalEpisode(folder + path, folder);
    ASSERT_TRUE(episode) << path;
    EXPECT_EQ(episode->series, "Fixture Series (2023)") << path;
    EXPECT_EQ(episode->season, 4) << path;
    EXPECT_EQ(episode->episode, 3) << path;
  }

  const auto special = ParseLocalEpisode("/media/Fixture/Specials/01.mkv", folder);
  ASSERT_TRUE(special);
  EXPECT_EQ(special->series, "Fixture");
  EXPECT_EQ(special->season, 0);
  EXPECT_EQ(special->episode, 1);
  EXPECT_FALSE(ParseLocalEpisode("/media/Fixture Movie (2023) [Bluray-720p].mkv", folder));
  EXPECT_FALSE(ParseLocalEpisode("/media/03 - Movie.mkv", folder));
}

TEST(TestAppliancePlayback, LocalEpisodeGroupsButDoesNotAssignAmbiguousNumbers)
{
  const std::string folder = "/media/";
  for (const auto* path : {"Fixture.S01E01-E02.mkv", "Fixture.S01E01E02.mkv",
                           "Fixture/Season 2/Fixture.1x03.mkv", "Fixture.1x01.Part.1x02.mkv",
                           "Fixture.S01E01 [Bluray-720p] [tmdb-100].mkv",
                           "Fixture.S01E01 {TVDBid=123}.mkv", "Fixture/Season 1/Pilot.mkv"})
  {
    const auto episode = ParseLocalEpisode(folder + path, folder);
    ASSERT_TRUE(episode) << path;
    EXPECT_EQ(episode->series, "Fixture") << path;
    EXPECT_LT(episode->episode, 0) << path;
  }
}

TEST(TestAppliancePlayback, LocalTrailersStayWithTheirMovieShowOrSeason)
{
  namespace fs = std::filesystem;
  const auto root = CSpecialProtocol::TranslatePath("special://temp/local-trailers/");
  const auto folder = root + "Example/";
  const auto season = folder + "Season 02/";
  fs::remove_all(root);
  fs::create_directories(season);
  for (const auto& path : {folder + "Feature.mkv", folder + "Feature-Trailer.mp4",
                           folder + "Other-trailer.mkv", folder + "trailer.mp4",
                           season + "trailer.mkv", season + "Example.S02E01.mkv"})
    std::ofstream{path} << "fixture";

  CFileItem movie(folder + "Feature.mkv", false);
  movie.SetProperty("ApplianceMediaFolder", folder);
  EXPECT_EQ(LocalTrailerPaths(movie, -1), (std::vector<std::string>{folder + "Feature-Trailer.mp4"}));

  CFileItem show(season + "Example.S02E01.mkv", false);
  show.SetProperty("ApplianceUnmatchedShow", "example");
  show.SetProperty("ApplianceMediaFolder", folder);
  EXPECT_EQ(LocalTrailerPaths(show, -1), (std::vector<std::string>{folder + "trailer.mp4"}));
  EXPECT_EQ(LocalTrailerPaths(show, 2), (std::vector<std::string>{season + "trailer.mkv"}));
  EXPECT_TRUE(LocalTrailerPaths(show, 1).empty());
  show.SetProperty("ApplianceMediaFolder", season);
  EXPECT_TRUE(LocalTrailerPaths(show, -1).empty());
  fs::remove_all(root);
}

TEST(TestAppliancePlayback, FolderRescanReconcilesReplacedAndDeletedCopies)
{
  namespace fs = std::filesystem;
  const auto root = CSpecialProtocol::TranslatePath("special://temp/rescan-index/");
  const auto parent = CSpecialProtocol::TranslatePath("special://temp/rescan-media/");
  const auto folder = parent + "collection/";
  const auto media = folder + "feature.mkv";
  const auto nfo = folder + "feature.nfo";
  fs::create_directories(folder);
  std::ofstream{media} << "fixture";
  const auto replace = [&](int id)
  {
    std::ofstream{nfo} << "<movie><title>Fixture</title><uniqueid type=\"tmdb\" default=\"true\">"
                       << id << "</uniqueid></movie>";
  };
  const auto copies = [&](int id)
  {
    std::ifstream input(root + "index/movie-tmdb-" + std::to_string(id) + ".json");
    CVariant entry;
    const std::string json(std::istreambuf_iterator<char>{input}, {});
    EXPECT_TRUE(CJSONVariantParser::Parse(json, entry));
    return entry["local"].size();
  };

  replace(123);
  std::ofstream{folder + "feature-trailer.mp4"} << "fixture";
  std::ofstream{folder + "Trailer.MKV"} << "fixture";
  std::vector<std::pair<int, int>> updates;
  ASSERT_TRUE(ImportMediaFolder(folder, root, [&](int current, int total)
                                { updates.emplace_back(current, total); }));
  ASSERT_EQ(updates.size(), 2u);
  EXPECT_EQ(updates.front(), std::make_pair(1, 0));
  EXPECT_EQ(updates.back(), std::make_pair(1, 1));
  EXPECT_EQ(copies(123), 1u);
  fs::remove(folder + "feature-trailer.mp4");
  fs::remove(folder + "Trailer.MKV");
  replace(456);
  ASSERT_TRUE(ImportMediaFolder(folder, root));
  EXPECT_EQ(copies(123), 0u);
  EXPECT_EQ(copies(456), 1u);
  EXPECT_TRUE(fs::exists(root + "library/movies/movie-tmdb-123.mkv"));

  fs::remove(media);
  fs::remove(nfo);
  fs::remove(folder);
  EXPECT_FALSE(ImportMediaFolder(folder, root));
  EXPECT_EQ(copies(456), 1u);
  fs::create_directories(folder);
  ASSERT_TRUE(ImportMediaFolder(folder, root));
  EXPECT_EQ(copies(456), 0u);
  EXPECT_TRUE(fs::exists(root + "library/movies/movie-tmdb-456.mkv"));

  // Each folder owns its own scan, including when the same copy appears
  // beneath two configured paths.
  std::ofstream{media} << "replacement";
  replace(456);
  ASSERT_TRUE(ImportMediaFolder(parent, root));
  ASSERT_TRUE(ImportMediaFolder(folder, root));
  fs::remove(media);
  ASSERT_TRUE(ImportMediaFolder(parent, root));
  EXPECT_EQ(copies(456), 1u);
  ASSERT_TRUE(ImportMediaFolder(folder, root));
  EXPECT_EQ(copies(456), 0u);
}

TEST(TestAppliancePlayback, KeepsDistinctLocalFilesInIndexOrder)
{
  CVariant entry;
  ASSERT_TRUE(CJSONVariantParser::Parse(R"({"local":["smb://example.invalid/test/one.mkv",
    "https://example.invalid/not-local.mkv", "smb://example.invalid/test/sub/../one.mkv",
    {"path":"/test/two.mkv","bytes":42,"format":"1080p WEB-DL H264"},
    {"path":"/test/3d.mkv","is3D":true}, "relative.mkv",
    "nfs://example.invalid/share/three.mpg"]})",
                                        entry));
  const Title title{"/test/anchor.mkv", "movie:tmdb:900000001", {}};
  const auto ranked = RankFiles(LocalFiles(entry, title), {title.key}, {}, {});
  ASSERT_EQ(ranked.size(), 3u);
  EXPECT_EQ(ranked[2].file.localPath, "nfs://example.invalid/share/three.mpg");
  EXPECT_EQ(ranked[0].file.localPath, "smb://example.invalid/test/one.mkv");
  EXPECT_EQ(ranked[1].file.localPath, "/test/two.mkv");
  EXPECT_EQ(ranked[1].file.evidence.front().size.bytes, 42u);
  EXPECT_EQ(ranked[1].file.evidence.front().resolution, 1080u);
  EXPECT_EQ(ranked[1].file.evidence.front().source, Source::WebDl);
  EXPECT_EQ(ranked[1].file.evidence.front().codec, "h264");
}

TEST(TestAppliancePlayback, CacheOffersRespectHealthFiltersAndExplicitSkips)
{
  const TitleContext title{"movie:tmdb:900000001", 120min};
  SelectionPreferences preferences;
  const CacheOffer unknown{std::string(40, 'a'), "Example", -1, {}};
  const CacheOffer weak{std::string(40, 'b'), "Example", 2, {}};
  CacheOffer healthy{std::string(40, 'c'), "Example", 20, {}};
  healthy.evidence.resolution = 2160;
  const CacheOffer dead{std::string(40, 'd'), "Example", 0, {}};
  const std::vector<CacheOffer> offers{unknown, weak, healthy, dead};
  auto best = ChooseCacheOffer(offers, title, preferences, {});
  ASSERT_TRUE(best);
  EXPECT_EQ(best->hash, healthy.hash);
  preferences.maxResolution = 1080;
  best = ChooseCacheOffer(offers, title, preferences, {});
  ASSERT_TRUE(best);
  EXPECT_EQ(best->hash, weak.hash);
  preferences.skipped.insert({Tier::Remote, weak.hash, "Example.mkv"});
  best = ChooseCacheOffer(offers, title, preferences, {});
  ASSERT_TRUE(best);
  EXPECT_EQ(best->hash, unknown.hash);
  EXPECT_FALSE(ChooseCacheOffer({dead}, title, preferences, {}));
}

TEST(TestAppliancePlayback, AutomaticBackupWindow)
{
  constexpr int64_t now = 1800000000;
  constexpr int64_t day = 24 * 60 * 60;
  constexpr int scheduled = 2 * 60 + 30;
  EXPECT_TRUE(BACKUP::Due(scheduled, now, now, false));
  EXPECT_TRUE(BACKUP::Due(scheduled, now, now - day, false));
  EXPECT_FALSE(BACKUP::Due(scheduled, now, now - day - 1, false));
  EXPECT_FALSE(BACKUP::Due(scheduled, now, 0, false));
  EXPECT_FALSE(BACKUP::Due(scheduled, now, now + 1, false));
  EXPECT_FALSE(BACKUP::Due(scheduled, now, now - 1, true));
  EXPECT_FALSE(BACKUP::Due(scheduled - 1, now, now, false));
  EXPECT_FALSE(BACKUP::Due(scheduled + 1, now, now, false));
}

TEST(TestAppliancePlayback, Pi3FiltersLocalNamesBeforeScoringOrRemembering)
{
  const Title title{"/test/anchor.mkv", "movie:tmdb:900000001", {}};
  DeviceCapabilities pi3;
  pi3.hardware = Hardware::Pi3;
  SelectionPreferences preferences;
  preferences.capabilityOverrides = {2160, std::nullopt, std::set<std::string>{"hdr10"}};
  CVariant entry;
  entry["local"] = CVariant(CVariant::VariantTypeArray);
  for (const auto* name : {"1080p.HEVC", "1080p.h.265", "x265", "av01", "AV1", "VP09", "vp9",
                           "H264.10-bit", "H264.Hi10P", "H264.[10bit]", "2160p", "4K", "UHD",
                           "H264.HDR", "HDR10+", "HLG", "DoVi", "DV", "Dolby.Vision",
                           "1080p60.AVC", "1080p.H264.30.5fps", "1080p.H264.59.94fps", "1080p.50.fps", "XviD",
                           "MPEG-2", "VC-1"})
    entry["local"].push_back(std::string("/test/Example.") + name + ".mkv");
  auto files = LocalFiles(entry, title);
  ASSERT_EQ(files.size(), entry["local"].size());
  for (const auto& file : files)
    EXPECT_FALSE(CompatibleSource(file, pi3.hardware)) << file.localPath;
  const auto remembered = StableFileKey(files.front().identity);
  for (const auto* name : {"Unknown", "1080p", "480p.x264", "720p60.AVC1", "1080p.29.97fps.H.264"})
    entry["local"].push_back(std::string("/test/Example.") + name + ".mkv");
  files = LocalFiles(entry, title);
  const TitleContext movie{title.key, 120min};
  for (const auto profile : {Profile::Balanced, Profile::HighQuality, Profile::DataSaver})
  {
    preferences.profile = profile;
    auto ranked = RankFiles(files, movie, preferences, pi3);
    PreferWorkingFile(ranked, remembered);
    ASSERT_EQ(ranked.size(), 5u);
    EXPECT_EQ(ranked[0].file.evidence.front().resolution, 1080u);
    EXPECT_EQ(ranked[1].file.evidence.front().resolution, 720u);
    EXPECT_EQ(ranked[2].file.evidence.front().resolution, 480u);
    EXPECT_TRUE(ranked[3].file.evidence.front().codec.empty());
    EXPECT_TRUE(ranked[4].file.evidence.front().codec.empty());
  }
}

TEST(TestAppliancePlayback, Pi3RemoteCacheAndLargeFiles)
{
  const TitleContext title{"episode:tmdb:900000002", 100min};
  DeviceCapabilities device;
  device.hardware = Hardware::Pi3;
  const auto bytes = FileSize::FromMemberBytes(CVariant{uint64_t{6'000'000'000}});
  auto file = Remote(title, 'a', bytes);
  auto incompatible = Remote(title, 'b', bytes);
  incompatible.evidence.front().codec = "hevc";
  incompatible.evidence.front().resolution = 2160;
  incompatible.evidence.front().hdr = "hdr10";
  auto unknown = Remote(title, 'c', bytes);
  unknown.evidence.front().codec.clear();
  auto local = unknown;
  local.identity = {Tier::Local, {}, "/test/unknown.mkv"};
  auto ranked = RankFiles({incompatible, file, unknown, local}, title, {}, device);
  ASSERT_EQ(ranked.size(), 3u);
  EXPECT_EQ(ranked[0].file.identity.tier, Tier::Local);
  EXPECT_EQ(ranked[1].file.identity.torrentHash, file.identity.torrentHash);
  ASSERT_TRUE(ranked[1].mbPerMinute);
  EXPECT_DOUBLE_EQ(*ranked[1].mbPerMinute, 60.0);
  SelectionPreferences preferences;
  preferences.maxStreamBytes = 5'000'000'000;
  EXPECT_TRUE(RankFiles({file}, title, preferences, device).empty());
  CacheOffer offer{std::string(40, 'a'), "Example", 20, incompatible.evidence.front()};
  EXPECT_FALSE(ChooseCacheOffer({offer}, title, {}, device));
  offer.evidence = file.evidence.front();
  EXPECT_TRUE(ChooseCacheOffer({offer}, title, {}, device));
  FileEvidence rate;
  rate.frameRate = 60;
  file.evidence.push_back(rate);
  EXPECT_TRUE(RankFiles({file}, title, {}, device).empty());
  device.hardware = Hardware::Pi5;
  EXPECT_EQ(RankFiles({file, incompatible}, title, {}, device).size(), 2u);
}

TEST(TestAppliancePlayback, Pi3ChecksTheOpenedStream)
{
  VideoStreamInfo video;
  video.valid = true;
  video.codecName = "h264";
  video.width = 1920;
  video.height = 1080;
  video.bitDepth = 8;
  video.frameRate = 30.0;
  EXPECT_TRUE(CompatibleVideo(video, Hardware::Pi3));
  video.frameRate = 30000.0 / 1001;
  EXPECT_TRUE(CompatibleVideo(video, Hardware::Pi3));
  video.frameRate = 60000.0 / 1001;
  EXPECT_FALSE(CompatibleVideo(video, Hardware::Pi3));
  video.height = 720;
  video.width = 1280;
  EXPECT_TRUE(CompatibleVideo(video, Hardware::Pi3));
  video.bitDepth = 10;
  EXPECT_FALSE(CompatibleVideo(video, Hardware::Pi3));
  video.bitDepth = 8;
  video.hdrType = StreamHdrType::HDR_TYPE_HLG;
  EXPECT_FALSE(CompatibleVideo(video, Hardware::Pi3));
  video.hdrType = StreamHdrType::HDR_TYPE_NONE;
  video.codecName = "hevc";
  EXPECT_FALSE(CompatibleVideo(video, Hardware::Pi3));
  video.width = 3840;
  video.height = 2160;
  EXPECT_TRUE(CompatibleVideo(video, Hardware::Pi5));
  EXPECT_TRUE(CompatibleVideo(video, Hardware::Desktop));
  video.codecName = "h264";
  video.frameRate = 24;
  EXPECT_FALSE(CompatibleVideo(video, Hardware::Pi3));
}
