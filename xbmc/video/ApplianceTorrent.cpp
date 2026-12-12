/*
 *  Copyright (C) 2026 Team Kodi
 *  This file is part of Kodi - https://kodi.tv
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSES/README.md for more information.
 */

#include "ApplianceTorrent.h"

#include "URL.h"
#include "utils/Digest.h"
#include "utils/StringUtils.h"

#include <charconv>
#include <cstdint>

namespace KODI::APPLIANCE
{
namespace
{
bool ReadString(std::string_view& bytes, std::string_view& value)
{
  size_t length{0};
  const auto [end, ec] = std::from_chars(bytes.data(), bytes.data() + bytes.size(), length);
  if (ec != std::errc{} || end == bytes.data() + bytes.size() || *end != ':' ||
      (bytes.front() == '0' && end - bytes.data() != 1))
    return false;
  bytes.remove_prefix(end - bytes.data() + 1);
  if (length > bytes.size())
    return false;
  value = bytes.substr(0, length);
  bytes.remove_prefix(length);
  return true;
}

// Hash the exact encoded info dictionary. Re-encoding it can change the hash.
bool ReadValue(std::string_view& bytes, unsigned depth, bool info, bool& hasPieces)
{
  if (bytes.empty() || depth > 64)
    return false;
  const char type = bytes.front();
  if (type == 'd' || type == 'l')
  {
    bytes.remove_prefix(1);
    while (!bytes.empty() && bytes.front() != 'e')
    {
      std::string_view key;
      if (type == 'd' && !ReadString(bytes, key))
        return false;
      if (info && key == "pieces")
      {
        std::string_view pieces;
        if (hasPieces || !ReadString(bytes, pieces) || pieces.empty() || pieces.size() % 20 != 0)
          return false;
        hasPieces = true;
      }
      else if (!ReadValue(bytes, depth + 1, false, hasPieces))
        return false;
    }
    if (bytes.empty())
      return false;
    bytes.remove_prefix(1);
    return true;
  }
  if (type == 'i')
  {
    bytes.remove_prefix(1);
    int64_t value;
    const auto [end, ec] = std::from_chars(bytes.data(), bytes.data() + bytes.size(), value);
    if (ec != std::errc{} || end == bytes.data() + bytes.size() || *end != 'e')
      return false;
    bytes.remove_prefix(end - bytes.data() + 1);
    return true;
  }
  std::string_view ignored;
  return ReadString(bytes, ignored);
}
} // namespace

std::string TorrentInfoHash(std::string_view bytes)
{
  if (bytes.empty() || bytes.front() != 'd')
    return {};
  bytes.remove_prefix(1);
  std::string_view info;
  bool hasPieces = false;
  while (!bytes.empty() && bytes.front() != 'e')
  {
    std::string_view key;
    if (!ReadString(bytes, key) || bytes.empty())
      return {};
    const auto start = bytes;
    if (key == "info" && (!info.empty() || bytes.front() != 'd'))
      return {};
    if (!ReadValue(bytes, 1, key == "info", hasPieces))
      return {};
    if (key == "info")
      info = start.substr(0, start.size() - bytes.size());
  }
  if (bytes != "e" || !hasPieces)
    return {};
  return UTILITY::CDigest::Calculate(UTILITY::CDigest::Type::SHA1, info.data(), info.size());
}

std::string MagnetInfoHash(std::string_view magnet)
{
  if (!StringUtils::EqualsNoCase(std::string(magnet.substr(0, 8)), "magnet:?"))
    return {};
  magnet.remove_prefix(8);
  while (!magnet.empty())
  {
    const size_t next = magnet.find('&');
    const auto parameter = CURL::Decode(std::string(magnet.substr(0, next)));
    if (StringUtils::StartsWithNoCase(parameter, "xt=urn:btih:"))
    {
      std::string hash = parameter.substr(12);
      StringUtils::ToLower(hash);
      constexpr std::string_view hex = "0123456789abcdef";
      if (hash.size() == 40 && hash.find_first_not_of(hex) == std::string::npos)
        return hash;
      if (hash.size() == 32)
      {
        constexpr std::string_view alphabet = "abcdefghijklmnopqrstuvwxyz234567";
        std::string decoded;
        unsigned int bits = 0;
        unsigned int count = 0;
        for (const char ch : hash)
        {
          const auto digit = alphabet.find(ch);
          if (digit == std::string_view::npos)
            return {};
          bits = (bits << 5) | static_cast<unsigned int>(digit);
          count += 5;
          while (count >= 4)
          {
            count -= 4;
            decoded.push_back(hex[(bits >> count) & 15]);
          }
        }
        return decoded;
      }
    }
    if (next == std::string_view::npos)
      break;
    magnet.remove_prefix(next + 1);
  }
  return {};
}
} // namespace KODI::APPLIANCE
