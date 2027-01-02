/*
 *  Copyright (C) 2026 Team Kodi
 *  This file is part of Kodi - https://kodi.tv
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSES/README.md for more information.
 */

#pragma once

#include "ApplianceWatch.h"
#include "utils/Variant.h"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace KODI::APPLIANCE
{
// Supply only started titles. A series uses SummarizeWatchProgress(...).show,
// which may have zero fraction when the total episode count is unknown.
struct RecommendationSeed
{
  std::string type;
  int id{0};
  WatchProgress progress;
  std::vector<int> genres;
  bool eligible{true}; // Ineligible history still excludes already started titles from results.

  std::string Key() const;
};

std::vector<RecommendationSeed> SelectRecommendationSeeds(
    const std::vector<RecommendationSeed>& history, uint32_t randomSeed);

// Pages are first-page TMDb results arrays keyed by RecommendationSeed::Key().
// Return a mixed array with media_type on each row. Exclude the entire history,
// including titles outside this refresh's sample.
CVariant RankRecommendations(const std::vector<RecommendationSeed>& history,
                             const std::vector<RecommendationSeed>& selected,
                             const std::map<std::string, CVariant>& pages,
                             const std::string& releaseCutoff);
} // namespace KODI::APPLIANCE
