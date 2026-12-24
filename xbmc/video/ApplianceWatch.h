/*
 *  Copyright (C) 2026 Team Kodi
 *  This file is part of Kodi - https://kodi.tv
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSES/README.md for more information.
 */

#pragma once

#include "XBDateTime.h"

#include <map>
#include <optional>
#include <utility>

class CFileItem;
class CFileItemList;
class CVideoInfoTag;
class CVariant;

namespace KODI::APPLIANCE
{
struct WatchProgress
{
  bool watched{false};
  double fraction{0.0};
  CDateTime activity;
};

using EpisodeProgress = std::map<int, std::map<int, WatchProgress>>;

struct SeriesProgress
{
  WatchProgress show;
  std::map<int, WatchProgress> seasons;
  enum class Card
  {
    None,
    Episode,
    Season,
    Show,
  } card{Card::None};
  int season{-1};
  int episode{-1};
};

WatchProgress GetWatchProgress(const CVideoInfoTag& tag);
SeriesProgress SummarizeWatchProgress(const EpisodeProgress& episodes, const CVariant& catalog);
void SetWatchProperties(CFileItem& item, const WatchProgress& progress);

struct WatchScope
{
  int showId{0}; // TMDb show ID for a group, or zero for a movie or episode.
  int season{-1};
};

// A scope for an appliance library item or an unmatched file shown by the appliance.
std::optional<WatchScope> GetWatchScope(const CFileItem& item);
bool GetGroupEpisodes(WatchScope scope, CFileItemList& episodes);
WatchProgress GetGroupWatchProgress(WatchScope scope, bool* downloaded = nullptr);
bool ChangeWatched(const CFileItem& item, WatchScope scope, bool watched);
} // namespace KODI::APPLIANCE
