/*
 *  Copyright (C) 2026 Team Kodi
 *  This file is part of Kodi - https://kodi.tv
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSES/README.md for more information.
 */

#include "ServiceBroker.h"
#include "filesystem/SpecialProtocol.h"
#include "utils/JobManager.h"
#include "video/ApplianceState.h"
#include "video/RecommendationService.h"

#include <filesystem>
#include <set>
#include <thread>

#include <gtest/gtest.h>

using namespace KODI::APPLIANCE;
namespace
{
constexpr int64_t NOW = 1800000000;
constexpr int DAY = 86400;
const RecommendationSeed MOVIE{"movie", 1, {true, 1.0, {}}, {}};
const RecommendationSeed SERIES{"tv", 2, {false, 0.4, {}}, {}};

class TestRecommendationService : public testing::Test
{
protected:
  void SetUp() override
  {
    std::filesystem::remove_all(root);
    CServiceBroker::RegisterJobManager(std::make_shared<CJobManager>());
  }

  void TearDown() override
  {
    CServiceBroker::GetJobManager()->CancelJobs();
    CServiceBroker::UnregisterJobManager();
    std::filesystem::remove_all(root);
  }

  RecommendationService::Fetch Fetch()
  {
    return [this](const std::string& route, const std::atomic_bool&)
    {
      ++requests;
      if (offline)
        return RecommendationResponse{{}, retryAfter};
      const bool movie = route == "/movie/1/recommendations?page=1";
      EXPECT_TRUE(movie || route == "/tv/2/recommendations?page=1");
      CVariant title;
      title["id"] = 99;
      title[movie ? "title" : "name"] = "Example";
      title["original_language"] = "en";
      title["release_date"] = "2010-01-01";
      CVariant rows;
      rows.push_back(title);
      return RecommendationResponse{rows, 0};
    };
  }

  bool Run(RecommendationService& service, int64_t now)
  {
    for (int i = 0; i < 2000; ++i)
    {
      if (service.Poll(true, now))
        return true;
      if (State()["next"].asInteger() > now)
        return false;
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    ADD_FAILURE() << "Timed out waiting for recommendation worker";
    return false;
  }

  CVariant State() const { return ReadJson(root + "recommendations/state.json"); }
  const std::string root = CSpecialProtocol::TranslatePath("special://temp/recommendation-tests/");
  std::atomic_int requests{0};
  bool offline{false};
  int64_t retryAfter{0};
};
} // namespace

TEST_F(TestRecommendationService, FirstUseRestartCacheAndReset)
{
  {
    RecommendationService service(Fetch());
    service.SetHistory(root, {}, NOW);
    EXPECT_FALSE(service.Poll(true, NOW));
    service.SetHistory(root, {MOVIE, SERIES}, NOW);
    EXPECT_FALSE(service.Poll(false, NOW));
    EXPECT_EQ(requests, 0);
    EXPECT_FALSE(Run(service, NOW));
    EXPECT_EQ(requests, 1);
    EXPECT_EQ(State()["selected"].size(), 2u);
  }

  const auto next = State()["next"].asInteger();
  EXPECT_GE(next - NOW, 2);
  EXPECT_LE(next - NOW, 5);
  RecommendationService restarted(Fetch());
  restarted.SetHistory(root, {MOVIE, SERIES}, NOW + 1);
  ASSERT_TRUE(Run(restarted, next));
  EXPECT_EQ(requests, 2);
  ASSERT_EQ(restarted.Feed()["results"].size(), 2u);

  const auto refresh = State()["next"].asInteger();
  EXPECT_GE(refresh - next, DAY);
  EXPECT_LE(refresh - next, 30 * 3600);
  offline = true;
  RecommendationService cached(Fetch());
  cached.SetHistory(root, {MOVIE, SERIES}, refresh + 1);
  EXPECT_EQ(cached.Feed()["results"].size(), 2u);
  const auto stagger = State()["next"].asInteger();
  EXPECT_GE(stagger - refresh - 1, 300);
  EXPECT_LE(stagger - refresh - 1, 1800);
  EXPECT_TRUE(Run(cached, stagger));
  EXPECT_EQ(requests, 2);

  cached.SetHistory(root, {MOVIE, SERIES, {"tv", 99, {false, 0.01, {}}, {}}}, stagger);
  ASSERT_EQ(cached.Feed()["results"].size(), 1u);
  EXPECT_EQ(cached.Feed()["results"][0]["media_type"].asString(), "movie");
  EXPECT_FALSE(cached.Poll(true, stagger));
  EXPECT_EQ(requests, 2);
  cached.SetHistory(root, {}, stagger);
  EXPECT_EQ(cached.Feed()["results"].size(), 0u);
  EXPECT_FALSE(std::filesystem::exists(root + "recommendations"));
}

TEST_F(TestRecommendationService, FamilyAndKidsAreOptionalSeedsButAlwaysExcludedFromResults)
{
  auto family = MOVIE;
  family.genres = {16, 10751};
  auto kids = SERIES;
  kids.genres = {10762};
  RecommendationService service(Fetch());
  service.SetHistory(root, {family, kids}, NOW);
  EXPECT_FALSE(Run(service, NOW));
  ASSERT_TRUE(Run(service, NOW + 5));
  EXPECT_EQ(requests, 2);
  ASSERT_EQ(service.Feed()["results"].size(), 2u);

  service.SetHistory(root, {family, kids}, NOW + 10, true);
  EXPECT_TRUE(service.Feed().isNull());
  EXPECT_FALSE(std::filesystem::exists(root + "recommendations"));
  EXPECT_FALSE(service.Poll(true, NOW + 10));

  // Animation alone stays eligible. The returned movie is already watched.
  auto animated = MOVIE;
  animated.genres = {16};
  family.id = 99;
  service.SetHistory(root, {animated, family, kids}, NOW + 15, true);
  ASSERT_TRUE(Run(service, NOW + 15));
  EXPECT_EQ(requests, 3);
  ASSERT_EQ(State()["selected"].size(), 1u);
  EXPECT_EQ(State()["selected"][0].asString(), animated.Key());
  EXPECT_TRUE(service.Feed()["results"].empty());
}

TEST_F(TestRecommendationService, FamilyFilterInvalidatesSavedSampleAndReusesEligiblePages)
{
  auto kids = SERIES;
  kids.genres = {10762};
  RecommendationService service(Fetch());
  service.SetHistory(root, {MOVIE, kids}, NOW);
  EXPECT_FALSE(Run(service, NOW));
  ASSERT_TRUE(Run(service, NOW + 5));

  RecommendationService restarted(Fetch());
  restarted.SetHistory(root, {MOVIE, kids}, NOW + 10, true);
  EXPECT_TRUE(restarted.Feed()["results"].empty());
  EXPECT_FALSE(State()["cache"].isMember(kids.Key()));
  ASSERT_TRUE(Run(restarted, NOW + 10));
  EXPECT_EQ(requests, 2);
  ASSERT_EQ(restarted.Feed()["results"].size(), 1u);
  EXPECT_EQ(restarted.Feed()["results"][0]["media_type"].asString(), "movie");

  restarted.SetHistory(root, {MOVIE, kids}, NOW + 20, false);
  ASSERT_TRUE(Run(restarted, NOW + 20));
  EXPECT_EQ(requests, 3);
  EXPECT_EQ(restarted.Feed()["results"].size(), 2u);
}

TEST_F(TestRecommendationService, FirstWatchAndResetAreIndependentByKind)
{
  RecommendationService service(Fetch());
  service.SetHistory(root, {SERIES}, NOW);
  ASSERT_TRUE(Run(service, NOW));
  ASSERT_EQ(service.Feed()["results"].size(), 1u);
  EXPECT_EQ(service.Feed()["results"][0]["media_type"].asString(), "tv");

  service.SetHistory(root, {SERIES, MOVIE}, NOW + 10);
  ASSERT_TRUE(Run(service, NOW + 10));
  EXPECT_EQ(requests, 2);
  ASSERT_EQ(service.Feed()["results"].size(), 2u);

  RecommendationService restarted(Fetch());
  restarted.SetHistory(root, {MOVIE}, NOW + 20);
  ASSERT_EQ(restarted.Feed()["results"].size(), 1u);
  EXPECT_EQ(restarted.Feed()["results"][0]["media_type"].asString(), "movie");
  EXPECT_EQ(State()["cache"].size(), 1u);
  EXPECT_TRUE(State()["cache"].isMember(MOVIE.Key()));
  EXPECT_TRUE(Run(restarted, NOW + 20));
  EXPECT_EQ(requests, 2);

  restarted.SetHistory(root, {SERIES}, NOW + 30);
  EXPECT_TRUE(restarted.Feed()["results"].empty());
  EXPECT_TRUE(Run(restarted, NOW + 30));
  EXPECT_EQ(requests, 3);
}

TEST_F(TestRecommendationService, ResetOneKindDiscardsItsInFlightPage)
{
  std::promise<void> started;
  RecommendationService service([&](const std::string& route, const std::atomic_bool& cancelled)
  {
    started.set_value();
    while (!cancelled)
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    return Fetch()(route, cancelled);
  });
  service.SetHistory(root, {MOVIE, SERIES}, NOW);
  EXPECT_FALSE(service.Poll(true, NOW));
  ASSERT_EQ(started.get_future().wait_for(std::chrono::seconds(2)), std::future_status::ready);
  service.SetHistory(root, {SERIES}, NOW);
  EXPECT_FALSE(Run(service, NOW));
  EXPECT_TRUE(State()["cache"].empty());
  EXPECT_TRUE(State()["selected"].empty());
  EXPECT_TRUE(service.Feed()["results"].empty());
}

TEST_F(TestRecommendationService, ExpiryRateLimitAndOfflineRecovery)
{
  RecommendationService service(Fetch());
  service.SetHistory(root, {MOVIE}, NOW);
  ASSERT_TRUE(Run(service, NOW));
  offline = true;
  retryAfter = 7200;
  const auto expired = NOW + 7 * DAY;
  EXPECT_FALSE(Run(service, expired));
  ASSERT_EQ(requests, 2);
  EXPECT_EQ(service.Feed()["results"].size(), 1u);
  EXPECT_EQ(State()["next"].asInteger(), expired + 7200);
  RecommendationService restarted(Fetch());
  restarted.SetHistory(root, {MOVIE}, expired + 1);
  EXPECT_EQ(restarted.Feed()["results"].size(), 1u);
  EXPECT_FALSE(restarted.Poll(true, expired + 7199));
  retryAfter = 0;
  EXPECT_FALSE(Run(restarted, expired + 7200));
  const auto retry = State()["next"].asInteger();
  EXPECT_GE(retry - expired - 7200, 30);
  EXPECT_LE(retry - expired - 7200, 60);
  offline = false;
  EXPECT_TRUE(Run(restarted, retry));
  EXPECT_EQ(requests, 4);
}

TEST_F(TestRecommendationService, IndependentSchedules)
{
  std::set<int64_t> deadlines;
  std::set<int64_t> overdue;
  for (int device = 0; device < 100; ++device)
  {
    RecommendationService service(Fetch());
    service.SetHistory(root, {MOVIE}, NOW);
    ASSERT_TRUE(Run(service, NOW));
    const auto deadline = State()["next"].asInteger();
    deadlines.insert(deadline - NOW);
    RecommendationService reboot(Fetch());
    reboot.SetHistory(root, {MOVIE}, deadline);
    overdue.insert(State()["next"].asInteger() - deadline);
    reboot.SetHistory(root, {}, deadline);
  }
  EXPECT_EQ(requests, 100);
  EXPECT_GE(*deadlines.begin(), DAY);
  EXPECT_LE(*deadlines.rbegin(), 30 * 3600);
  EXPECT_GT(deadlines.size(), 80u);
  EXPECT_GE(*overdue.begin(), 300);
  EXPECT_LE(*overdue.rbegin(), 1800);
  EXPECT_GT(overdue.size(), 70u);
}

TEST_F(TestRecommendationService, InterruptedRequestKeepsServerDeadlineAndResetDiscardsLateWork)
{
  std::promise<void> started;
  RecommendationService service([&](const std::string&, const std::atomic_bool& cancelled)
  {
    started.set_value();
    while (!cancelled)
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    return RecommendationResponse{{}, 600};
  });
  service.SetHistory(root, {MOVIE}, NOW);
  EXPECT_FALSE(service.Poll(true, NOW));
  ASSERT_EQ(started.get_future().wait_for(std::chrono::seconds(2)), std::future_status::ready);
  service.Cancel();
  EXPECT_FALSE(Run(service, NOW));
  EXPECT_EQ(State()["next"].asInteger(), NOW + 600);
  started = std::promise<void>{};
  EXPECT_FALSE(service.Poll(true, NOW + 600));
  ASSERT_EQ(started.get_future().wait_for(std::chrono::seconds(2)), std::future_status::ready);
  service.SetHistory(root, {}, NOW + 601);
  EXPECT_FALSE(service.Poll(true, NOW + 602));
  EXPECT_FALSE(std::filesystem::exists(root + "recommendations"));
}
