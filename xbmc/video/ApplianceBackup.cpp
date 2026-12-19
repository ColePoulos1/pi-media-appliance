// SPDX-License-Identifier: GPL-2.0-or-later
#include "ApplianceBackup.h"

#include "ApplianceBackupStorage.h"
#include "ApplianceState.h"
#include "ServiceBroker.h"
#include "XBDateTime.h"
#include "dialogs/GUIDialogBusy.h"
#include "profiles/ProfileManager.h"
#include "settings/Settings.h"
#include "settings/SettingsComponent.h"
#include "threads/IRunnable.h"
#include "utils/JSONVariantWriter.h"
#include "utils/JobManager.h"
#include "utils/log.h"

#include <ctime>
#include <functional>

namespace KODI::APPLIANCE::BACKUP
{
namespace
{
constexpr char CONFIG[] = "special://masterprofile/appliance/backup.json";
constexpr char ACTIVITY[] = "special://masterprofile/appliance/activity.json";
constexpr char COMPLETED[] = "special://masterprofile/appliance/last-backup";
constexpr int BACKUP_MINUTE = 2 * 60 + 30;
bool avStarted = false;

bool IsMaster()
{
  return CServiceBroker::GetSettingsComponent()->GetProfileManager()->IsMasterProfile();
}

// Serialize manual requests and the nightly job off the GUI thread. A slow
// network share must not block the render loop or interrupt playback.
class StorageRequest : public IRunnable
{
public:
  explicit StorageRequest(const std::function<void()>& work) : m_work(work) {}
  void Run() override { m_work(); }

private:
  std::function<void()> m_work;
};

} // namespace

bool BackupNow()
{
  const auto folder = Folder();
  if (folder.empty() || !CServiceBroker::GetSettingsComponent()->GetSettings()->Save())
    return false;
  bool success = false;
  StorageRequest request([&] { success = Create(folder); });
  return CGUIDialogBusy::Wait(&request, 100, false) && success;
}

std::string Folder()
{
  return IsMaster() ? ReadJson(CONFIG)["folder"].asString() : std::string{};
}

bool SetFolder(const std::string& folder)
{
  if (!IsMaster() || (!folder.empty() && !ValidFolder(folder)))
    return false;

  CVariant config;
  config["folder"] = folder;
  std::string json;
  return CJSONVariantWriter::Write(config, json, true) && WriteState(CONFIG, json, true);
}

std::vector<std::string> ListBackups()
{
  std::vector<std::string> files;
  const auto folder = Folder();
  if (!folder.empty())
  {
    StorageRequest request([&] { files = List(folder); });
    CGUIDialogBusy::Wait(&request, 100, false);
  }
  return files;
}

bool Restore(const std::string& filename)
{
  const auto folder = Folder();
  if (folder.empty())
    return false;
  bool success = false;
  StorageRequest request([&] { success = StageRestore(folder, filename); });
  return CGUIDialogBusy::Wait(&request, 100, false) && success;
}

void RecordPlayback()
{
  avStarted = true;
  if (IsMaster() && !WriteState(ACTIVITY, std::to_string(std::time(nullptr)), true))
    CLog::Log(LOGWARNING, "Could not record playback for automatic backup");
}

bool Due(int minuteOfDay, int64_t now, int64_t lastPlayed, bool alreadyRan)
{
  return minuteOfDay == BACKUP_MINUTE && !alreadyRan && lastPlayed > 0 && lastPlayed <= now &&
         now - lastPlayed <= 24 * 60 * 60;
}

void Process(bool playerOpen, bool paused)
{
  if (!IsMaster())
    return;

  // Record the end of each active interval as well as AV start, so long
  // movies and pauses spanning the cutoff are counted without constant writes.
  // A player can open and fail before its first frame.
  const bool playing = avStarted && playerOpen && !paused;
  static bool wasPlaying = false;
  if (wasPlaying && !playing)
    RecordPlayback();
  wasPlaying = playing;
  if (!playerOpen)
    avStarted = false;

  const auto local = CDateTime::GetCurrentDateTime();
  if (local.GetMinuteOfDay() != BACKUP_MINUTE)
    return;

  static std::string attempted;
  const auto today = local.GetAsDBDate();
  if (attempted == today)
    return;
  attempted = today;
  const auto now = std::time(nullptr);
  const auto lastPlayed = playing ? now : ReadJson(ACTIVITY).asInteger();
  if (!Due(local.GetMinuteOfDay(), now, lastPlayed, ReadState(COMPLETED) == today))
    return;

  const auto folder = Folder();
  if (folder.empty())
    return;
  if (!CServiceBroker::GetSettingsComponent()->GetSettings()->Save())
  {
    CLog::Log(LOGERROR, "Could not save settings for automatic backup");
    return;
  }

  CServiceBroker::GetJobManager()->Submit([folder, today]
  {
    if (!Create(folder))
      CLog::Log(LOGERROR, "Automatic appliance backup failed");
    else if (!WriteState(COMPLETED, today, true))
      CLog::Log(LOGWARNING, "Could not record automatic backup completion");
  });
}
} // namespace KODI::APPLIANCE::BACKUP
