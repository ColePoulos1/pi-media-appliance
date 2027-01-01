/*
 *  Copyright (C) 2026 Team Kodi
 *  This file is part of Kodi - https://kodi.tv
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSES/README.md for more information.
 */

#include "video/RecommendationRanking.h"

#include <algorithm>
#include <set>

#include <gtest/gtest.h>

using namespace KODI::APPLIANCE;

namespace
{
using History = std::vector<RecommendationSeed>;
using Pages = std::map<std::string, CVariant>;
constexpr char CUTOFF[] = "2026-12-01";

RecommendationSeed Movie(int id, double fraction = 1.0, int daysAgo = 0)
{
  const auto activity = CDateTime(2026, 12, 8, 12, 0, 0) - CDateTimeSpan(daysAgo, 0, 0, 0);
  return {"movie", id, {fraction == 1, fraction, activity}, {12}};
}

CVariant Result(int id, int genre = 18)
{
  CVariant row;
  row["id"] = id;
  row["title"] = "Film";
  row["name"] = "Series";
  row["original_language"] = "en";
  row["release_date"] = CUTOFF;
  row["genre_ids"].push_back(genre);
  return row;
}
} // namespace

TEST(TestRecommendationRanking, SampleRecentCompletedAndWeightedWithoutReplacement)
{
  History history;
  for (int id = 50; id > 0; --id)
    history.push_back(Movie(id, id % 2 == 0 ? 1 : 0.2, id));

  const auto selected = SelectRecommendationSeeds(history, 42);
  ASSERT_EQ(20u, selected.size());
  std::reverse(history.begin(), history.end());
  const auto again = SelectRecommendationSeeds(history, 42);
  ASSERT_EQ(selected.size(), again.size());
  std::set<std::string> keys;
  for (size_t i = 0; i < selected.size(); ++i)
  {
    EXPECT_EQ(selected[i].Key(), again[i].Key());
    EXPECT_TRUE(keys.insert(selected[i].Key()).second);
    if (i < 10)
    {
      EXPECT_EQ(i + 1, selected[i].id);
    }
    else if (i < 15)
    {
      EXPECT_TRUE(selected[i].progress.watched);
    }
  }

  // With no completions all ten remaining slots should be filled by weighted draws.
  for (auto& seed : history)
    seed.progress = Movie(seed.id, seed.id <= 30 ? 0.9 : 0.01, seed.id).progress;
  int substantial = 0;
  for (unsigned int random = 0; random < 100; ++random)
  {
    const auto sample = SelectRecommendationSeeds(history, random);
    ASSERT_EQ(20u, sample.size());
    substantial += std::count_if(sample.begin() + 10, sample.end(),
                                 [](const auto& seed) { return seed.progress.fraction > 0.5; });
  }
  EXPECT_GT(substantial, 850);
}

TEST(TestRecommendationRanking, KeepAnOlderShowInMovieHeavyHistory)
{
  History history;
  for (int id = 1; id <= 40; ++id)
    history.push_back(Movie(id));
  const RecommendationSeed show{"tv", 1, Movie(1, 0.01, 365).progress, {}};
  history.push_back(show);
  const auto selected = SelectRecommendationSeeds(history, 42);
  ASSERT_EQ(20u, selected.size());
  EXPECT_TRUE(std::any_of(selected.begin(), selected.end(),
                          [&](const auto& seed) { return seed.Key() == show.Key(); }));
}

TEST(TestRecommendationRanking, SeriesCountsOnceAndSameIdMovieRemainsDistinct)
{
  EpisodeProgress episodes;
  episodes[1][1] = Movie(1, 1, 4).progress;
  episodes[1][2] = Movie(2, 0.5, 1).progress;
  CVariant catalog;
  catalog["number_of_seasons"] = 1;
  catalog["number_of_episodes"] = 3;
  CVariant season;
  season["season_number"] = 1;
  season["episode_count"] = 3;
  catalog["seasons"].push_back(season);
  const RecommendationSeed show{"tv", 7, SummarizeWatchProgress(episodes, catalog).show, {}};
  const History history{Movie(7, 1, 2), show, show, Movie(0), {"episode", 10, {}, {}}};
  const auto selected = SelectRecommendationSeeds(history, 0);
  ASSERT_EQ(2u, selected.size());
  EXPECT_EQ("tv:tmdb:7", selected.front().Key());
  EXPECT_DOUBLE_EQ(0.5, selected.front().progress.fraction);
  EXPECT_EQ("movie:tmdb:7", selected.back().Key());
  Pages pages;
  for (const auto& seed : selected)
  {
    pages[seed.Key()].push_back(Result(7));
    pages[seed.Key()].push_back(Result(8));
  }
  const auto rows = RankRecommendations(history, selected, pages, CUTOFF);
  ASSERT_EQ(2u, rows.size());
  EXPECT_NE(rows[0]["media_type"], rows[1]["media_type"]);
  EXPECT_EQ(8, rows[0]["id"].asInteger());
  EXPECT_EQ(8, rows[1]["id"].asInteger());
}

TEST(TestRecommendationRanking, FullHistoryExclusionsAndGeneratedRowRestrictions)
{
  const History selected{Movie(1)};
  History history{Movie(1), Movie(2, 0.1)};
  Pages pages;
  auto& page = pages[selected.front().Key()];
  page.push_back(Result(2));
  auto row = Result(3);
  row["release_date"] = "2026-12-02";
  page.push_back(row);
  row["release_date"] = "";
  page.push_back(row);
  row = Result(4);
  row["original_language"] = "es";
  page.push_back(row);
  row = Result(5);
  row["media_type"] = "person";
  page.push_back(row);
  page.push_back(Result(6));
  auto results = RankRecommendations(history, selected, pages, CUTOFF);
  ASSERT_EQ(1u, results.size());
  EXPECT_EQ(6, results[0]["id"].asInteger());
  history.push_back(Movie(6, 0.01));
  EXPECT_TRUE(RankRecommendations(history, selected, pages, CUTOFF).empty());
  EXPECT_TRUE(RankRecommendations({}, selected, pages, CUTOFF).empty());
  EXPECT_TRUE(SelectRecommendationSeeds({}, 0).empty());
}

TEST(TestRecommendationRanking, IndependentVotesProgressRecencyAndStability)
{
  const History selected{Movie(1), Movie(2), Movie(3, 0.9), Movie(4, 0.01), Movie(5, 1, 365)};
  Pages pages;
  for (const auto& seed : selected)
    pages[seed.Key()].push_back(Result(seed.id + 10));
  pages[selected[0].Key()].push_back(Result(11));
  pages[selected[0].Key()].push_back(Result(20));
  pages[selected[1].Key()].push_back(Result(20));
  const auto rows = RankRecommendations(selected, selected, pages, CUTOFF);
  ASSERT_EQ(6u, rows.size());
  EXPECT_EQ(20, rows[0]["id"].asInteger());
  EXPECT_EQ(13, rows[3]["id"].asInteger());
  EXPECT_EQ(15, rows[4]["id"].asInteger());
  EXPECT_EQ(14, rows[5]["id"].asInteger());
  EXPECT_EQ(rows, RankRecommendations(selected, selected, pages, CUTOFF));
}

TEST(TestRecommendationRanking, GenreAndRatingConfidenceBreakCloseTies)
{
  const History selected{Movie(1)};
  Pages pages;
  auto& page = pages[selected.front().Key()];
  auto row = Result(10);
  row["vote_average"] = 10.0;
  row["vote_count"] = 1;
  page.push_back(row);
  page.push_back(Result(11, 12));
  row = Result(12, 12);
  row["vote_average"] = 8.0;
  row["vote_count"] = 2000;
  page.push_back(row);
  const auto rows = RankRecommendations(selected, selected, pages, CUTOFF);
  ASSERT_EQ(3u, rows.size());
  EXPECT_EQ(12, rows[0]["id"].asInteger());
  EXPECT_EQ(11, rows[1]["id"].asInteger());
}

TEST(TestRecommendationRanking, DiversifySourcesAndGenresAndLimitGrid)
{
  History selected{Movie(1)};
  Pages pages;
  auto& page = pages[selected.front().Key()];
  for (int id = 10; id < 14; ++id)
    page.push_back(Result(id));
  page.push_back(Result(14, 35));
  auto rows = RankRecommendations(selected, selected, pages, CUTOFF);
  ASSERT_EQ(5u, rows.size());
  EXPECT_EQ(14, rows[2]["id"].asInteger());

  for (int id = 2; id <= 7; ++id)
  {
    selected.push_back(Movie(id, 0.1));
    for (int i = 0; i < 20; ++i)
      pages[selected.back().Key()].push_back(Result(id * 100 + i));
  }
  rows = RankRecommendations(selected, selected, pages, CUTOFF);
  ASSERT_EQ(100u, rows.size());
  EXPECT_GE(rows[2]["id"].asInteger(), 200);
}
