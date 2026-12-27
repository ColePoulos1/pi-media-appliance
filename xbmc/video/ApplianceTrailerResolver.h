// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "ApplianceHardware.h"

#include <atomic>
#include <string>

class CVariant;

namespace KODI::APPLIANCE
{
inline constexpr char TRAILER_AUDIO[] = "appliance.trailerAudio";

struct TrailerStreams
{
  std::string video;
  std::string audio; // Empty for a local file or a combined stream.
};

TrailerStreams SelectTrailerStreams(const CVariant& response,
                                    const std::string& videoId,
                                    Hardware hardware = GetHardware());
TrailerStreams ResolveTrailer(const std::string& candidate, const std::atomic_bool& cancelled);
} // namespace KODI::APPLIANCE
