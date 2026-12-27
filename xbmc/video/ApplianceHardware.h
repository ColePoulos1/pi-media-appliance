// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <fstream>
#include <string>

namespace KODI::APPLIANCE
{
enum class Hardware
{
  Desktop,
  Pi3,
  Pi5,
  Unknown
};

inline Hardware ParseHardware(const std::string& target)
{
  return target == "pi3" ? Hardware::Pi3 : target == "pi5" ? Hardware::Pi5 : Hardware::Unknown;
}

constexpr const char* HardwareTarget(Hardware hardware)
{
  return hardware == Hardware::Pi3 ? "pi3" : hardware == Hardware::Pi5 ? "pi5" : "";
}

constexpr const char* HardwareBoard(Hardware hardware)
{
  return hardware == Hardware::Pi3 ? "RPi2.arm" : hardware == Hardware::Pi5 ? "RPi5.aarch64" : "";
}

// A cropped 1920-wide film still demands 1080-class decoding. Zero means unknown.
constexpr bool SupportsVideo(Hardware hardware,
                             int width,
                             int height,
                             double frameRate,
                             int bitDepth,
                             bool hdr,
                             bool nonAvc)
{
  return hardware != Hardware::Pi3 ||
         (!nonAvc && !hdr && bitDepth <= 8 && width <= 1920 && height <= 1080 &&
          (frameRate <= 30.0 || (height <= 720 && width <= 1280)));
}

inline Hardware GetHardware()
{
  // Read only the image identity. Profile restores and viewer settings cannot change it.
  static const Hardware hardware = []
  {
    std::ifstream file("/usr/share/kodi/system/appliance-target");
    if (!file)
      return Hardware::Desktop;
    std::string target;
    if (!std::getline(file, target) || file.peek() != std::ifstream::traits_type::eof())
      return Hardware::Unknown;
    return ParseHardware(target);
  }();
  return hardware;
}
} // namespace KODI::APPLIANCE
