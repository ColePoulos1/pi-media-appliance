// SPDX-License-Identifier: GPL-2.0-or-later

#include "ApplianceTrailerResolver.h"

#include "utils/StringUtils.h"
#include "utils/Variant.h"

#include <tuple>

namespace
{
// Only accept direct HTTPS media from the provider. Never interpret protocol options,
// arbitrary redirects from metadata, encrypted formats or player scripts.
std::string MediaURL(const CVariant& format)
{
  const auto url = format["url"].asString();
  if (url.size() > 16384 || !StringUtils::StartsWith(url, "https://") ||
      url.find_first_of("|\\#\r\n\t ") != std::string::npos || url.find('\0') != std::string::npos ||
      format.isMember("drmFamilies") || format.isMember("licenseInfos"))
    return {};
  const auto end = url.find('/', 8);
  const auto host = url.substr(8, end - 8);
  if (end == std::string::npos || !StringUtils::EndsWith(host, ".googlevideo.com") ||
      host.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789.-") != std::string::npos ||
      !StringUtils::StartsWith(url.substr(end), "/videoplayback?"))
    return {};
  return url;
}
} // namespace

namespace KODI::APPLIANCE
{
TrailerStreams SelectTrailerStreams(const CVariant& response,
                                    const std::string& videoId,
                                    Hardware hardware)
{
  if (response["playabilityStatus"]["status"].asString() != "OK" ||
      response["videoDetails"]["videoId"].asString() != videoId)
    return {};

  const auto& details = response["videoDetails"];
  const auto seconds = details["lengthSeconds"].asInteger(-1);
  if (details["isLiveContent"].asBoolean() || (seconds >= 0 && (seconds < 30 || seconds > 180)))
    return {};

  const auto& data = response["streamingData"];
  std::tuple<int, bool, bool> bestVideo{};
  std::tuple<bool, bool, int> bestAudio{};
  TrailerStreams result;
  const auto& adaptive = data["adaptiveFormats"];
  for (auto it = adaptive.begin_array(); it != adaptive.end_array(); ++it)
  {
    const auto mime = (*it)["mimeType"].asString();
    const bool aac = StringUtils::StartsWith(mime, "audio/mp4");
    if ((!aac && !StringUtils::StartsWith(mime, "audio/webm")) || (*it)["isDrc"].asBoolean())
      continue;
    const auto rank = std::make_tuple((*it)["audioTrack"]["audioIsDefault"].asBoolean(), aac,
                                      static_cast<int>((*it)["bitrate"].asInteger()));
    const auto url = MediaURL(*it);
    if (!url.empty() && (result.audio.empty() || rank > bestAudio))
    {
      bestAudio = rank;
      result.audio = url;
    }
  }

  const bool haveAudio = !result.audio.empty();
  for (const bool combined : {true, false})
  {
    if (!combined && !haveAudio)
      break;
    const auto& formats = data[combined ? "formats" : "adaptiveFormats"];
    for (auto it = formats.begin_array(); it != formats.end_array(); ++it)
    {
      const auto mime = (*it)["mimeType"].asString();
      const int height = (*it)["height"].asInteger();
      const bool avc = mime.find("avc1") != std::string::npos;
      if (!StringUtils::StartsWith(mime, "video/") || height <= 0 || height > 1080 ||
          (!avc && mime.find("vp9") == std::string::npos && mime.find("vp09") == std::string::npos))
        continue;
      if (hardware == Hardware::Pi3)
      {
        const auto transfer = (*it)["colorInfo"]["transferCharacteristics"].asString();
        const bool hdr = transfer.find("2084") != std::string::npos ||
                         transfer.find("HLG") != std::string::npos ||
                         transfer.find("ARIB") != std::string::npos ||
                         (*it)["qualityLabel"].asString().find("HDR") != std::string::npos;
        // AVC High 10, High 4:2:2 and High 4:4:4 profiles are outside the Pi 3 baseline.
        const bool highDepth = mime.find("avc1.6e") != std::string::npos ||
                               mime.find("avc1.7a") != std::string::npos ||
                               mime.find("avc1.f4") != std::string::npos;
        if (highDepth ||
            !SupportsVideo(hardware, (*it)["width"].asInteger(), height, (*it)["fps"].asDouble(),
                           (*it)["bitDepth"].asInteger(), hdr, !avc))
          continue;
      }
      const auto rank = std::make_tuple(height, combined, avc);
      const auto url = MediaURL(*it);
      if (!url.empty() && rank > bestVideo)
      {
        bestVideo = rank;
        result.video = url;
      }
    }
  }
  if (result.video.empty())
    return {};
  if (std::get<1>(bestVideo))
    result.audio.clear();
  return result;
}
} // namespace KODI::APPLIANCE
