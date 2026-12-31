// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <string>

namespace KODI::APPLIANCE::UPDATE
{
bool Enabled();
void Check();
bool CanInstall();
void InstallNow();
bool Busy();
void Shutdown();
std::string InstalledVersion();
std::string Status();
// Called on the application thread. Returns true only after staging a verified update.
// Pass the local calendar date as YYYYMMDD and minutes since local midnight.
bool Process(bool playing, int idleSeconds, int localDate, int minuteOfDay);
}
