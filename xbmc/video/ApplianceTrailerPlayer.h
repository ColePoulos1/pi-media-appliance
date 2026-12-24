/*
 *  Copyright (C) 2026 Team Kodi
 *  This file is part of Kodi - https://kodi.tv
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSES/README.md for more information.
 */

#pragma once

#include <functional>
#include <string>
#include <vector>

namespace KODI::APPLIANCE
{
inline constexpr char TRAILER[] = "appliance.trailer";

//! GUI thread only. Return to details after playback or cancellation, unless superseded.
void PlayTrailer(std::vector<std::string> candidates, std::function<void()> onFinished = {});
} // namespace KODI::APPLIANCE
