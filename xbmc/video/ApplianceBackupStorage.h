/*
 *  Copyright (C) 2026 Team Kodi
 *  This file is part of Kodi - https://kodi.tv
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSES/README.md for more information.
 */

#pragma once

#include <string>
#include <vector>

namespace KODI::APPLIANCE::BACKUP
{
bool ValidFolder(const std::string& folder);
bool Create(const std::string& folder);
std::vector<std::string> List(const std::string& folder);
bool StageRestore(const std::string& folder, const std::string& filename);

// Run before loading settings, favourites, or opening any databases.
bool ApplyPendingRestore();
} // namespace KODI::APPLIANCE::BACKUP
