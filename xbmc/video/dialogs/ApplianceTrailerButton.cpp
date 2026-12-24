/*
 *  Copyright (C) 2026 Team Kodi
 *  This file is part of Kodi - https://kodi.tv
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSES/README.md for more information.
 */

#include "ApplianceTrailerButton.h"

#include "FileItem.h"
#include "ServiceBroker.h"
#include "guilib/GUIComponent.h"
#include "guilib/GUIMessage.h"
#include "guilib/GUIWindow.h"
#include "guilib/GUIWindowManager.h"
#include "profiles/ProfileManager.h"
#include "settings/SettingsComponent.h"
#include "utils/JobManager.h"
#include "video/AppliancePlayback.h"

#include <charconv>
#include <iterator>
#include <string_view>
#include <utility>

namespace KODI::APPLIANCE
{
namespace
{
constexpr int TRAILERS_READY = GUI_MSG_USER + 58;

struct TrailerResult : public CGUIListItem
{
  std::shared_ptr<std::atomic_bool> cancelled;
  std::vector<std::string> candidates;
};

int MovieId(const Title& title)
{
  // GetTitle validates the anchor and produces movie:tmdb:<digits>.
  constexpr std::string_view prefix = "movie:tmdb:";
  if (title.key.compare(0, prefix.size(), prefix) != 0)
    return 0;
  const auto* first = title.key.data() + prefix.size();
  const auto* last = title.key.data() + title.key.size();
  int id{0};
  return std::from_chars(first, last, id).ec == std::errc{} ? id : 0;
}

int CurrentProfile()
{
  return CServiceBroker::GetSettingsComponent()->GetProfileManager()->GetCurrentProfileId();
}
} // namespace

void TrailerButton::Bind(CGUIWindow& window, const CFileItem* item, int season)
{
  // A Saved or watch state change can rebuild the same header while it has focus.
  if (item && m_cancelled && item->GetPath() == m_path && season == m_season)
    return;

  if (m_cancelled)
  {
    *m_cancelled = true;
    m_cancelled.reset();
  }
  m_candidates.clear();
  window.SetProperty("ApplianceTrailer", false);
  if (!item)
    return;

  m_path = item->GetPath();
  m_season = season;
  m_cancelled = std::make_shared<std::atomic_bool>(false);
  const auto publish = [cancelled = m_cancelled, profile = CurrentProfile(),
                        windowId = window.GetID()](std::vector<std::string> candidates, bool local)
  {
    if (*cancelled || candidates.empty())
      return;
    auto result = std::make_shared<TrailerResult>();
    result->cancelled = cancelled;
    result->candidates = std::move(candidates);
    CGUIMessage message(TRAILERS_READY, 0, 0, profile, local, result);
    CServiceBroker::GetGUI()->GetWindowManager().SendThreadMessage(message, windowId);
  };

  // A sleeping NAS and a slow catalog must not block one another.
  CServiceBroker::GetJobManager()->Submit(
      [target = *item, season, cancelled = m_cancelled, publish]
      {
        if (!*cancelled)
          publish(LocalTrailerPaths(target, season), true);
      },
      CJob::PRIORITY_NORMAL);

  const auto title = GetTitle(*item);
  const bool movie = !title.key.empty() && title.episode.empty();
  const int id = movie ? MovieId(title) : SeriesFavoriteId(m_path);
  if (id > 0)
    CServiceBroker::GetJobManager()->Submit(
        [id, movie, season, cancelled = m_cancelled, publish]
        {
          if (auto videos = QueryTrailers(id, movie, season, *cancelled))
            publish(std::move(*videos), false);
        },
        CJob::PRIORITY_NORMAL);
}

bool TrailerButton::OnMessage(CGUIWindow& window, const CGUIMessage& message)
{
  if (message.GetMessage() != TRAILERS_READY)
    return false;
  const auto result = std::static_pointer_cast<TrailerResult>(message.GetItem());
  if (result && result->cancelled == m_cancelled && message.GetParam1() == CurrentProfile())
  {
    const bool local = message.GetParam2() != 0;
    m_candidates.insert(local ? m_candidates.begin() : m_candidates.end(),
                        std::make_move_iterator(result->candidates.begin()),
                        std::make_move_iterator(result->candidates.end()));
    window.SetProperty("ApplianceTrailer", true);
  }
  return true;
}
} // namespace KODI::APPLIANCE
