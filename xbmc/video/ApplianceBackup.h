// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace KODI::APPLIANCE::BACKUP
{
std::string Folder();
bool SetFolder(const std::string& folder);
bool BackupNow();
std::vector<std::string> ListBackups();
bool Restore(const std::string& filename);

// Called on the application thread. Only actual playback counts as activity.
void RecordPlayback();
void Process(bool playerOpen, bool paused);
bool Due(int minuteOfDay, int64_t now, int64_t lastPlayed, bool alreadyRan);
} // namespace KODI::APPLIANCE::BACKUP
