/*
 *  Copyright (C) 2026 Team Kodi
 *  This file is part of Kodi - https://kodi.tv
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSES/README.md for more information.
 */

#pragma once

#include <string>
#include <string_view>

namespace KODI::APPLIANCE
{
// Return the v1 info hash of a torrent file or a btih magnet.
std::string TorrentInfoHash(std::string_view metadata);
std::string MagnetInfoHash(std::string_view magnet);
} // namespace KODI::APPLIANCE
