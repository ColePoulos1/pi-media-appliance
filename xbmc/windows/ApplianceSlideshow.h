/*
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

#include "utils/URIUtils.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <random>
#include <string>
#include <vector>

namespace KODI::APPLIANCE
{
class Slideshow
{
public:
  using Clock = std::chrono::steady_clock;

  void Start(const std::filesystem::path& folder, Clock::time_point now)
  {
    m_files.clear();
    std::error_code error;
    if (!std::filesystem::is_directory(std::filesystem::symlink_status(folder, error)))
      return;

    for (std::filesystem::directory_iterator it(folder, error), end; it != end && !error;
         it.increment(error))
    {
      const auto name = it->path().filename().string();
      std::error_code statusError;
      if (name.front() != '.' &&
          URIUtils::HasExtension(name, ".jpg|.jpeg|.png|.webp|.bmp|.gif|.tif|.tiff|.avif") &&
          std::filesystem::is_regular_file(it->symlink_status(statusError)))
        m_files.emplace_back(it->path().string());
    }
    if (m_files.size() > 1)
      std::shuffle(m_files.begin(), m_files.end(), std::mt19937{std::random_device{}()});
    m_index = 0;
    m_next = now + std::chrono::minutes(1);
  }

  const std::string& Current() const
  {
    static const std::string empty;
    return m_files.empty() ? empty : m_files[m_index];
  }

  bool Advance(Clock::time_point now, bool failed)
  {
    if (m_files.empty())
      return false;
    if (failed)
    {
      m_files.erase(m_files.begin() + m_index);
      if (m_index == m_files.size())
        m_index = 0;
    }
    else if (m_files.size() > 1 && now >= m_next)
      m_index = (m_index + 1) % m_files.size();
    else
      return false;

    m_next = now + std::chrono::minutes(1);
    return true;
  }

private:
  std::vector<std::string> m_files;
  size_t m_index{0};
  Clock::time_point m_next{};
};
} // namespace KODI::APPLIANCE
