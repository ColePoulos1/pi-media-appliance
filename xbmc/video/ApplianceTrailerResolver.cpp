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
TrailerStreams SelectTrailerStreams(const CVariant& response, const std::string& videoId)
{
  if (response["playabilityStatus"]["status"].asString() != "OK" ||
      response["videoDetails"]["videoId"].asString() != videoId)
    return {};

  const auto& data = response["streamingData"];
  std::tuple<int, bool, bool> bestVideo{};
  std::tuple<bool, int> bestAudio{};
  TrailerStreams result;
  const auto& adaptive = data["adaptiveFormats"];
  for (auto it = adaptive.begin_array(); it != adaptive.end_array(); ++it)
  {
    if (!StringUtils::StartsWith((*it)["mimeType"].asString(), "audio/mp4") ||
        (*it)["isDrc"].asBoolean())
      continue;
    const auto rank = std::make_tuple((*it)["audioTrack"]["audioIsDefault"].asBoolean(),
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
          (!avc && mime.find("vp9") == std::string::npos))
        continue;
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
