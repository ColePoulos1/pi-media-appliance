/*
 *  Copyright (C) 2026 Team Kodi
 *  This file is part of Kodi - https://kodi.tv
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSES/README.md for more information.
 */

#include "RecommendationRanking.h"

#include "AppliancePlayback.h"

#include <algorithm>
#include <cstddef>
#include <limits>
#include <random>
#include <set>
#include <tuple>
#include <utility>

namespace KODI::APPLIANCE
{
namespace
{
constexpr size_t MAX_SEEDS = 20;
constexpr unsigned int MAX_RESULTS = 100;

double Weight(const WatchProgress& progress, const CDateTime& latest)
{
  // Age relative to the newest activity keeps a cached sample reproducible.
  // Retain half the influence even for a long-ago favorite.
  const int days = progress.activity.IsValid() && latest > progress.activity
                       ? std::max(0, (latest - progress.activity).GetDays())
                       : 0;
  const double recency = progress.activity.IsValid() ? 0.5 + 0.5 / (1 + days / 30.0) : 0.5;
  const double fraction = std::clamp(progress.fraction, 0.0, 1.0);
  return recency * (progress.watched ? 1.25 : 0.03 + fraction * fraction);
}

struct Candidate
{
  CVariant row;
  double score{0};
  double strongest{0};
  size_t source{0};
  int genre{0};
};

CVariant Diversify(std::map<std::string, Candidate>& candidates)
{
  CVariant results(CVariant::VariantTypeArray);
  size_t lastSource = MAX_SEEDS;
  int lastGenre = 0;
  int sourceRun = 0;
  int genreRun = 0;
  while (!candidates.empty() && results.size() < MAX_RESULTS)
  {
    // Use the strongest contributor for diversity. Prefer a new source after
    // two posters, but don't drop results if only one source remains.
    auto best = candidates.end();
    std::pair<bool, double> bestRank{};
    for (auto it = candidates.begin(); it != candidates.end(); ++it)
    {
      const auto& item = it->second;
      const bool repeatGenre = genreRun >= 2 && lastGenre != 0 && lastGenre == item.genre;
      const std::pair rank{sourceRun < 2 || lastSource != item.source,
                           item.score * (repeatGenre ? 0.5 : 1.0)};
      if (best == candidates.end() || rank > bestRank)
      {
        best = it;
        bestRank = rank;
      }
    }
    auto& item = best->second;
    sourceRun = lastSource == item.source ? sourceRun + 1 : 1;
    genreRun = lastGenre == item.genre ? genreRun + 1 : 1;
    lastSource = item.source;
    lastGenre = item.genre;
    results.push_back(std::move(item.row));
    candidates.erase(best);
  }
  return results;
}
} // namespace

std::string RecommendationSeed::Key() const
{
  return type + ":tmdb:" + std::to_string(id);
}

std::vector<RecommendationSeed> SelectRecommendationSeeds(
    const std::vector<RecommendationSeed>& history, uint32_t randomSeed)
{
  std::vector<RecommendationSeed> pool;
  for (const auto& seed : history)
  {
    if (seed.eligible && seed.id > 0 && (seed.type == "movie" || seed.type == "tv"))
      pool.push_back(seed);
  }
  std::sort(pool.begin(), pool.end(), [](const auto& a, const auto& b)
  {
    if (a.progress.activity != b.progress.activity)
      return a.progress.activity > b.progress.activity;
    return std::tie(a.type, a.id) < std::tie(b.type, b.id);
  });
  std::set<std::string> seen;
  pool.erase(std::remove_if(pool.begin(), pool.end(),
                            [&](const auto& seed) { return !seen.insert(seed.Key()).second; }),
             pool.end());

  if (pool.size() <= MAX_SEEDS)
    return pool;

  std::mt19937 random(randomSeed);
  auto next = pool.begin() + 10;
  const auto completedEnd =
      std::partition(next, pool.end(), [](const auto& seed) { return seed.progress.watched; });
  std::shuffle(next, completedEnd, random);
  next += std::min<std::ptrdiff_t>(5, completedEnd - next);

  // Draw without replacement, filling any unused completion slots too.
  while (next != pool.begin() + MAX_SEEDS)
  {
    std::vector<double> weights;
    weights.reserve(pool.end() - next);
    for (auto it = next; it != pool.end(); ++it)
      weights.push_back(Weight(it->progress, pool.front().progress.activity));
    std::discrete_distribution<size_t> pick(weights.begin(), weights.end());
    std::iter_swap(next, next + pick(random));
    ++next;
  }
  // Keep both rows represented even when one kind dominates recent history.
  const auto otherKind = [&](const auto& seed) { return seed.type != pool.front().type; };
  if (std::none_of(pool.begin(), next, otherKind))
  {
    const auto other = std::find_if(next, pool.end(), otherKind);
    if (other != pool.end())
      std::iter_swap(next - 1, other);
  }
  pool.resize(MAX_SEEDS);
  return pool;
}

CVariant RankRecommendations(const std::vector<RecommendationSeed>& history,
                             const std::vector<RecommendationSeed>& selected,
                             const std::map<std::string, CVariant>& pages,
                             const std::string& releaseCutoff)
{
  std::set<std::string> excluded;
  CDateTime latest;
  for (const auto& seed : history)
  {
    excluded.insert(seed.Key());
    if (seed.eligible)
      latest = std::max(latest, seed.progress.activity);
  }
  std::map<int, double> affinity;
  double total = 0;
  for (const auto& seed : selected)
  {
    const double weight = Weight(seed.progress, latest);
    total += weight;
    for (int genre : seed.genres)
      affinity[genre] += weight;
  }

  std::map<std::string, Candidate> candidates;
  for (size_t i = 0; i < selected.size(); ++i)
  {
    const auto& seed = selected[i];
    const auto page = pages.find(seed.Key());
    if (!excluded.count(seed.Key()) || page == pages.end() || !page->second.isArray())
      continue;
    const double weight = Weight(seed.progress, latest);
    const auto& rows = page->second;
    std::set<std::string> seen;
    for (unsigned int pos = 0; pos < rows.size(); ++pos)
    {
      const auto& row = rows[pos];
      const auto id = row["id"].asInteger();
      const auto type = row["media_type"].asString(seed.type);
      const auto name = row[type == "movie" ? "title" : "name"].asString();
      if (type != seed.type || id <= 0 || id > std::numeric_limits<int>::max() ||
          name.empty() || name.size() > 255 || !IsHomeCatalogTitle(row, false) ||
          (type == "movie" && !ReleasedBy(row["release_date"].asString(), releaseCutoff)))
        continue;
      const auto key = type + ":tmdb:" + std::to_string(id);
      if (excluded.count(key) || !seen.insert(key).second)
        continue;

      // Each seed votes only once. Keep metadata bonuses modest compared with
      // independent support from another substantially watched title.
      const auto& genres = row["genre_ids"];
      double match = 0;
      for (auto it = genres.begin_array(); it != genres.end_array(); ++it)
        match = std::max(match, affinity[it->asInteger32()] / total);
      const double votes = std::max(0.0, row["vote_count"].asDouble());
      const double rating = std::clamp(row["vote_average"].asDouble(), 0.0, 10.0);
      const double confidence = rating / 10 * votes / (votes + 100);
      const double vote = weight * (1 + 0.15 / (1 + pos * 0.2) + 0.1 * match + 0.1 * confidence);
      auto& item = candidates[key];
      item.score += vote;
      if (vote > item.strongest)
      {
        item.strongest = vote;
        item.row = row;
        item.row["media_type"] = type;
        item.source = i;
        item.genre = genres[0].asInteger32();
      }
    }
  }
  return Diversify(candidates);
}
} // namespace KODI::APPLIANCE
