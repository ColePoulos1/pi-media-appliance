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
bool Process(bool playing, int idleSeconds, int localHour);
}
