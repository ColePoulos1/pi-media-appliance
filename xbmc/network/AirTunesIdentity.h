/*
 *  This file is part of Kodi - https://kodi.tv
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSES/README.md for more information.
 */

#pragma once

#include "utils/StringUtils.h"

#include <array>
#include <string>

struct AirTunesIdentity
{
  std::array<char, 6> mac{};
  std::string ip;

  bool IsValid() const
  {
    return !ip.empty() && ip != "0.0.0.0" && ip != "::" && mac != std::array<char, 6>{} &&
           !(mac[0] & 1);
  }

  std::string DeviceId() const
  {
    auto id = StringUtils::ToHexadecimal(std::string(mac.data(), mac.size()));
    StringUtils::ToUpper(id);
    return id;
  }

  bool operator==(const AirTunesIdentity& other) const
  {
    return mac == other.mac && ip == other.ip;
  }
};
