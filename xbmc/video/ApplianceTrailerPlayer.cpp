/*
 *  Copyright (C) 2026 Team Kodi
 *  This file is part of Kodi - https://kodi.tv
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSES/README.md for more information.
 */

#include "ApplianceTrailerPlayer.h"

#include "AppliancePlayback.h"
#include "ApplianceTrailerResolver.h"
#include "FileItem.h"
#include "GUIUserMessages.h"
#include "ServiceBroker.h"
#include "VideoInfoTag.h"
#include "application/Application.h"
#include "application/ApplicationPlayer.h"
#include "dialogs/GUIDialogKaiToast.h"
#include "dialogs/GUIDialogProgress.h"
#include "guilib/GUIComponent.h"
#include "guilib/GUIMessage.h"
#include "guilib/GUIWindowManager.h"
#include "guilib/LocalizeStrings.h"
#include "media/MediaType.h"
#include "utils/JobManager.h"
#include "utils/Mime.h"
#include "utils/URIUtils.h"

#include <utility>

using namespace std::chrono_literals;

namespace KODI::APPLIANCE
{
struct TrailerPlayback
{
  std::vector<std::string> candidates;
  std::function<void()> onFinished;
  size_t next{0};
  std::shared_ptr<std::atomic_bool> cancel;
  PlaybackClock::time_point started{PlaybackClock::now()};
  PlaybackClock::time_point deadline;
  enum class Phase
  {
    Resolving,
    Opening,
    Playing,
    Returning
  } phase{Phase::Resolving};

  bool HasSource() const { return phase == Phase::Opening || phase == Phase::Playing; }
  bool ended{false};
  CGUIDialogProgress* progress{nullptr};

  void HideProgress()
  {
    if (auto* dialog = std::exchange(progress, nullptr))
      dialog->Close(true);
  }
};

void PlayTrailer(std::vector<std::string> candidates, std::function<void()> onFinished)
{
  auto trailer = std::make_shared<TrailerPlayback>();
  trailer->candidates = std::move(candidates);
  trailer->onFinished = std::move(onFinished);
  g_application.StartTrailer(std::move(trailer));
}
} // namespace KODI::APPLIANCE

using TrailerPhase = KODI::APPLIANCE::TrailerPlayback::Phase;

void CApplication::StartTrailer(std::shared_ptr<KODI::APPLIANCE::TrailerPlayback> trailer)
{
  if (m_trailer || m_appliancePlayback || GetComponent<CApplicationPlayer>()->IsPlaying())
    StopPlaying();

  m_trailer = std::move(trailer);
  TryTrailer();
}

void CApplication::TryTrailer()
{
  using namespace KODI::APPLIANCE;
  const auto attempt = m_trailer;
  if (attempt->cancel)
    *attempt->cancel = true;
  if (attempt->HasSource())
  {
    attempt->phase = TrailerPhase::Resolving;
    CloseApplianceSource();
    ResetCurrentItem();
    PlaybackCleanup();
  }

  if (attempt->next >= attempt->candidates.size() || attempt->next >= 3 ||
      PlaybackClock::now() >= attempt->started + 30s)
  {
    FinishTrailer(true, true);
    return;
  }

  const auto token = m_applianceSourceToken = ++m_applianceSerial;
  attempt->deadline = PlaybackClock::now() + 10s;
  attempt->cancel = std::make_shared<std::atomic_bool>(false);
  CServiceBroker::GetJobManager()->Submit(
      [candidate = attempt->candidates[attempt->next++], token, cancel = attempt->cancel] {
        const auto streams = ResolveTrailer(candidate, *cancel);
        if (*cancel)
          return;
        CGUIMessage ready(GUI_MSG_APPLIANCE_TRAILER_READY, 0, 0, token);
        ready.SetStringParams({streams.video, streams.audio});
        CServiceBroker::GetGUI()->GetWindowManager().SendThreadMessage(ready);
      });
}

void CApplication::CheckTrailer()
{
  using namespace KODI::APPLIANCE;
  const auto attempt = m_trailer;
  if (attempt->phase == TrailerPhase::Playing || attempt->phase == TrailerPhase::Returning)
    return;
  if (attempt->progress && attempt->progress->IsCanceled())
  {
    FinishTrailer(false, true);
    return;
  }
  const auto now = PlaybackClock::now();
  if (now >= attempt->deadline || now >= attempt->started + 30s)
  {
    TryTrailer();
    return;
  }
  if (!attempt->progress && now >= attempt->started + 300ms)
  {
    auto* dialog = CServiceBroker::GetGUI()->GetWindowManager().GetWindow<CGUIDialogProgress>(
        WINDOW_DIALOG_PROGRESS);
    if (dialog && !dialog->IsDialogRunning())
    {
      attempt->progress = dialog;
      dialog->SetHeading(CVariant{20410});
      dialog->SetText(CVariant{20186});
      dialog->Open();
      dialog->ShowProgressBar(false);
    }
  }
}

void CApplication::FinishTrailer(bool unavailable, bool restore)
{
  const auto attempt = m_trailer;
  if (attempt->phase == TrailerPhase::Returning)
  {
    if (!restore)
      m_trailer.reset();
    return;
  }

  const bool hasSource = attempt->HasSource();
  attempt->phase = TrailerPhase::Returning;
  attempt->HideProgress();
  if (attempt->cancel)
    *attempt->cancel = true;
  m_applianceSourceToken = 0;
  if (hasSource)
  {
    CloseApplianceSource();
    // Run normal GUI cleanup without advancing or resetting the viewer's playlist.
    CGUIMessage stopped(attempt->ended ? GUI_MSG_PLAYBACK_ENDED : GUI_MSG_PLAYBACK_STOPPED, 0, 0);
    OnMessage(stopped);
  }
  if (unavailable)
    CGUIDialogKaiToast::QueueNotification(CGUIDialogKaiToast::Info, g_localizeStrings.Get(20410),
                                          g_localizeStrings.Get(42253));

  if (!restore || !attempt->onFinished || m_bStop)
  {
    m_trailer.reset();
    return;
  }
  // Fullscreen deinit may still own the window stack. Restore details on the next dispatch.
  CGUIMessage done(GUI_MSG_APPLIANCE_TRAILER_RETURN, 0, 0, ++m_applianceSerial);
  CServiceBroker::GetGUI()->GetWindowManager().SendThreadMessage(done);
}

bool CApplication::HandleTrailerMessage(CGUIMessage& message)
{
  using namespace KODI::APPLIANCE;
  const auto attempt = m_trailer;
  const auto token = message.GetParam1AsI64();
  if (message.GetMessage() == GUI_MSG_APPLIANCE_TRAILER_RETURN)
  {
    if (attempt->phase == TrailerPhase::Returning && token == m_applianceSerial)
    {
      m_trailer.reset();
      if (!m_bStop)
        attempt->onFinished();
    }
    return true;
  }
  if (message.GetMessage() == GUI_MSG_QUEUE_NEXT_ITEM)
  {
    GetComponent<CApplicationPlayer>()->OnNothingToQueueNotify();
    return true;
  }
  if (!token || token != m_applianceSourceToken)
    return false;

  switch (message.GetMessage())
  {
    case GUI_MSG_APPLIANCE_TRAILER_READY:
    {
      if (attempt->phase != TrailerPhase::Resolving)
        return true;
      const auto& path = message.GetStringParam();
      if (attempt->progress && attempt->progress->IsCanceled())
        FinishTrailer(false, true);
      else if (path.empty())
        TryTrailer();
      else
      {
        // The resolved path belongs only to the player. Never expose it as the title identity.
        CFileItem item("appliance://trailer/preview.mp4", false);
        item.SetDynPath(path);
        item.SetContentLookup(false);
        if (!message.GetStringParam(1).empty())
          item.SetProperty(TRAILER_AUDIO, message.GetStringParam(1));
        item.SetProperty(SOURCE_TOKEN, token);
        item.SetProperty(TRAILER, true);
        item.GetVideoInfoTag()->m_type = MediaTypeVideo;
        item.GetVideoInfoTag()->m_strTitle = g_localizeStrings.Get(20410);
        const auto mime = CMime::GetMimeType(URIUtils::GetExtension(path));
        item.SetMimeType(mime.empty() ? "video/mp4" : mime);
        attempt->phase = TrailerPhase::Opening;
        attempt->deadline = PlaybackClock::now() + 10s;
        if (!PlayFileInternal(std::move(item), "VideoPlayer", false))
          TryTrailer();
      }
      return true;
    }
    case GUI_MSG_PLAYBACK_AVSTARTED:
      if (attempt->phase != TrailerPhase::Opening)
        return true;
      if (attempt->progress && attempt->progress->IsCanceled())
        FinishTrailer(false, true);
      else
      {
        attempt->phase = TrailerPhase::Playing;
        attempt->HideProgress();
        AnnouncePlaybackAVStart();
      }
      return true;
    case GUI_MSG_APPLIANCE_SOURCE_TERMINATED:
    {
      const auto reason = static_cast<PlaybackTermination>(message.GetParam2());
      if (reason == PlaybackTermination::Failed &&
          !(attempt->progress && attempt->progress->IsCanceled()))
        TryTrailer();
      else
      {
        attempt->ended = reason == PlaybackTermination::Ended;
        FinishTrailer(false, true);
      }
      return true;
    }
    default:
      return false;
  }
}
