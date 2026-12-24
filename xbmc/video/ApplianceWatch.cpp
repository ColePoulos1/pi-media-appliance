/*
 *  Copyright (C) 2026 Team Kodi
 *  This file is part of Kodi - https://kodi.tv
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSES/README.md for more information.
 */

#include "ApplianceWatch.h"

#include "FileItem.h"
#include "GUIUserMessages.h"
#include "ServiceBroker.h"
#include "Util.h"
#include "application/Application.h"
#include "dialogs/GUIDialogBusy.h"
#include "dialogs/GUIDialogOK.h"
#include "filesystem/SpecialProtocol.h"
#include "guilib/GUIComponent.h"
#include "guilib/GUIMessage.h"
#include "guilib/GUIWindowManager.h"
#include "profiles/ProfileManager.h"
#include "settings/SettingsComponent.h"
#include "threads/IRunnable.h"
#include "utils/StringUtils.h"
#include "utils/URIUtils.h"
#include "video/AppliancePlayback.h"
#include "video/VideoDatabase.h"
#include "video/VideoInfoTag.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <functional>
#include <set>
#include <vector>

namespace KODI::APPLIANCE
{
namespace
{
bool Started(const WatchProgress& progress)
{
  return progress.watched || progress.fraction > 0;
}

int CatalogNumber(const CVariant& value, int maximum)
{
  if (!value.isInteger() && !value.isUnsignedInteger())
    return -1;
  const auto number = value.asInteger(-1);
  return number >= 0 && number <= maximum ? static_cast<int>(number) : -1;
}

struct CatalogCounts
{
  std::map<int, int> seasons;
  bool complete{false};
};

CatalogCounts ReadCounts(const CVariant& catalog)
{
  CatalogCounts counts;
  const auto& seasons = catalog["seasons"];
  if (!seasons.isArray())
    return counts;

  bool valid = true;
  int regularSeasons = 0;
  int regularEpisodes = 0;
  std::set<int> seen;
  for (auto it = seasons.begin_array(); it != seasons.end_array(); ++it)
  {
    const int season = CatalogNumber((*it)["season_number"], 99);
    const int count = CatalogNumber((*it)["episode_count"], 999);
    if (season < 0 || !seen.insert(season).second || count < 0)
    {
      counts.seasons.erase(season);
      valid = false;
      continue;
    }
    counts.seasons.emplace(season, count);
    if (season > 0)
    {
      ++regularSeasons;
      regularEpisodes += count;
    }
  }
  counts.complete = valid && !counts.seasons.empty() &&
                    regularSeasons == CatalogNumber(catalog["number_of_seasons"], 99) &&
                    regularEpisodes == CatalogNumber(catalog["number_of_episodes"], 99 * 999);
  return counts;
}

int ApplianceShowId(const CVideoInfoTag& tag)
{
  const auto path = CSpecialProtocol::TranslatePath(tag.m_strPath);
  const auto library = CSpecialProtocol::TranslatePath("special://profile/appliance/library/");
  if (!URIUtils::PathHasParent(path, library))
    return 0;
  const auto id = tag.GetUniqueID("tmdb");
  return StringUtils::IsNaturalNumber(id) && id.size() <= 9 ? std::stoi(id) : 0;
}

bool ReadGroupEpisodes(CVideoDatabase& database, WatchScope scope, CFileItemList& episodes)
{
  CFileItemList shows;
  if (!database.GetTvShowsNav("videodb://tvshows/titles/", shows))
    return false;

  for (const auto& show : shows)
  {
    const auto* tag = show->GetVideoInfoTag();
    if (ApplianceShowId(*tag) != scope.showId)
      continue;
    CDatabase::Filter filter(database.PrepareSQL("idShow=%i", tag->m_iDbId));
    if (scope.season >= 0)
      filter.AppendWhere(database.PrepareSQL("c%02d=%i", VIDEODB_ID_EPISODE_SEASON, scope.season));
    if (!database.GetEpisodesByWhere("videodb://tvshows/titles/-1/-1/", filter, episodes))
      return false;
  }
  return true;
}

bool ReadSeasonEpisodes(const CVariant& season,
                        int number,
                        int count,
                        std::vector<CVariant>& episodes)
{
  const auto& rows = season["episodes"];
  if (season["season_number"].asInteger(-1) != number || !rows.isArray() ||
      rows.size() != static_cast<unsigned int>(count))
    return false;

  std::set<int> numbers;
  std::vector<CVariant> validated;
  for (auto it = rows.begin_array(); it != rows.end_array(); ++it)
  {
    const int episode = CatalogNumber((*it)["episode_number"], 999);
    const auto name = (*it)["name"].asString();
    if (CatalogNumber((*it)["id"], 999999999) <= 0 ||
        CatalogNumber((*it)["season_number"], 99) != number || episode <= 0 ||
        !numbers.insert(episode).second || name.empty() || name.size() > 255)
      return false;
    validated.push_back(*it);
    validated.back()["season_poster_path"] = season["poster_path"];
  }
  episodes.insert(episodes.end(), validated.begin(), validated.end());
  return true;
}

class WatchTask : public IRunnable
{
public:
  explicit WatchTask(std::function<void(const std::atomic_bool&)> work) : m_work(std::move(work)) {}
  void Run() override { m_work(m_cancelled); }
  void Cancel() override { m_cancelled = true; }

private:
  std::function<void(const std::atomic_bool&)> m_work;
  std::atomic_bool m_cancelled{false};
};

bool PrepareGroup(WatchScope scope,
                  const std::atomic_bool& cancelled,
                  CVariant& series,
                  std::vector<CVariant>& episodes)
{
  bool refreshed;
  series = QuerySeries(scope.showId, -1, cancelled, &refreshed);
  const auto counts = ReadCounts(series);
  if (scope.season < 0 ? !counts.complete : !counts.seasons.count(scope.season))
    return false;

  for (const auto& [season, count] : counts.seasons)
  {
    if (!count || (scope.season >= 0 && season != scope.season))
      continue;

    bool seasonRefreshed = false;
    const CVariant details = refreshed
                                 ? QuerySeries(scope.showId, season, cancelled, &seasonRefreshed)
                                 : CachedSeries(scope.showId, season);
    // A stale season can have the right size but different episode IDs.
    if (cancelled || (refreshed && !seasonRefreshed) ||
        !ReadSeasonEpisodes(details, season, count, episodes))
      return false;
  }
  std::set<int> ids;
  for (const auto& episode : episodes)
  {
    if (!ids.insert(episode["id"].asInteger()).second)
      return false;
  }
  return !episodes.empty();
}

bool ApplyChange(const CFileItem& item,
                 WatchScope scope,
                 bool watched,
                 const CVariant& series,
                 const std::vector<CVariant>& episodes,
                 std::set<std::string>& keys)
{
  CVideoDatabase database;
  if (!database.Open())
    return false;

  if (scope.showId == 0)
  {
    const auto title = GetTitle(item);
    if (!title.key.empty())
      keys.insert(title.key);
    return database.SetApplianceWatched(item, watched);
  }

  std::set<int> files;
  CFileItemList indexed;
  if (!ReadGroupEpisodes(database, scope, indexed))
    return false;

  for (const auto& episode : indexed)
  {
    const auto title = GetTitle(*episode);
    if (!title.episode.empty())
      keys.insert(title.key);
  }

  std::set<std::string> inventory;
  std::vector<CVariant> missing;
  for (const auto& episode : episodes)
  {
    const auto key = "episode:tmdb:" + episode["id"].asString();
    inventory.insert(key);
    if (!keys.count(key))
      missing.push_back(episode);
  }
  if (!missing.empty())
  {
    // Prepare all anchors before modifying watch state. Even if anchor creation
    // fails, the previous play counts and bookmarks all survive.
    if (!SaveCatalogEpisodes(missing, series))
      return false;
    indexed.Clear();
    if (!ReadGroupEpisodes(database, scope, indexed))
      return false;
  }

  keys.clear();
  for (const auto& episode : indexed)
  {
    const auto title = GetTitle(*episode);
    // Reset includes old anchors. Mark only the validated inventory.
    if (title.episode.empty() || (watched && !inventory.count(title.key)))
      continue;
    if (episode->GetVideoInfoTag()->m_iFileId < 0)
      return false;
    files.insert(episode->GetVideoInfoTag()->m_iFileId);
    keys.insert(title.key);
  }
  for (const auto& episode : episodes)
  {
    if (!keys.count("episode:tmdb:" + episode["id"].asString()))
      return false;
  }
  return database.SetApplianceWatched(files, watched);
}
} // namespace

WatchProgress GetWatchProgress(const CVideoInfoTag& tag)
{
  const auto& resume = tag.GetResumePoint();
  if (resume.IsPartWay() && std::isfinite(resume.timeInSeconds) &&
      std::isfinite(resume.totalTimeInSeconds) && resume.totalTimeInSeconds > 0)
    return {false, std::clamp(resume.timeInSeconds / resume.totalTimeInSeconds, 0.0, 1.0),
            tag.m_lastPlayed};
  if (tag.GetPlayCount() > 0)
    return {true, 1.0, tag.m_lastPlayed};
  return {};
}

SeriesProgress SummarizeWatchProgress(const EpisodeProgress& episodes, const CVariant& catalog)
{
  SeriesProgress result;
  const auto counts = ReadCounts(catalog);
  int total = 0;
  double watched = 0;
  bool knownTotal = counts.complete;
  bool complete = counts.complete;
  bool started = false;
  CDateTime episodeActivity, seasonActivity;
  int pendingSeason = -1;
  for (const auto& [season, items] : episodes)
  {
    WatchProgress group;
    double progress = 0;
    bool finished = true;
    for (const auto& [number, episode] : items)
    {
      if (!Started(episode))
      {
        finished = false;
        continue;
      }
      started = true;
      group.activity = std::max(group.activity, episode.activity);
      progress += episode.fraction;
      finished &= episode.watched;
      if (!episode.watched &&
          (result.episode < 0 || episode.activity > episodeActivity))
      {
        result.season = season;
        result.episode = number;
        episodeActivity = episode.activity;
      }
    }
    const auto expected = counts.seasons.find(season);
    const int count = expected != counts.seasons.end() ? expected->second : 0;
    const int indexed = static_cast<int>(items.size());
    group.watched = count > 0 && indexed == count && finished;
    const bool knownCount = count > 0 && indexed <= count;
    knownTotal &= knownCount;
    if (knownCount)
      group.fraction = progress / count;
    if (progress > 0 && !group.watched && (!finished || indexed < count) &&
        (pendingSeason < 0 || group.activity > seasonActivity))
    {
      pendingSeason = season;
      seasonActivity = group.activity;
    }
    result.seasons.emplace(season, group);
    result.show.activity = std::max(result.show.activity, group.activity);
    total += count;
    watched += progress;
    complete &= group.watched;
  }
  for (const auto& [season, count] : counts.seasons)
  {
    if (!episodes.count(season) && count > 0)
    {
      total += count;
      complete = false;
    }
  }
  result.show.watched = complete && started;
  if (knownTotal && total > 0)
    result.show.fraction = watched / total;
  if (result.episode >= 0)
    result.card = SeriesProgress::Card::Episode;
  else if (pendingSeason >= 0)
  {
    result.season = pendingSeason;
    result.card = SeriesProgress::Card::Season;
  }
  else if (started && !result.show.watched)
    result.card = SeriesProgress::Card::Show;
  return result;
}

void SetWatchProperties(CFileItem& item, const WatchProgress& progress)
{
  item.SetProperty("ApplianceWatched", progress.watched);
  item.SetProperty("ApplianceProgress",
                   !progress.watched && progress.fraction > 0
                       ? std::clamp(static_cast<int>(std::lround(progress.fraction * 100)), 1, 99)
                       : 0);
}

std::optional<WatchScope> GetWatchScope(const CFileItem& item)
{
  const int showId = item.GetProperty("ApplianceWatchShow").asInteger(SeriesFavoriteId(item.GetPath()));
  if (showId > 0)
    return WatchScope{showId, static_cast<int>(item.GetProperty("ApplianceWatchSeason").asInteger(-1))};

  if (!GetTitle(item).key.empty() ||
      (!item.m_bIsFolder && item.GetProperty("ApplianceDownloaded").asBoolean()))
    return WatchScope{};

  if (!item.HasVideoInfoTag())
    return {};
  const auto* tag = item.GetVideoInfoTag();
  if (tag->m_type == MediaTypeTvShow && ApplianceShowId(*tag) > 0)
    return WatchScope{ApplianceShowId(*tag)};
  if (tag->m_type == MediaTypeSeason && tag->m_iSeason >= 0)
  {
    CVideoDatabase database;
    CVideoInfoTag show;
    if (database.Open() && database.GetTvShowInfo("", show, tag->m_iIdShow) &&
        ApplianceShowId(show) > 0)
      return WatchScope{ApplianceShowId(show), tag->m_iSeason};
  }
  return {};
}

bool GetGroupEpisodes(WatchScope scope, CFileItemList& episodes)
{
  CVideoDatabase database;
  return scope.showId > 0 && database.Open() && ReadGroupEpisodes(database, scope, episodes);
}

WatchProgress GetGroupWatchProgress(WatchScope scope, bool* downloaded)
{
  if (downloaded)
    *downloaded = false;
  CFileItemList items;
  if (!GetGroupEpisodes(scope, items))
    return {};
  EpisodeProgress episodes;
  for (const auto& item : items)
  {
    const auto title = GetTitle(*item);
    if (title.episode.empty())
      continue;
    if (downloaded && !*downloaded)
      *downloaded = HasDownloadedCopy(title);
    const auto* tag = item->GetVideoInfoTag();
    episodes[tag->m_iSeason].try_emplace(tag->m_iEpisode, GetWatchProgress(*tag));
  }
  const auto progress = SummarizeWatchProgress(episodes, CachedSeries(scope.showId));
  if (scope.season < 0)
    return progress.show;
  const auto found = progress.seasons.find(scope.season);
  return found != progress.seasons.end() ? found->second : WatchProgress{};
}

bool ChangeWatched(const CFileItem& item, WatchScope scope, bool watched)
{
  const auto profiles = CServiceBroker::GetSettingsComponent()->GetProfileManager();
  const int profile = profiles->GetCurrentProfileId();
  CVariant series;
  std::vector<CVariant> episodes;
  if (scope.showId > 0 && watched)
  {
    bool ready = false;
    WatchTask prepare([&](const std::atomic_bool& cancelled)
                      { ready = PrepareGroup(scope, cancelled, series, episodes); });
    if (!CGUIDialogBusy::Wait(&prepare, 150, true))
      return false;
    if (!ready)
    {
      CGUIDialogOK::ShowAndGetInput(CVariant{16103}, CVariant{42181});
      return false;
    }
  }

  bool changed = false;
  std::set<std::string> keys;
  if (profiles->GetCurrentProfileId() == profile && profiles->GetCurrentProfile().canWriteDatabases())
  {
    WatchTask apply([&](const std::atomic_bool&)
                    { changed = ApplyChange(item, scope, watched, series, episodes, keys); });
    CGUIDialogBusy::Wait(&apply, 150, false);
  }
  if (!changed)
  {
    CGUIDialogOK::ShowAndGetInput(CVariant{watched ? 16103 : 42180}, CVariant{42182});
    return false;
  }
  g_application.ClearApplianceStops(profile, keys);
  CUtil::DeleteVideoDatabaseDirectoryCache();
  CGUIMessage update(GUI_MSG_NOTIFY_ALL, 0, 0, GUI_MSG_UPDATE);
  CServiceBroker::GetGUI()->GetWindowManager().SendThreadMessage(update);
  return true;
}
} // namespace KODI::APPLIANCE
