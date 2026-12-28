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
inline constexpr char SLIDESHOW_FOLDER[] = "/storage/Slideshow";

class Slideshow
{
public:
  using Clock = std::chrono::steady_clock;

  static constexpr auto DURATION_SETTING = "appliance.slideduration";

  void Start(const std::filesystem::path& folder,
             Clock::time_point now,
             std::chrono::minutes duration = std::chrono::minutes(5))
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
    m_duration = duration;
    m_next = now + m_duration;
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

    m_next = now + m_duration;
    return true;
  }

private:
  std::vector<std::string> m_files;
  size_t m_index{0};
  std::chrono::minutes m_duration{};
  Clock::time_point m_next{};
};

// Coordinates are in Estuary's 1920 x 1080 design space. Move only at zero opacity.
class ScreensaverLogo
{
public:
  using Clock = std::chrono::steady_clock;

  explicit ScreensaverLogo(Clock::time_point start) : m_start(start) {}

  float Opacity(Clock::time_point now)
  {
    using namespace std::chrono_literals;
    if (now >= m_start + 10min)
    {
      m_start = now;
      m_right = !m_right;
      std::random_device random;
      m_margin = std::uniform_int_distribution<int>(80, 212)(random);
      m_top = std::uniform_int_distribution<int>(874, 950)(random);
    }
    // Fade for one second on either side of a ten-minute boundary.
    const auto distance = std::min(now - m_start, m_start + 10min - now);
    return std::clamp(std::chrono::duration<float>(distance).count(), 0.0f, 1.0f);
  }

  float Left(float width) const { return m_right ? 1920 - width - m_margin : m_margin; }
  float Top() const { return m_top; }

private:
  Clock::time_point m_start;
  bool m_right{false};
  float m_margin{98};
  float m_top{946};
};
} // namespace KODI::APPLIANCE
