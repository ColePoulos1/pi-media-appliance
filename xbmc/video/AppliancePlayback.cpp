/*
 *  Copyright (C) 2026 Team Kodi
 *  This file is part of Kodi - https://kodi.tv
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSES/README.md for more information.
 */

#include "AppliancePlayback.h"

#include "ApplianceBackupStorage.h"
#include "ApplianceState.h"
#include "ApplianceTorrent.h"
#include "ApplianceTrailerResolver.h"
#include "ApplianceWatch.h"
#include "RecommendationService.h"

#include "FileItem.h"
#include "PlayListPlayer.h"
#include "ServiceBroker.h"
#include "URL.h"
#include "Util.h"
#include "XBDateTime.h"
#include "application/ApplicationPlayer.h"
#include "cores/IPlayer.h"
#include "cores/VideoPlayer/Interface/StreamInfo.h"
#include "dialogs/GUIDialogKaiToast.h"
#include "dialogs/GUIDialogOK.h"
#include "dialogs/GUIDialogProgress.h"
#include "dialogs/GUIDialogSelect.h"
#include "favourites/FavouritesService.h"
#include "favourites/FavouritesURL.h"
#include "filesystem/Directory.h"
#include "filesystem/DirectoryCache.h"
#include "filesystem/DllLibCurl.h"
#include "filesystem/File.h"
#include "filesystem/ReadOnlyMedia.h"
#include "filesystem/SpecialProtocol.h"
#include "guilib/GUIComponent.h"
#include "guilib/GUIKeyboardFactory.h"
#include "guilib/GUIWindowManager.h"
#include "guilib/LocalizeStrings.h"
#include "platform/Environment.h"
#include "playlists/PlayList.h"
#include "profiles/ProfileManager.h"
#include "settings/Settings.h"
#include "settings/SettingsComponent.h"
#include "utils/Digest.h"
#include "utils/JSONVariantParser.h"
#include "utils/JSONVariantWriter.h"
#include "utils/JobManager.h"
#include "utils/LangCodeExpander.h"
#include "utils/StringUtils.h"
#include "utils/URIUtils.h"
#include "utils/XBMCTinyXML.h"
#include "utils/log.h"
#include "video/VideoDatabase.h"
#include "video/VideoInfoTag.h"
#include "windowing/WinSystem.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <future>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <regex>
#include <set>
#include <thread>
#include <tuple>
#include <utility>

#include <tinyxml2.h>

namespace KODI::APPLIANCE
{
std::string SourceDetails(int64_t bytes, uint64_t pick)
{
  std::string details;
  if (bytes > 0)
    details = bytes < 5'000'000 ? " (<0.01 GB)" : StringUtils::Format(" ({:.2f} GB)", bytes / 1e9);
  if (pick)
  {
    const char* suffix = "th";
    if (pick % 100 < 11 || pick % 100 > 13)
    {
      switch (pick % 10)
      {
        case 1:
          suffix = "st";
          break;
        case 2:
          suffix = "nd";
          break;
        case 3:
          suffix = "rd";
          break;
      }
    }
    details += StringUtils::Format(" ({}{} Pick)", pick, suffix);
  }
  return details;
}

namespace
{
constexpr char ROOT[] = "special://profile/appliance/";
constexpr char TORBOX[] = "https://api.torbox.app";
constexpr char TORBOX_TORRENTS[] = "/v1/api/torrents/";
constexpr char TORBOX_PROVIDER[] = "torbox";
constexpr char TORBOX_CACHE_ROUTE[] = "torbox-cache";
constexpr char BITSEARCH[] = "https://bitsearch.eu";
constexpr char PUBLIC_DISCOVERY[] = "https://therarbg.com";
constexpr char TORBOX_VERIFICATION[] = "https://tor.box/link";
constexpr char VIDEO_EXTENSIONS[] = ".mkv|.mp4|.m4v|.avi|.webm|.mov|.ts|.m2ts";
const std::string LOCAL_VIDEO_EXTENSIONS =
    std::string(VIDEO_EXTENSIONS) + "|.mpg|.mpeg|.mpeg4|.wmv|.asf|.flv|.m2v|.mts|.m2t|.vob|.ogv|.divx|.mxf";
constexpr size_t MAX_RESPONSE = 2 * 1024 * 1024;
constexpr unsigned int RELEASE_LIMIT = 50;
constexpr unsigned int TORRENT_LIMIT = 200;
std::mutex titleIndexMutex;

std::string NormalizeLanguage(const std::string& value)
{
  const auto primary = StringUtils::ToLower(value.substr(0, value.find_first_of("-_")));
  if (primary.empty() || primary == "und" || primary == "zxx" || primary == "mul" ||
      primary == "mis" || primary == "unk")
    return {};
  if (primary == "zho" || primary == "cmn" || primary == "yue")
    return "chi";
  std::string code;
  if (g_LangCodeExpander.ConvertToISO6392B(primary, code))
    return code;
  std::string name;
  if (g_LangCodeExpander.Lookup(primary, name))
  {
    code = g_LangCodeExpander.ConvertToISO6392B(name);
    return code.size() == 3 ? code : primary;
  }
  return {};
}

TrackEvidence VerifiedLanguages(const CVariant& values)
{
  TrackEvidence tracks;
  if (!values.isArray())
    return tracks;

  for (auto it = values.begin_array(); it != values.end_array(); ++it)
  {
    std::string code = NormalizeLanguage(it->asString());
    if (code.empty())
      return {};
    tracks.languages.insert(std::move(code));
  }
  tracks.verified = true;
  return tracks;
}

bool IsHttp(const CURL& url)
{
  return (url.IsProtocol("http") || url.IsProtocol("https")) && !url.GetHostName().empty() &&
         url.GetUserName().empty() && url.GetPassWord().empty() && url.GetProtocolOptions().empty();
}

struct HttpReply
{
  long status{0};
  std::string body;
  std::string redirect;
  size_t limit{MAX_RESPONSE};
  bool overflow{false};
  bool timedOut{false};
  curl_off_t retryAfter{0};
};

HttpReply Request(const std::string& url,
                  const std::atomic_bool& cancelled,
                  const std::string& header,
                  const std::string& post,
                  const char* contentType,
                  long timeoutMs,
                  size_t limit,
                  long connectTimeoutMs = 2500)
{
  if (cancelled || !IsHttp(CURL(url)) || header.find_first_of("\r\n") != std::string::npos)
    return {};

  // These requests contain account data and must bypass CCurlFile's URL and response logging.
  const auto freeHeaders = [](curl_slist* list) { g_curlInterface.slist_free_all(list); };
  std::unique_ptr<curl_slist, decltype(freeHeaders)> headers(
      header.empty() ? nullptr : g_curlInterface.slist_append(nullptr, header.c_str()),
      freeHeaders);
  if (!header.empty() && !headers)
    return {};
  if (contentType)
  {
    auto* list = g_curlInterface.slist_append(headers.get(), contentType);
    if (!list)
      return {};
    headers.release();
    headers.reset(list);
  }
  const auto cleanup = [](CURL_HANDLE* curl) { g_curlInterface.easy_cleanup(curl); };
  std::unique_ptr<CURL_HANDLE, decltype(cleanup)> curl(g_curlInterface.easy_init(), cleanup);
  if (!curl)
    return {};

  HttpReply response;
  response.limit = limit;
  const auto receive = +[](char* data, size_t size, size_t count, void* output) -> size_t
  {
    auto& reply = *static_cast<HttpReply*>(output);
    const size_t bytes = size * count;
    if (bytes > reply.limit - reply.body.size())
    {
      reply.overflow = true;
      return 0;
    }
    reply.body.append(data, bytes);
    return bytes;
  };

  g_curlInterface.easy_setopt(curl.get(), CURLOPT_URL, url.c_str());
  g_curlInterface.easy_setopt(curl.get(), CURLOPT_HTTPHEADER, headers.get());
  g_curlInterface.easy_setopt(curl.get(), CURLOPT_NOSIGNAL, 1L);
  if (!post.empty())
    g_curlInterface.easy_setopt(curl.get(), CURLOPT_POSTFIELDS, post.c_str());
  g_curlInterface.easy_setopt(curl.get(), CURLOPT_CONNECTTIMEOUT_MS, connectTimeoutMs);
  g_curlInterface.easy_setopt(curl.get(), CURLOPT_TIMEOUT_MS, timeoutMs);
  const auto progress = +[](void* state, curl_off_t, curl_off_t, curl_off_t, curl_off_t) -> int
  { return *static_cast<const std::atomic_bool*>(state) ? 1 : 0; };
  g_curlInterface.easy_setopt(curl.get(), CURLOPT_NOPROGRESS, 0L);
  g_curlInterface.easy_setopt(curl.get(), CURLOPT_XFERINFOFUNCTION, progress);
  g_curlInterface.easy_setopt(curl.get(), CURLOPT_XFERINFODATA, &cancelled);
  g_curlInterface.easy_setopt(curl.get(), CURLOPT_WRITEDATA, &response);
  g_curlInterface.easy_setopt(curl.get(), CURLOPT_WRITEFUNCTION, receive);

  const auto result = g_curlInterface.easy_perform(curl.get());
  if (result == CURLE_OK && !cancelled)
  {
    g_curlInterface.easy_getinfo(curl.get(), CURLINFO_RESPONSE_CODE, &response.status);
#if LIBCURL_VERSION_NUM >= 0x074200
    if (response.status == 429 || response.status >= 500)
      g_curlInterface.easy_getinfo(curl.get(), CURLINFO_RETRY_AFTER, &response.retryAfter);
#endif
    if (response.status >= 300 && response.status < 400)
    {
      char* location = nullptr;
      g_curlInterface.easy_getinfo(curl.get(), CURLINFO_REDIRECT_URL, &location);
      if (location)
        response.redirect = location;
    }
  }
  else
  {
    response.timedOut = result == CURLE_OPERATION_TIMEDOUT;
    response.body.clear();
  }
  return response;
}

CVariant GetJson(const std::string& url,
                 const std::atomic_bool& cancelled,
                 const std::string& header = {},
                 const std::string& post = {},
                 long* status = nullptr,
                 const char* contentType = nullptr)
{
  const auto reply = Request(url, cancelled, header, post, contentType, 5000, MAX_RESPONSE);
  if (status)
    *status = reply.status;
  else if (reply.status != 200)
    return {};
  CVariant json;
  return CJSONVariantParser::Parse(reply.body, json) ? json : CVariant{};
}

std::string Words(std::string value)
{
  StringUtils::ToLower(value);
  size_t length = 0;
  for (char ch : value)
  {
    if (ch == '.' || ch == '_' || ch == '-')
      ch = ' ';
    if (ch == ' ' && length && value[length - 1] == ' ')
      continue;
    value[length++] = ch;
  }
  value.resize(length);
  StringUtils::Trim(value);
  return value;
}

std::string NormalizeInfoHash(std::string hash)
{
  if (hash.size() != 40 || hash.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos)
    return {};
  StringUtils::ToLower(hash);
  return hash;
}

std::string ProwlarrHash(const CVariant& release)
{
  if (StringUtils::EqualsNoCase(release["protocol"].asString(), "usenet"))
    return {};
  if (auto hash = NormalizeInfoHash(release["infoHash"].asString()); !hash.empty())
    return hash;
  for (const char* field : {"magnetUrl", "downloadUrl", "guid"})
  {
    auto hash = MagnetInfoHash(release[field].asString());
    if (!hash.empty())
      return hash;
  }
  return {};
}

// Only fetch Prowlarr's own per-indexer download endpoint. Indexer URLs can
// contain credentials and curl must never forward these to a redirect target.
std::string ProwlarrProxy(const CVariant& release, const std::string& base)
{
  const auto id = release["indexerId"].asInteger(-1);
  if (id < 1 || StringUtils::EqualsNoCase(release["protocol"].asString(), "usenet"))
    return {};
  const auto expected = base + "/" + std::to_string(id) + "/download?";
  for (const char* field : {"magnetUrl", "downloadUrl"})
  {
    const auto url = release[field].asString();
    if (StringUtils::StartsWith(url, expected) && url.find_first_of("\r\n#|") == std::string::npos)
      return url;
  }
  return {};
}

size_t ReleaseSuffix(const std::string& stem)
{
  static const std::regex suffix(
      R"( (?:(?:4320|2160|1440|1080|720|576|480)[pi][0-9]*|[48]k|uhd|[0-9]{3,4}x[0-9]{3,4}|)"
      R"(web dl|webdl|web rip|webrip|blu ray|bluray|bdrip|brrip|dvdrip|hdtv|remux|)"
      R"(x264|x265|h ?26[456]|hevc|hev1|hvc1|avc1?|av01|av1|vp0?[89]|xvid|divx|mpeg ?[24]|)"
      R"(vc ?1|wmv|vvc|hi10p|1[02] ?bit|hdr10(?:[+]|plus)?|hdr|hlg|dovi|dv|dolby ?vision)(?: |$))");
  std::smatch match;
  return std::regex_search(stem, match, suffix) ? match.position() : std::string::npos;
}

std::string TitleWords(std::string text)
{
  // Catalog punctuation is often replaced with separators in a release name.
  for (char& ch : text)
  {
    if (ch == ':' || ch == ',' || ch == '!' || ch == '?' || ch == '[' || ch == ']' ||
        ch == '(' || ch == ')')
      ch = ' ';
  }
  StringUtils::Replace(text, "'", "");
  return Words(std::move(text));
}

bool ValidAirDate(const std::string& date)
{
  if (date.size() != 10 || date[4] != '-' || date[7] != '-')
    return false;
  const auto parsed = CDateTime::FromDBDate(date);
  return parsed.IsValid() && parsed.GetAsDBDate() == date;
}

// Daily talk shows may be listed under the host's name. Only derive a host
// from an explicit credit, and verify the date and guest before using it.
std::string TalkShowHost(const CVariant& entry)
{
  if (!entry["talkShow"].asBoolean())
    return {};
  const auto series = entry["query"].asString();
  constexpr std::string_view credit = " starring ";
  const auto pos = StringUtils::ToLower(series).rfind(credit);
  if (pos == std::string::npos)
    return {};
  const auto host = series.substr(pos + credit.size());
  return host.find(' ') != std::string::npos ? host : "";
}

bool MatchesDatedEpisode(const std::string& stem,
                         const std::string& series,
                         const std::string& title,
                         const CVariant& entry)
{
  const auto date = entry["airDate"].asString();
  if (!ValidAirDate(date))
    return false;

  const auto marker = " " + Words(date);
  auto prefix = series + marker;
  if (stem == prefix)
    return true;
  if (!StringUtils::StartsWith(stem, prefix + " "))
  {
    const auto host = TitleWords(TalkShowHost(entry));
    prefix = host + marker;
    if (host.empty() || !StringUtils::StartsWith(stem, prefix + " "))
      return false;
  }
  const auto suffix = stem.substr(prefix.size() + 1);
  if (suffix == title)
    return true;
  // Releases frequently list only the first guest of a longer guest list.
  const auto name = entry["title"].asString();
  const auto end = name.find_first_of(",;/");
  return entry["talkShow"].asBoolean() && end != std::string::npos &&
         suffix.find(' ') != std::string::npos && suffix == TitleWords(name.substr(0, end));
}

bool MatchesFile(const CVariant& file,
                 const CVariant& entry,
                 const std::string& torrentRoot = {})
{
  std::string path = file["name"].asString();
  if (path.size() > 4096)
    return false;
  StringUtils::Replace(path, '\\', '/');
  const std::string name = URIUtils::GetFileName(path);
  if (name.size() > 255 || !URIUtils::HasExtension(name, VIDEO_EXTENSIONS))
    return false;

  std::string stem = TitleWords(name.substr(0, name.rfind('.')));
  const std::string title = TitleWords(entry["title"].asString());
  const std::string episode = Words(entry["episode"].asString());
  if (title.empty())
    return false;

  const size_t suffix = ReleaseSuffix(stem);
  if (suffix != std::string::npos)
  {
    // A clip may share the entire episode prefix with the feature.
    static const std::regex clip(R"( (?:sample|trailer|preview)(?: |$))");
    if (std::regex_search(stem.cbegin() + suffix, stem.cend(), clip))
      return false;
    stem.resize(suffix);
  }

  if (episode.empty())
  {
    static const std::regex year(R"( [0-9]{4}$)");
    const auto& movie = title;
    const std::string query = TitleWords(entry["query"].asString());
    const bool queryAddsYear = query.size() == movie.size() + 5 &&
                               query.compare(0, movie.size(), movie) == 0 &&
                               std::regex_search(query, year);
    const auto& expected = queryAddsYear ? query : movie;
    if (stem == expected)
      return true;
    // A trailing group tag after the verified title and year is common.
    const auto dash = name.rfind('-');
    const auto dot = name.rfind('.');
    return std::regex_search(expected, year) && dash != std::string::npos && dash < dot &&
           dot - dash <= 25 && dot > dash + 1 &&
           name.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789", dash + 1) == dot &&
           TitleWords(name.substr(0, dash)) == expected;
  }

  static const std::regex episodeNumber("s[0-9]{2}e[0-9]{2,3}");
  if (!std::regex_match(episode, episodeNumber))
    return false;

  const auto series = TitleWords(entry["query"].asString());
  if (series.empty())
    return false;

  // The cache and account can disagree on whether the torrent's root is
  // included in the member path. Use the same directory evidence for both.
  if (!torrentRoot.empty() && torrentRoot.size() <= 255 &&
      torrentRoot.find_first_of("/\\") == std::string::npos &&
      !StringUtils::StartsWith(path, torrentRoot + "/"))
    path = torrentRoot + "/" + path;
  const auto components = StringUtils::Split(path, '/');
  auto parent = components.size() < 2 ? "" : TitleWords(components[components.size() - 2]);
  if (parent == "sample" || parent == "samples" || parent == "trailers")
    return false;
  if (const auto quality = ReleaseSuffix(parent); quality != std::string::npos)
    parent.resize(quality);

  // Accept alternate punctuation, padding and season labels, but consume
  // the whole marker. A second episode or conflicting title is never a match.
  const auto season = episode.substr(1, 2);
  const auto number = episode.substr(4);
  const auto seasonValue = std::stoi(season);
  const auto episodeValue = std::stoi(number);
  const auto matchesEpisode = [&](std::string_view text)
  {
    static const std::regex marker(
        R"((?:s(?:eason)? ?([0-9]{1,2}) ?e(?:p(?:isode)?)? ?([0-9]{1,3})|([0-9]{1,2})x([0-9]{1,3})))");
    std::match_results<std::string_view::const_iterator> match;
    if (!std::regex_match(text.begin(), text.end(), match, marker))
      return false;
    const int index = match[1].matched ? 1 : 3;
    return std::stoi(match[index].str()) == seasonValue &&
           std::stoi(match[index + 1].str()) == episodeValue;
  };

  // A bare marker is meaningful only with the exact series in its path.
  // A number alone additionally requires the season and the episode title.
  const bool underSeries =
      components.size() >= 3 && TitleWords(components[components.size() - 3]) == series;
  const bool seriesPrefix = StringUtils::StartsWith(parent, series + " ");
  const auto folder = seriesPrefix ? parent.substr(series.size() + 1) : parent;
  static const std::regex seasonFolderPattern(R"(s(?:eason)? ?([0-9]{1,2})(?: complete)?)");
  std::smatch folderMatch;
  const bool seasonFolder = std::regex_match(folder, folderMatch, seasonFolderPattern);
  if (seasonFolder && std::stoi(folderMatch[1].str()) != seasonValue)
    return false;
  if (MatchesDatedEpisode(stem, series, title, entry))
    return true;
  const bool namedSeason = seasonFolder && (underSeries || seriesPrefix);
  const bool namedFile = StringUtils::StartsWith(stem, series + " ");
  if (!namedFile && parent != series && !namedSeason)
    return false;

  std::string_view marker = stem;
  if (namedFile)
    marker.remove_prefix(series.size() + 1);
  if (matchesEpisode(marker))
    return true;
  if (!StringUtils::EndsWith(stem, " " + title) || marker.size() <= title.size() + 1)
    return false;
  marker.remove_suffix(title.size() + 1);
  return matchesEpisode(marker) ||
         (namedSeason && (marker == number || marker == "e" + number ||
                          marker == std::to_string(episodeValue)));
}

int64_t ReadId(const CVariant& value)
{
  return value.isInteger() || value.isUnsignedInteger() ? value.asInteger(-1) : -1;
}

FileEvidence NameEvidence(const std::string& name, bool containsTitle)
{
  FileEvidence evidence;
  if (name.size() > 512)
    return evidence;

  const std::string normalized = TitleWords(name);
  const size_t suffix = containsTitle ? ReleaseSuffix(normalized) : 0;
  if (suffix == std::string::npos)
    return evidence;

  const std::string words = " " + normalized.substr(suffix) + " ";
  const auto has = [&](const char* word) { return words.find(word) != std::string::npos; };
  if (has(" 2160p ") || has(" uhd ") || has(" 4k ") || has(" 8k ") || has(" 4320p ") ||
      has(" 1440p ") || has(" 3840x2160 ") || has(" 4096x2160 "))
    evidence.resolution = 2160;
  else if (has(" 1080p ") || has(" 1080i ") || has(" 1920x1080 "))
    evidence.resolution = 1080;
  else if (has(" 720p ") || has(" 1280x720 "))
    evidence.resolution = 720;
  else if (has(" 576p ") || has(" 576i "))
    evidence.resolution = 576;
  else if (has(" 480p ") || has(" 480i ") || has(" sd "))
    evidence.resolution = 480;

  // Words normalizes the decimal point in 29.97fps and 1080p59.94 to a space.
  static const std::regex rate(
      R"( (?:(4320|2160|1440|1080|720)[pi]([0-9]{2,3})(?: ([0-9]{1,3}))?(?: ?fps)?|)"
      R"(([0-9]{2,3})(?: ([0-9]{1,3}))? ?fps) )");
  std::smatch match;
  if (std::regex_search(words, match, rate))
  {
    if (match[1].matched)
      evidence.resolution = std::max(evidence.resolution, StringUtils::ToUint32(match[1].str()));
    const size_t fps = match[1].matched ? 2 : 4;
    evidence.frameRate = StringUtils::ToUint32(match[fps].str());
    if (match[fps + 1].matched)
      evidence.frameRate += StringUtils::ToUint32(match[fps + 1].str()) /
                            std::pow(10.0, match[fps + 1].length());
  }
  if (has(" 12bit ") || has(" 12 bit "))
    evidence.bitDepth = 12;
  else if (has(" hi10p ") || has(" hi10 ") || has(" high10 ") || has(" high 10 ") ||
      has(" 10bit ") || has(" 10 bit "))
    evidence.bitDepth = 10;
  else if (has(" 8bit ") || has(" 8 bit "))
    evidence.bitDepth = 8;

  if (has(" hevc ") || has(" x265 ") || has(" h265 ") || has(" h 265 ") || has(" hev1 ") ||
      has(" hvc1 "))
    evidence.codec = "hevc";
  else if (has(" av1 ") || has(" av01 "))
    evidence.codec = "av1";
  else if (has(" vp9 ") || has(" vp09 "))
    evidence.codec = "vp9";
  else if (has(" x264 ") || has(" h264 ") || has(" h 264 ") || has(" avc ") || has(" avc1 "))
    evidence.codec = "h264";
  else if (has(" xvid ") || has(" divx ") || has(" mpeg4 ") || has(" mpeg 4 ") ||
           has(" mpeg2 ") || has(" mpeg 2 ") || has(" vc1 ") || has(" vc 1 ") ||
           has(" vp8 ") || has(" wmv ") || has(" vvc ") || has(" h266 ") ||
           has(" h 266 "))
    evidence.codec = "other";

  if (has(" remux "))
    evidence.source = Source::Remux;
  else if (has(" bluray ") || has(" blu ray "))
    evidence.source = Source::BluRay;
  else if (has(" web dl ") || has(" webdl "))
    evidence.source = Source::WebDl;

  if (has(" dolby vision ") || has(" dovi ") || has(" dv ") || has(" dolbyvision "))
    evidence.hdr = "dolbyvision";
  else if (has(" hdr10+ ") || has(" hdr10plus "))
    evidence.hdr = "hdr10plus";
  else if (has(" hdr10 "))
    evidence.hdr = "hdr10";
  else if (has(" hlg "))
    evidence.hdr = "hlg";
  else if (has(" hdr "))
    evidence.hdr = "hdr";
  else if (has(" sdr "))
    evidence.hdr = "sdr";

  if (has(" 3d ") || has(" hsbs ") || has(" hou "))
    evidence.is3D = true;
  return evidence;
}

bool IsLocalVideo(const std::string& path, const CURL& url)
{
  return !path.empty() && path.find('\0') == std::string::npos &&
         (url.IsProtocol("smb") || url.IsProtocol("nfs") ||
          (url.GetProtocol().empty() && CURL::IsFullPath(path))) &&
         URIUtils::HasExtension(path, LOCAL_VIDEO_EXTENSIONS);
}

bool NormalizeIdentity(FileIdentity& identity)
{
  if (identity.member.empty())
    return false;
  if (identity.tier == Tier::Local)
    return identity.torrentHash.empty();
  identity.torrentHash = NormalizeInfoHash(std::move(identity.torrentHash));
  return !identity.torrentHash.empty();
}

bool IsExcluded(const std::string& value, const std::optional<std::set<std::string>>& supported)
{
  return !value.empty() && supported && !supported->count(value);
}

int TrackScore(const TrackEvidence& tracks, const std::string& required)
{
  if (required.empty() || !tracks.languages.count(required))
    return 0;
  return tracks.verified ? 3 : 1;
}

template<typename T>
size_t SortPreference(const std::vector<T>& order, const T& value)
{
  return static_cast<size_t>(order.end() - std::find(order.begin(), order.end(), value));
}

bool IsHdr(const std::string& hdr)
{
  return !hdr.empty() && hdr != "sdr";
}

double CodecFactor(const std::string& codec)
{
  return codec == "hevc" || codec == "av1" || codec == "vp9" ? 0.75 : 1.0;
}

double SizeScore(double mbPerMinute,
                 Profile profile,
                 const TitleContext& title,
                 unsigned int resolution,
                 double codecFactor,
                 Source source)
{
  // Provisional decimal MB/min bands for 1080p H.264 WEB-DL. Calibrate with playback evidence.
  constexpr double CREDIBLE_FLOOR = 26.0;
  constexpr double BALANCED_PLATEAU = 55.0;
  constexpr double HIGH_QUALITY_PLATEAU = 95.0;
  const double resolutionFactor = resolution >= 2160                    ? 1.9
                                  : resolution > 0 && resolution <= 720 ? 0.65
                                                                        : 1.0;
  const double sourceFactor = source == Source::Remux ? 1.6 : source == Source::BluRay ? 1.05 : 1.0;
  const double contentFactor =
      (title.lowMotionAnimation ? 0.45 : 1.0) * (title.grainOrRestoration ? 1.3 : 1.0);
  const double rate = mbPerMinute / (resolutionFactor * codecFactor * sourceFactor * contentFactor);
  const double undersize = std::max(0.0, 1.0 - rate / CREDIBLE_FLOOR);

  switch (profile)
  {
    case Profile::Balanced:
      return std::min(1.0, rate / BALANCED_PLATEAU) - undersize;
    case Profile::HighQuality:
      return std::min(1.0, rate / HIGH_QUALITY_PLATEAU) - 2.0 * undersize;
    case Profile::DataSaver:
      if (undersize > 0.0)
        return -1.0 - 2.0 * undersize;
      return 1.0 - std::clamp((rate - CREDIBLE_FLOOR) / (HIGH_QUALITY_PLATEAU - CREDIBLE_FLOOR),
                              0.0, 2.0);
  }
  return 0.0;
}

struct OrderedFile
{
  RankedFile ranked;
  bool unknownFormat{false};
  std::pair<int, int> tracks;
  double quality{0.0};
  std::array<size_t, 5> sort{};
};

std::optional<OrderedFile> Evaluate(FileCandidate file,
                                    const TitleContext& title,
                                    const SelectionPreferences& preferences,
                                    const DeviceCapabilities& device)
{
  if (!CompatibleSource(file, device.hardware))
    return std::nullopt;
  const auto& overrides = preferences.capabilityOverrides;
  const auto& codecs = overrides.codecs ? overrides.codecs : device.codecs;
  const auto& hdrFormats = overrides.hdrFormats ? overrides.hdrFormats : device.hdrFormats;
  const auto& supports3D = overrides.supports3D ? overrides.supports3D : device.supports3D;
  const unsigned int deviceMax =
      overrides.maxResolution ? overrides.maxResolution : device.maxResolution;
  bool matched = false;
  bool available = false;
  unsigned int resolution = 0;
  double codecFactor = 0.0;
  Source source = Source::Unknown;
  bool supportedHdr = false;
  FileSize size;
  int audio = 0;
  bool verifiedAudio = false;
  int subtitles = 0;
  OrderedFile result;

  for (const auto& report : file.evidence)
  {
    if ((!report.titleKey.empty() && report.titleKey != title.key) ||
        (report.is3D.value_or(false) && (!preferences.allow3D || !supports3D.value_or(true))) ||
        (deviceMax && report.resolution > deviceMax) ||
        (preferences.maxResolution && report.resolution > preferences.maxResolution) ||
        (report.resolution && preferences.excludedResolutions.count(report.resolution)) ||
        (!report.codec.empty() && preferences.excludedCodecs.count(report.codec)) ||
        IsExcluded(report.codec, codecs) ||
        (IsHdr(report.hdr) && report.hdr != "hdr" && IsExcluded(report.hdr, hdrFormats)))
      return std::nullopt;

    matched |= !report.titleKey.empty();
    available |= report.availability != Availability::Unavailable;
    if (report.size.kind >= SizeKind::Estimate && report.size.bytes &&
        std::tie(report.size.kind, report.size.bytes) > std::tie(size.kind, size.bytes))
      size = report.size;

    if (report.audio.verified && !verifiedAudio)
    {
      // A complete track list supersedes hints. Try unverified files before a known miss.
      verifiedAudio = true;
      audio = -1;
    }
    if (report.audio.verified == verifiedAudio &&
        report.audio.languages.count(preferences.preferredAudio))
      audio = TrackScore(report.audio, preferences.preferredAudio);
    subtitles = std::max(subtitles, TrackScore(report.subtitles, "eng"));
    resolution = std::max(resolution, report.resolution);
    if (!report.codec.empty())
      codecFactor = std::max(codecFactor, CodecFactor(report.codec));
    source = std::max(source, report.source);
    supportedHdr |= IsHdr(report.hdr) && hdrFormats && hdrFormats->count(report.hdr);
    result.sort[0] =
        std::max(result.sort[0], SortPreference(preferences.resolutionOrder, report.resolution));
    result.sort[1] = std::max(result.sort[1], SortPreference(preferences.codecOrder, report.codec));
    result.sort[2] =
        std::max(result.sort[2], SortPreference(preferences.sourceOrder, report.source));
    result.sort[3] = std::max(result.sort[3], SortPreference(preferences.hdrOrder, report.hdr));
  }
  if (!matched || !available)
    return std::nullopt;

  if (device.hardware == Hardware::Pi3)
  {
    result.unknownFormat = !resolution || codecFactor == 0.0;
    if (preferences.resolutionOrder.empty())
      result.sort[0] = resolution;
  }

  if (file.identity.tier == Tier::Remote)
  {
    if ((!size.bytes && !preferences.allowUnknownSize) ||
        (preferences.maxStreamBytes && size.bytes > preferences.maxStreamBytes))
      return std::nullopt;

    const double minutes = title.runtime.count();
    if (size.bytes && std::isfinite(minutes) && minutes > 0.0)
    {
      constexpr double BYTES_PER_MB = 1000000.0;
      const double bytesPerMinute = static_cast<double>(size.bytes) / minutes;
      if (preferences.maxStreamBitsPerSecond &&
          bytesPerMinute * 8.0 / 60.0 > static_cast<double>(preferences.maxStreamBitsPerSecond))
        return std::nullopt;

      result.ranked.mbPerMinute = bytesPerMinute / BYTES_PER_MB;
      result.ranked.sizeScore = SizeScore(*result.ranked.mbPerMinute, preferences.profile, title,
                                          resolution, codecFactor ? codecFactor : 1.0, source);
      if (size.kind == SizeKind::Estimate)
        result.ranked.sizeScore *= 0.5;
    }
  }

  if (file.routes.size() > 1)
  {
    const std::set<ResolverRoute> routes(file.routes.begin(), file.routes.end());
    file.routes.assign(routes.begin(), routes.end());
  }
  for (const auto& route : file.routes)
    result.sort[4] =
        std::max(result.sort[4], SortPreference(preferences.providerOrder, route.provider));

  // Prefer an audio match over subtitles alone. Keep other languages playable.
  result.tracks = {audio, subtitles};
  result.quality = result.ranked.sizeScore + (source >= Source::BluRay ? 0.15 : 0.0) +
                   (supportedHdr ? 0.1 : 0.0);
  result.ranked.file = std::move(file);
  return result;
}
} // namespace

bool CompatibleSource(const FileCandidate& file, Hardware hardware)
{
  if (hardware != Hardware::Pi3)
    return true;

  // Frame rate and resolution may come from different reports of the same member.
  unsigned int resolution = 0;
  double frameRate = 0.0;
  for (const auto& report : file.evidence)
  {
    resolution = std::max(resolution, report.resolution);
    frameRate = std::max(frameRate, report.frameRate);
    if (resolution > 1080 || report.bitDepth > 8 ||
        !SupportsVideo(hardware, 0, resolution, frameRate, report.bitDepth, IsHdr(report.hdr),
                       !report.codec.empty() && report.codec != "h264"))
      return false;
  }
  return true;
}

bool CompatibleVideo(const VideoStreamInfo& video, Hardware hardware)
{
  return !video.valid ||
         SupportsVideo(hardware, video.width, video.height, video.frameRate, video.bitDepth,
                       video.hdrType != StreamHdrType::HDR_TYPE_NONE,
                       !video.codecName.empty() && video.codecName != "h264");
}

bool FileIdentity::operator<(const FileIdentity& other) const
{
  return std::tie(tier, torrentHash, member) <
         std::tie(other.tier, other.torrentHash, other.member);
}

bool ResolverRoute::operator<(const ResolverRoute& other) const
{
  return std::tie(provider, torrentId, fileId) <
         std::tie(other.provider, other.torrentId, other.fileId);
}

void RetryBudget::Start(PlaybackClock::time_point now)
{
  deadline = std::min(deadline, now + RETRY_TIME);
}

bool RetryBudget::CanTry(PlaybackClock::time_point now) const
{
  return attempts < MAX_SOURCE_ATTEMPTS && now < deadline;
}

void PlaybackHistory::CoolRoute(int profile, const ResolverRoute& route, PlaybackClock::time_point now)
{
  for (auto it = m_cooldowns.begin(); it != m_cooldowns.end();)
    it = now >= it->second ? m_cooldowns.erase(it) : std::next(it);
  m_cooldowns[{profile, route}] = now + ROUTE_COOLDOWN;
}

bool PlaybackHistory::RouteCoolingDown(int profile,
                                      const ResolverRoute& route,
                                      PlaybackClock::time_point now)
{
  const auto cooldown = m_cooldowns.find({profile, route});
  return cooldown != m_cooldowns.end() && now < cooldown->second;
}

std::string StableFileKey(const FileIdentity& identity)
{
  using KODI::UTILITY::CDigest;
  const auto prefix = identity.tier == Tier::Local ? "local:" : "torrent:";
  return CDigest::Calculate(CDigest::Type::SHA256,
                           prefix + identity.torrentHash + ':' + identity.member);
}

std::string LastWorkingFile(const Title& title)
{
  std::string filename = title.key;
  StringUtils::Replace(filename, ':', '-');
  XFILE::CFile file;
  std::string key(64, '\0');
  if (file.Open(std::string(ROOT) + "working/" + filename) &&
      file.GetLength() == static_cast<int64_t>(key.size()) &&
      file.Read(key.data(), key.size()) == static_cast<ssize_t>(key.size()))
    return key;
  return {};
}

void RememberWorkingFile(const Title& title, const std::string& key)
{
  std::string filename = title.key;
  StringUtils::Replace(filename, ':', '-');
  if (!WriteState(std::string(ROOT) + "working/" + filename, key))
    CLog::Log(LOGWARNING, "Appliance: could not save last working file");
}

void PreferWorkingFile(std::vector<RankedFile>& files, const std::string& key)
{
  if (key.empty())
    return;
  const auto match = std::find_if(files.begin(), files.end(), [&key](const RankedFile& file)
                                  { return StableFileKey(file.file.identity) == key; });
  if (match != files.end())
    std::rotate(files.begin(), match, std::next(match));
}

FileSize FileSize::FromMemberBytes(const CVariant& value)
{
  const uint64_t bytes = value.isUnsignedInteger() || (value.isInteger() && value.asInteger() > 0)
                             ? value.asUnsignedInteger()
                             : 0;
  return bytes ? FileSize{SizeKind::Exact, bytes} : FileSize{};
}

std::vector<RankedFile> RankFiles(std::vector<FileCandidate> candidates,
                                  const TitleContext& title,
                                  const SelectionPreferences& preferences,
                                  const DeviceCapabilities& device)
{
  std::set<FileIdentity> skipped;
  for (auto identity : preferences.skipped)
  {
    if (NormalizeIdentity(identity))
      skipped.insert(std::move(identity));
  }

  // Merge into the first report in the owned input. Keep its address in encounter
  // order so equally ranked local copies still retain their original priority.
  std::map<FileIdentity, FileCandidate*> first;
  std::vector<FileCandidate*> merged;
  merged.reserve(candidates.size());
  for (auto& candidate : candidates)
  {
    if (!NormalizeIdentity(candidate.identity) || skipped.count(candidate.identity))
      continue;
    const auto [position, inserted] = first.try_emplace(candidate.identity, &candidate);
    if (inserted)
    {
      merged.push_back(&candidate);
      continue;
    }
    auto& file = *position->second;
    if (file.torrentName.empty())
      file.torrentName = std::move(candidate.torrentName);
    file.routes.insert(file.routes.end(), std::make_move_iterator(candidate.routes.begin()),
                       std::make_move_iterator(candidate.routes.end()));
    file.evidence.insert(file.evidence.end(), std::make_move_iterator(candidate.evidence.begin()),
                         std::make_move_iterator(candidate.evidence.end()));
  }

  std::vector<OrderedFile> ordered;
  ordered.reserve(merged.size());
  for (auto* file : merged)
  {
    if (auto eligible = Evaluate(std::move(*file), title, preferences, device))
      ordered.push_back(std::move(*eligible));
  }
  std::stable_sort(ordered.begin(), ordered.end(),
                   [](const auto& left, const auto& right)
                   {
                     const auto& a = left.ranked.file.identity;
                     const auto& b = right.ranked.file.identity;
                     if (a.tier != b.tier)
                       return a.tier < b.tier;
                     if (left.unknownFormat != right.unknownFormat)
                       return !left.unknownFormat;
                     if (left.tracks != right.tracks)
                       return left.tracks > right.tracks;
                     if (a.tier == Tier::Local && left.sort != right.sort)
                       return left.sort > right.sort;
                     if (left.quality != right.quality)
                       return left.quality > right.quality;
                     if (left.sort != right.sort)
                       return left.sort > right.sort;
                     return a.tier == Tier::Remote && a < b;
                   });

  std::vector<RankedFile> result;
  result.reserve(ordered.size());
  for (auto& file : ordered)
    result.push_back(std::move(file.ranked));
  return result;
}

namespace
{
// Kodi also treats release tags like [Bluray-720p] and [DTS-HD] as generic
// identifiers. Only a catalog namespace can supply or contradict a media ID.
std::pair<std::string, std::string> CatalogIdentifier(const std::string& name)
{
  static const std::regex identifier(
      R"([\{\[](tmdb|imdb|tvdb|tvmaze)(?:id)?[ :=-]+(\w+)[\}\]])", std::regex::icase);
  std::smatch match;
  if (std::regex_search(name, match, identifier))
    return {StringUtils::ToLower(match[1].str()), match[2].str()};
  return {};
}

const std::regex& SeasonFolderPattern()
{
  static const std::regex pattern(
      R"((?:(.*?)[ ._-]+)?(?:s(?:eason)?[ ._-]*([0-9]{1,2})|specials)(?:[ ._-]+complete)?)",
      std::regex::icase);
  return pattern;
}

std::string VideoStem(const std::string& path)
{
  const auto name = URIUtils::GetFileName(path);
  return StringUtils::ToLower(name.substr(0, name.rfind('.')));
}
} // namespace

LocalTitle ParseLocalTitle(std::string stem)
{
  if (stem.empty() || stem.size() > 255)
    return {};
  // Strip leading release groups before Kodi's greedy bracket cleaner. A
  // leading tag otherwise swallows the movie when the quality is bracketed too.
  static const std::regex group(R"(^(?:\[[^\]]+\][ ._-]*)+)");
  static const std::regex edition(R"(\{edition-[^}]*\})", std::regex::icase);
  stem = std::regex_replace(stem, group, "");
  stem = std::regex_replace(stem, edition, "");
  LocalTitle result;
  std::string display;
  CUtil::CleanString(stem + ".mkv", result.name, display, result.year, true);
  result.name = TitleWords(result.name);
  result.name = result.name.substr(0, ReleaseSuffix(result.name));
  static const std::regex cut(R"( (?:directors cut|theatrical cut|final cut|extended edition)$)");
  result.name = std::regex_replace(result.name, cut, "");
  return result;
}

std::optional<LocalEpisode> ParseLocalEpisode(const std::string& path, const std::string& folder)
{
  auto stem = URIUtils::GetFileName(path);
  if (stem.empty() || stem.size() > 255)
    return {};
  stem = stem.substr(0, stem.rfind('.'));
  auto directory = URIUtils::GetDirectory(path);
  URIUtils::RemoveSlashAtEnd(directory);
  std::string parent = URIUtils::GetFileName(directory);
  std::smatch match;
  int folderSeason = -1;
  if (std::regex_match(parent, match, SeasonFolderPattern()))
  {
    folderSeason = match[2].matched ? std::stoi(match[2].str()) : 0;
    if (match[1].matched)
      parent = match[1].str();
    else if (!URIUtils::PathEquals(directory, folder, true))
    {
      auto seriesDirectory = URIUtils::GetDirectory(directory);
      URIUtils::RemoveSlashAtEnd(seriesDirectory);
      parent = URIUtils::GetFileName(seriesDirectory);
    }
    else
      parent.clear();
  }

  static const std::regex marker(
      R"((?:^|[ ._-])(?:s(?:eason)?[ ._-]*([0-9]{1,2})[ ._-]*e(?:p(?:isode)?)?[ ._-]*)"
      R"(|([0-9]{1,2})x)([0-9]{1,3})(?=[ ._\-\[\(\{]|e[0-9]|$))",
      std::regex::icase);
  static const std::regex number(R"(^(?:e(?:p(?:isode)?)?[ ._-]*)?([0-9]{1,3})(?=[ ._-]|$))",
                                 std::regex::icase);
  LocalEpisode result;
  if (std::regex_search(stem, match, marker))
  {
    result.season = std::stoi(match[1].matched ? match[1].str() : match[2].str());
    result.episode = std::stoi(match[3].str());
    result.series = match.prefix().str();
    StringUtils::Trim(result.series, " ._-");
  }
  else if (folderSeason >= 0)
  {
    result.season = folderSeason;
    if (std::regex_search(stem, match, number))
      result.episode = std::stoi(match[1].str());
  }
  else
    return {};

  if (result.series.empty())
    result.series = parent;
  StringUtils::Replace(result.series, '.', ' ');
  StringUtils::Replace(result.series, '_', ' ');
  if (result.episode > 0)
  {
    // Never attach a multi-episode file or a trailing episode ID to a single
    // catalog episode on the basis of the first marker.
    static const std::regex range(R"(^(?:e?[0-9]{1,3}|s[0-9]+e[0-9]+)(?: |$))");
    const auto rest = match.suffix().str();
    if ((folderSeason >= 0 && folderSeason != result.season) ||
        std::regex_search(Words(rest), range) || std::regex_search(rest, marker) ||
        !CatalogIdentifier(rest).first.empty())
      result.episode = -1;
  }
  return result;
}

namespace
{
Title GetTitle(const CFileItem& item, const std::string& library)
{
  if (item.m_bIsFolder)
    return {};

  const std::string& path = item.IsVideoDb() && item.HasVideoInfoTag()
                                ? item.GetVideoInfoTag()->m_strFileNameAndPath
                                : item.GetPath();
  const std::string translated = URIUtils::GetRealPath(CSpecialProtocol::TranslatePath(path));
  if (!URIUtils::PathHasParent(translated,
                               URIUtils::GetRealPath(CSpecialProtocol::TranslatePath(library))))
    return {};

  static const std::regex name(
      R"((movie|episode)-tmdb-([1-9][0-9]*)(?:\.(s[0-9]{2}e[0-9]{2,3}))?\.mkv)", std::regex::icase);
  const std::string filename = URIUtils::GetFileName(path);
  std::smatch match;
  if (!std::regex_match(filename, match, name))
    return {};

  std::string type = match[1].str();
  std::string episode = match[3].str();
  StringUtils::ToLower(type);
  StringUtils::ToLower(episode);
  if ((type == "episode") != !episode.empty())
    return {};
  return {path, type + ":tmdb:" + match[2].str(), episode};
}

std::string IndexPath(const std::string& root, const Title& title)
{
  std::string name = title.key;
  StringUtils::Replace(name, ':', '-');
  return root + "index/" + name + ".json";
}

} // namespace

CVariant LoadIndexEntry(const Title& title, const std::string& root)
{
  CVariant entry = ReadJson(IndexPath(root, title));
  if (!entry.isObject())
  {
    const CVariant legacy = ReadJson(root + "index.json");
    entry = legacy[title.key];
  }
  if (!entry.isObject() || entry["episode"].asString() != title.episode ||
      entry["title"].asString().size() > 255 || entry["query"].asString().size() > 255)
    return {};
  return entry;
}

namespace
{
std::string LocalPath(const CVariant& item)
{
  return item.isObject() ? item["path"].asString() : item.asString();
}

std::map<std::string, std::string> FindAnchors(const std::string& library)
{
  std::map<std::string, std::string> paths;
  CFileItemList anchors;
  if (XFILE::CDirectory::Exists(library))
    CUtil::GetRecursiveListing(library, anchors, ".mkv");
  for (const auto& anchor : anchors)
  {
    const auto title = GetTitle(*anchor, library);
    if (!title.key.empty())
      paths.emplace(title.key, title.path);
  }
  return paths;
}

bool ValidTmdbId(const std::string& id)
{
  return !id.empty() && id.size() <= 20 && id.front() != '0' &&
         id.find_first_not_of("0123456789") == std::string::npos;
}

bool LoadNfo(const std::string& text, CVideoInfoTag& tag, const char* type)
{
  CXBMCTinyXML document;
  return !text.empty() && document.Parse(text) && document.RootElement() &&
         StringUtils::EqualsNoCase(document.RootElement()->ValueStr(), type) &&
         tag.Load(document.RootElement()) && !tag.m_strTitle.empty() && tag.m_strTitle.size() <= 255 &&
         ValidTmdbId(tag.GetUniqueID("tmdb"));
}

// Synthesize metadata only in the private index. A TV filename can contain a
// series ID, which must never be interpreted as an episode or movie ID.
std::string MovieNfoFromFilename(const std::string& name)
{
  const auto [provider, id] = CatalogIdentifier(name);
  if (provider != "tmdb" || !ValidTmdbId(id))
    return {};

  static const std::regex episode(R"((?:^|[^a-z0-9])(?:s[0-9]+|[0-9]+x[0-9]+|season[ ._-]*[0-9]+))",
                                  std::regex::icase);
  if (std::regex_search(name, episode))
    return {};

  std::string title, titleAndYear, year;
  CUtil::CleanString(name, title, titleAndYear, year, true);
  if (title.empty() || title.size() > 255 || year.empty())
    return {};

  CVideoInfoTag movie;
  movie.SetTitle(title);
  movie.SetUniqueID(id, "tmdb", true);
  movie.SetYear(StringUtils::ToUint32(year));
  CXBMCTinyXML document;
  TiXmlPrinter printer;
  if (!movie.Save(&document, "movie", false) || !document.Accept(&printer))
    return {};
  return printer.CStr();
}

bool CacheSeriesResponse(const std::string& root,
                         int showId,
                         int season,
                         const CVariant& response);

// Serialize Home feed and recommendation transfers, including a cancelled
// transfer that has not yet returned from curl. Interactive work bypasses this.
std::mutex backgroundCatalog;

HttpReply CatalogRequest(std::string route,
                         const std::atomic_bool& cancelled,
                         bool& configured)
{
  const auto fetch = [&](const std::string& url, const std::string& header = {})
  { return Request(url, cancelled, header, {}, nullptr, 5000, MAX_RESPONSE); };
  // Include keywords in detail responses for both browsing and local scans.
  static const std::regex detail(R"(/(tv|movie)/[0-9]+)");
  if (std::regex_match(route, detail))
    route += "?append_to_response=keywords";
  configured = true;
  const std::string fixture = LoadProviders()["catalogFixture"].asString();
  const CURL url(fixture);
  if (url.IsProtocol("http") && url.GetHostName() == "127.0.0.1")
    return fetch(fixture + "/3" + route);

  std::string credential = ReadState("special://xbmc/system/appliance-tmdb-token");
  StringUtils::Trim(credential);
  if (credential.empty())
    credential = CEnvironment::getenv("TMDB_API_KEY");
  if (credential.empty())
  {
    configured = false;
    return {};
  }
  const std::string endpoint = "https://api.themoviedb.org/3" + route;
  if (credential.size() == 32 &&
      credential.find_first_not_of("0123456789abcdefABCDEF") == std::string::npos)
    return fetch(endpoint + (route.find('?') == std::string::npos ? "?" : "&") +
                 "api_key=" + credential);
  return fetch(endpoint, "Authorization: Bearer " + credential);
}

CVariant CatalogJson(const HttpReply& reply)
{
  CVariant json;
  if (reply.status != 200 || !CJSONVariantParser::Parse(reply.body, json))
    return {};
  return json;
}

// A scan can encounter hundreds of episodes of the same show. Reuse search
// and season responses within this scan, and stop querying an offline catalog.
class FolderCatalog
{
public:
  struct Match
  {
    CVariant details;
    CVariant series;
  };

  Match Lookup(const std::string& path,
               const std::optional<LocalEpisode>& episode,
               bool singleMovieFolder)
  {
    if (!m_enabled)
      return {};
    std::string name = URIUtils::GetFileName(path);
    URIUtils::RemoveExtension(name);
    if (name.empty() || name.size() > 255)
      return {};
    const auto stem = Words(name);
    static const std::regex clip(R"((^| )(sample|trailer|preview|featurette)( |$))");
    if (std::regex_search(stem, clip))
      return {};

    if (episode)
    {
      if (episode->series.empty() || episode->episode <= 0)
        return {};
      name = episode->series;
    }
    else
    {
      // Never treat the series ID on a pack as a movie ID.
      static const std::regex showMarker(R"((?:^| )(?:s[0-9]+|[0-9]+x[0-9]+|season *[0-9]+))");
      if (std::regex_search(stem, showMarker))
        return {};
    }
    const auto [provider, id] = CatalogIdentifier(name);
    CVariant result;
    if (provider == "imdb")
    {
      static const std::regex imdb(R"(tt[0-9]{7,10})");
      if (!std::regex_match(id, imdb))
        return {};
      const auto& response = Fetch("/find/" + id + "?external_source=imdb_id");
      const auto& rows = response[episode ? "tv_results" : "movie_results"];
      if (!rows.isArray() || rows.size() != 1 || ReadId(rows[0]["id"]) <= 0)
        return {};
      result = rows[0];
    }
    else if (!provider.empty())
    {
      if (provider != "tmdb" || !ValidTmdbId(id))
        return {};
      result = Fetch(std::string(episode ? "/tv/" : "/movie/") + id,
                     episode && id.size() <= 9 ? std::stoi(id) : 0);
      if (std::to_string(ReadId(result["id"])) != id)
        return {};
    }
    else
    {
      const auto file = ParseLocalTitle(name);
      result = Search(file, episode.has_value());
      // A dedicated movie directory often has a cleaner title than a release
      // filename. Never use a collection root, bonus clip or conflicting year.
      if (!result.isObject() && !episode && singleMovieFolder && m_enabled)
      {
        const auto parent = ParseLocalTitle(
            URIUtils::GetFileOrFolderName(URIUtils::GetDirectory(path)));
        if (!parent.year.empty() && (file.year.empty() || file.year == parent.year) &&
            (file.name != parent.name || file.year.empty()))
          result = Search(parent, false);
      }
    }
    if (!result.isObject() || !episode)
      return {result, {}};

    const auto showId = ReadId(result["id"]);
    const int season = episode->season;
    const int number = episode->episode;
    const auto& response =
        Fetch(StringUtils::Format("/tv/{}/season/{}", showId, season),
              showId > 0 && showId <= 999999999 ? static_cast<int>(showId) : 0, season);
    const auto& episodes = response["episodes"];
    if (episodes.isArray())
    {
      for (auto it = episodes.begin_array(); it != episodes.end_array(); ++it)
        if (ReadId((*it)["season_number"]) == season && ReadId((*it)["episode_number"]) == number)
        {
          auto details = *it;
          details["season_poster_path"] = response["poster_path"];
          return {details, result};
        }
    }
    return {};
  }

private:
  CVariant Search(const LocalTitle& query, bool episode)
  {
    const auto& [title, year] = query;
    CVariant result;
    if (title.empty() || title.size() > 255)
      return {};
    std::string route = std::string(episode ? "/search/tv" : "/search/movie") +
                        "?query=" + CURL::Encode(title);
    if (!year.empty())
      route += std::string(episode ? "&first_air_date_year=" : "&primary_release_year=") + year;
    // A broad query can span more than the response cache holds. Reuse the
    // winning show across consecutive episodes even when those pages evict it.
    if (route == m_lastSearch.first)
      return m_lastSearch.second;

    int64_t pages = 1;
    for (int page = 1; page <= pages; ++page)
    {
      const auto& response = Fetch(page == 1 ? route : route + "&page=" + std::to_string(page));
      const auto& rows = response["results"];
      if (!rows.isArray() || response["page"].asInteger(page) != page)
        return {};
      if (page == 1)
        pages = std::min<int64_t>(500, response["total_pages"].asInteger(1));

      for (auto it = rows.begin_array(); it != rows.end_array(); ++it)
      {
        const auto& row = *it;
        if (ReadId(row["id"]) <= 0 ||
            (TitleWords(row[episode ? "name" : "title"].asString()) != title &&
             TitleWords(row[episode ? "original_name" : "original_title"].asString()) != title) ||
            (!year.empty() &&
             row[episode ? "first_air_date" : "release_date"].asString().substr(0, 4) != year))
          continue;
        // Keep TMDb's search order when popularity is tied or unavailable.
        if (!result.isObject() || row["popularity"].asDouble() > result["popularity"].asDouble())
          result = row;
      }
    }
    m_lastSearch = {route, result};
    return result;
  }

  const CVariant& Fetch(const std::string& route, int showId = 0, int season = -1)
  {
    if (const auto it = m_cache.find(route); it != m_cache.end())
      return it->second;
    if (m_cache.size() >= 16)
      m_cache.clear();
    const auto root = CSpecialProtocol::TranslatePath(ROOT);
    // Only the background scan waits. Never sleep with the index locked or
    // hold up an interactive search. Stop online work after a sustained outage,
    // but keep indexing local NFOs and retain unmatched files for a rescan.
    auto& response = m_cache[route];
    for (int attempt = 0; attempt < 3; ++attempt)
    {
      bool configured;
      const auto reply = CatalogRequest(route, std::atomic_bool{false}, configured);
      if (!configured || reply.status == 401 || reply.status == 403)
      {
        m_enabled = false;
        break;
      }
      if (reply.status != 0 && reply.status != 408 && reply.status != 429 && reply.status < 500)
      {
        m_failures = 0;
        response = CatalogJson(reply);
        break;
      }
      if (reply.retryAfter > 10 || attempt == 2)
      {
        if (reply.retryAfter > 10 || reply.status == 429 || ++m_failures >= 2)
          m_enabled = false;
        break;
      }
      std::this_thread::sleep_for(
          std::chrono::seconds(std::max<curl_off_t>(1 << attempt, reply.retryAfter)));
    }
    if (showId > 0)
      CacheSeriesResponse(root, showId, season, response);
    if (season >= 0)
      IdentifyUniqueAirDates(response);
    return response;
  }

  bool m_enabled{!IsLocalOnly()};
  int m_failures{0};
  std::pair<std::string, CVariant> m_lastSearch;
  std::map<std::string, CVariant> m_cache;
};

// The caller holds titleIndexMutex. Share a scan's anchor map instead of
// recursively enumerating the entire private library for every new episode.
std::shared_ptr<CFileItem> StoreCatalogTitle(const CVariant& details,
                                            const CVariant& series,
                                            const std::string& root,
                                            std::map<std::string, std::string>& anchors,
                                            std::pair<int, std::string>* storedShow = nullptr);

bool SaveDocument(const std::string& path, const CVariant& document)
{
  std::string json;
  return CJSONVariantWriter::Write(document, json, true) && json.size() <= MAX_RESPONSE &&
         WriteState(path, json);
}

void AttachLocalCopy(CVariant& entry,
                     const std::string& folder,
                     const std::string& path,
                     const std::string& added = {})
{
  auto& local = entry["local"];
  if (!local.isArray())
    local = CVariant(CVariant::VariantTypeArray);
  auto existing = std::find_if(local.begin_array(), local.end_array(),
                               [&](const CVariant& item) { return LocalPath(item) == path; });
  if (existing == local.end_array())
  {
    CVariant copy;
    copy["path"] = path;
    copy["format"] = URIUtils::GetFileName(path);
    copy["added"] = added.empty() ? CDateTime::GetCurrentDateTime().GetAsDBDateTime() : added;
    local.push_back(copy);
    existing = std::prev(local.end_array());
  }
  else if (!existing->isObject())
  {
    CVariant copy;
    copy["path"] = path;
    *existing = std::move(copy);
  }
  auto& folders = (*existing)["folders"];
  if (!folders.isArray())
    folders = CVariant(CVariant::VariantTypeArray);
  if (std::none_of(folders.begin_array(), folders.end_array(),
                   [&](const CVariant& source) { return source.asString() == folder; }))
    folders.push_back(folder);
}

bool AddLocalCopy(const std::string& root,
                  const Title& title,
                  const std::string& folder,
                  const std::string& path,
                  CVariant entry)
{
  AttachLocalCopy(entry, folder, path);
  entry["episode"] = title.episode;
  return SaveDocument(IndexPath(root, title), entry);
}

// A path still on disk only supersedes its old match after a successful
// reassignment. A failed catalog request must not detach an existing copy.
bool StaleCopy(const std::string& key,
               const CVariant& copy,
               const std::map<std::string, std::string>& scanned)
{
  const auto file = scanned.find(LocalPath(copy));
  return file == scanned.end() || (!file->second.empty() && file->second != key);
}

// Only drop this folder's ownership. Retain overlapping sources, title
// anchors, manual watch state and bookmarks when the last copy disappears.
bool RemoveFolderCopies(const std::string& root,
                        const Title& title,
                        const std::string& folder,
                        const std::map<std::string, std::string>& scanned)
{
  CVariant entry = ReadJson(IndexPath(root, title));
  const auto& copies = std::as_const(entry)["local"];
  if (!copies.isArray())
    return true;
  bool changed = false;
  CVariant retained(CVariant::VariantTypeArray);
  for (auto it = copies.begin_array(); it != copies.end_array(); ++it)
  {
    CVariant copy = *it;
    if (copy.isMember("folders") && StaleCopy(title.key, copy, scanned))
    {
      auto& owners = copy["folders"];
      for (unsigned int i = 0; i < owners.size(); ++i)
      {
        if (owners[i].asString() == folder)
        {
          owners.erase(i);
          changed = true;
          break;
        }
      }
      if (owners.empty())
        continue;
    }
    retained.push_back(copy);
  }
  if (!changed)
    return true;
  entry["local"] = std::move(retained);
  return SaveDocument(IndexPath(root, title), entry);
}
} // namespace

Title GetTitle(const CFileItem& item)
{
  return GetTitle(item, std::string(ROOT) + "library/");
}

CVariant LoadIndexEntry(const Title& title)
{
  return LoadIndexEntry(title, ROOT);
}

namespace
{
bool ExpiredCatalogFile(const std::filesystem::path& path)
{
  namespace fs = std::filesystem;
  std::error_code ec;
  return fs::is_regular_file(fs::symlink_status(path, ec)) &&
         fs::last_write_time(path, ec) < fs::file_time_type::clock::now() - std::chrono::hours(24) &&
         !ec;
}

struct CatalogCandidates
{
  const PlaybackClock::time_point started{PlaybackClock::now()};
  std::string root;
  CFileItemList titles;
  std::map<int, std::string> series;
  std::set<std::string> retainedShows;
  std::vector<std::pair<std::string, std::string>> cache;
};

std::shared_ptr<CatalogCandidates> FindExpiredCatalog(const std::string& root)
{
  CVideoDatabase database;
  CFileItemList movies, episodes, shows;
  if (!database.Open() || !database.GetMoviesNav("videodb://movies/titles/", movies) ||
      !database.GetEpisodesNav("videodb://tvshows/titles/-1/-1/", episodes) ||
      !database.GetTvShowsNav("videodb://tvshows/titles/", shows))
    return {};

  auto result = std::make_shared<CatalogCandidates>();
  result->root = root;
  for (const auto& show : shows)
  {
    const auto* tag = show->GetVideoInfoTag();
    if (URIUtils::PathHasParent(CSpecialProtocol::TranslatePath(tag->m_strPath), root + "library/"))
      result->series[tag->m_iDbId] = tag->GetUniqueID("tmdb");
  }
  for (const auto* items : {&movies, &episodes})
  {
    for (const auto& item : *items)
    {
      const auto title = GetTitle(*item, root + "library/");
      if (title.key.empty())
        continue;
      const auto* tag = item->GetVideoInfoTag();
      const auto& show = result->series[tag->m_iIdShow];
      const auto index = IndexPath(root, title);
      // A missing or malformed index is not evidence that the viewer has
      // no local files. Never probe the actual media share.
      if ((title.episode.empty() || !show.empty()) && !tag->GetPlayCount() &&
          tag->GetResumePoint().timeInSeconds <= 0 && ExpiredCatalogFile(index))
      {
        const auto entry = ReadJson(index);
        if (entry.isObject() && entry["episode"].isString() &&
            entry["episode"].asString() == title.episode &&
            (!entry.isMember("local") || (entry["local"].isArray() && entry["local"].empty())) &&
            database.GetSingleValue("bookmark", "COUNT(*)", "idFile=" + std::to_string(tag->m_iFileId)) == "0")
        {
          result->titles.Add(item);
          continue;
        }
      }
      if (!show.empty())
        result->retainedShows.insert(show);
    }
  }

  // Browsing a series stores JSON even when no episode was ever opened.
  static const std::regex pattern(R"(tv-([1-9][0-9]*)(?:-season-[0-9]+)?\.json)");
  CFileItemList cache;
  if (XFILE::CDirectory::Exists(root + "catalog/") &&
      XFILE::CDirectory::GetDirectory(root + "catalog/", cache, ".json",
                                      XFILE::DIR_FLAG_NO_FILE_DIRS | XFILE::DIR_FLAG_BYPASS_CACHE))
  {
    for (const auto& file : cache)
    {
      std::smatch match;
      const auto name = URIUtils::GetFileName(file->GetPath());
      if (!file->m_bIsFolder && std::regex_match(name, match, pattern) &&
          !result->retainedShows.count(match[1].str()) && ExpiredCatalogFile(file->GetPath()))
        result->cache.emplace_back(match[1].str(), file->GetPath());
    }
  }
  return result;
}
} // namespace

bool PruneCatalog()
{
  namespace fs = std::filesystem;
  const auto profiles = CServiceBroker::GetSettingsComponent()->GetProfileManager();
  if (!profiles->GetCurrentProfile().canWriteDatabases() ||
      profiles->GetMasterProfile().getLockMode() != LOCK_MODE_EVERYONE)
    return true;

  // The GUI thread owns this future. Read the library and indexes on a worker,
  // then recheck the profile, queue, favourites and file ages on idle Home.
  const auto root = CSpecialProtocol::TranslatePath(ROOT);
  static std::future<std::shared_ptr<CatalogCandidates>> pending;
  if (!pending.valid())
  {
    auto job = std::make_shared<std::packaged_task<std::shared_ptr<CatalogCandidates>()>>(
        [root] { return FindExpiredCatalog(root); });
    pending = job->get_future();
    CServiceBroker::GetJobManager()->Submit([job] { (*job)(); });
    return false;
  }
  if (pending.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
    return false;

  auto storage = BACKUP::TryLockStorage();
  std::unique_lock lock(titleIndexMutex, std::try_to_lock);
  if (!storage || !lock)
    return false;
  std::shared_ptr<CatalogCandidates> result;
  try
  {
    result = pending.get();
  }
  catch (const std::exception&)
  {
    CLog::Log(LOGWARNING, "Appliance: catalog cleanup scan interrupted");
    return false;
  }
  if (!result || result->root != root || PlaybackClock::now() - result->started > std::chrono::minutes(5))
    return false;

  std::set<std::string> keep, savedShows;
  // Include older episode shortcuts and remote videodb:// favourites as well
  // as the current Save Show and Save Movie targets.
  const auto protect = [&](CFileItem target)
  {
    if (const int id = SeriesFavoriteId(target.GetPath()); id > 0)
      savedShows.insert(std::to_string(id));
    else
    {
      if (target.IsVideoDb())
        target.LoadDetails();
      keep.insert(GetTitle(target).key);
      if (target.HasVideoInfoTag() && target.GetVideoInfoTag()->m_type == MediaTypeTvShow &&
          !target.GetVideoInfoTag()->GetUniqueID("tmdb").empty())
        savedShows.insert(target.GetVideoInfoTag()->GetUniqueID("tmdb"));
    }
  };
  CFileItemList saved;
  CServiceBroker::GetFavouritesService().GetAll(saved);
  for (const auto& item : saved)
    protect(CFileItem(CFavouritesURL(item->GetPath()).GetTarget(), false));
  const auto& queue = CServiceBroker::GetPlaylistPlayer().GetPlaylist(PLAYLIST::TYPE_VIDEO);
  for (int i = 0; i < queue.size(); ++i)
    protect(*queue[i]);

  constexpr int batch = 64;
  bool more = false;
  CFileItemList stale;
  for (const auto& item : result->titles)
  {
    const auto title = GetTitle(*item);
    const auto& show = result->series[item->GetVideoInfoTag()->m_iIdShow];
    std::error_code ec;
    if (!title.key.empty() && !keep.count(title.key) && !savedShows.count(show) &&
        ExpiredCatalogFile(IndexPath(root, title)) &&
        fs::is_regular_file(fs::symlink_status(title.path, ec)) && fs::file_size(title.path, ec) == 0)
    {
      if (stale.Size() == batch)
      {
        more = true;
        break;
      }
      stale.Add(item);
    }
    else if (!show.empty())
      result->retainedShows.insert(show);
  }

  CVideoDatabase database;
  if (!database.Open() || !database.PruneApplianceTitles(stale))
    return false;
  for (const auto& item : stale)
  {
    const auto title = GetTitle(*item);
    const auto index = IndexPath(root, title);
    if (XFILE::CFile::Delete(title.path))
    {
      XFILE::CFile::Delete(index);
      const auto working = root + "working/" + fs::path(index).stem().string();
      if (XFILE::CFile::Exists(working))
        XFILE::CFile::Delete(working);
    }
  }
  if (more)
    return false;

  int removed = 0;
  for (const auto& [id, path] : result->cache)
  {
    if (!savedShows.count(id) && !result->retainedShows.count(id) && ExpiredCatalogFile(path) &&
        XFILE::CFile::Delete(path) && ++removed == batch)
      return false;
  }
  return true;
}

bool HasDownloadedCopy(const Title& title, std::string* latestAdded)
{
  return HasDownloadedCopyInEntry(LoadIndexEntry(title), latestAdded);
}

bool HasDownloadedCopyInEntry(const CVariant& entry, std::string* latestAdded)
{
  const auto& copies = entry["local"];
  bool found = false;
  for (auto it = copies.begin_array(); it != copies.end_array(); ++it)
  {
    if (LocalPath(*it).empty())
      continue;
    if (!latestAdded)
      return true;
    found = true;
    *latestAdded = std::max(*latestAdded, (*it)["added"].asString());
  }
  return found;
}

CVariant MediaFolders()
{
  return ReadJson(std::string(ROOT) + "folders.json");
}

bool RemoveMediaFolder(const std::string& folder)
{
  std::unique_lock lock(titleIndexMutex);
  const std::string root = ROOT;
  const std::string library = root + "library/";
  auto folders = MediaFolders();
  if (!folders.isMember(folder))
    return false;

  for (const auto& anchor : FindAnchors(library))
  {
    const auto title = GetTitle(CFileItem(anchor.second, false), library);
    if (!RemoveFolderCopies(root, title, folder, {}))
      return false;
  }
  folders.erase(folder);
  if (!SaveDocument(root + "folders.json", folders))
    return false;
  XFILE::READ_ONLY_MEDIA::SetFolders(root, folders);
  return true;
}

bool MatchMediaFile(const std::string& folder,
                    const std::string& path,
                    const Title& title,
                    const Title& previous)
{
  std::unique_lock lock(titleIndexMutex);
  auto folders = MediaFolders();
  if (!folders.isMember(folder) || !IsLocalVideo(path, CURL(path)) ||
      !URIUtils::PathHasParent(path, folder) || title.key.empty())
    return false;

  // An overlapping parent and child folder can own the same path. Reassign
  // only this file, preserving its import date and both titles' history.
  std::set<std::string> owners;
  std::string added;
  for (auto it = folders.begin_map(); it != folders.end_map(); ++it)
  {
    const auto& source = std::as_const(it->second);
    if (source["unmatched"].isMember(path))
    {
      owners.insert(it->first);
      if (source["unmatched"][path].isString())
        added = source["unmatched"][path].asString();
    }
  }
  CVariant old;
  if (!previous.key.empty())
  {
    old = LoadIndexEntry(previous);
    auto& copies = old["local"];
    for (unsigned int i = 0; i < copies.size(); ++i)
    {
      if (LocalPath(copies[i]) != path)
        continue;
      const auto& sources = copies[i]["folders"];
      for (auto it = sources.begin_array(); it != sources.end_array(); ++it)
        owners.insert(it->asString());
      added = copies[i]["added"].asString();
      copies.erase(i);
      break;
    }
  }
  if (!owners.count(folder))
    return false;
  const auto original = LoadIndexEntry(title);
  auto entry = original;
  for (const auto& owner : owners)
  {
    if (!folders.isMember(owner) || !URIUtils::PathHasParent(path, owner))
      return false;
    folders[owner]["manual"][path] = title.key;
    folders[owner]["unmatched"].erase(path);
    AttachLocalCopy(entry, owner, path, added);
  }
  entry["episode"] = title.episode;
  if (!SaveDocument(IndexPath(ROOT, title), entry))
    return false;
  const bool move = !previous.key.empty() && previous.key != title.key;
  if (move && !SaveDocument(IndexPath(ROOT, previous), old))
  {
    SaveDocument(IndexPath(ROOT, title), original);
    return false;
  }
  if (SaveDocument(std::string(ROOT) + "folders.json", folders))
    return true;
  SaveDocument(IndexPath(ROOT, title), original);
  if (move)
  {
    for (const auto& owner : owners)
      AttachLocalCopy(old, owner, path, added);
    SaveDocument(IndexPath(ROOT, previous), old);
  }
  return false;
}

std::optional<std::set<std::string>> ImportMediaFolder(const std::string& folder,
                                                      const std::string& root,
                                                      const ScanProgress& progress)
{
  const std::string library = root + "library/";
  const CURL source(folder);
  if ((!source.GetProtocol().empty() && !source.IsProtocol("smb") && !source.IsProtocol("nfs")) ||
      !CURL::IsFullPath(folder) || !source.GetUserName().empty() || !source.GetPassWord().empty() ||
      URIUtils::PathHasParent(URIUtils::GetRealPath(folder), library))
    return {};

  // CFile::Open checks cached directory contents before opening sidecar NFOs.
  // Invalidate the previous listing and let the scan populate a fresh one.
  const auto cachePath = URIUtils::SubstitutePath(folder);
  g_directoryCache.ClearDirectory(cachePath);
  g_directoryCache.ClearSubPaths(cachePath);
  constexpr int flags = XFILE::DIR_FLAG_NO_FILE_DIRS;
  CFileItemList first;
  int directories = 1;
  if (progress)
    progress(directories, 0);
  if (!XFILE::CDirectory::GetDirectory(folder, first, LOCAL_VIDEO_EXTENSIONS, flags))
    return {};
  CFileItemList files;
  std::vector<std::pair<CFileItemPtr, int>> entries;
  for (const auto& file : first)
    entries.emplace_back(file, 0);
  std::set<std::string> visited{folder};
  bool complete = true;
  while (!entries.empty())
  {
    auto [file, depth] = std::move(entries.back());
    entries.pop_back();
    if (!file->m_bIsFolder)
    {
      // Sidecars must not become movies, count toward scan progress or disable
      // the single-feature parent-folder lookup.
      const auto stem = VideoStem(file->GetPath());
      if (stem != "trailer" && !StringUtils::EndsWith(stem, "-trailer"))
        files.Add(file);
      continue;
    }
    const CURL url(file->GetPath());
    const auto directory = URIUtils::GetRealPath(url.GetWithoutUserDetails());
    // shortcut: bound traversal depth for SMB aliases or symlink loops, lift with stable VFS IDs.
    if (depth >= 32 || !URIUtils::PathHasParent(directory, folder) ||
        URIUtils::PathHasParent(directory, library) || !visited.insert(directory).second)
    {
      complete = false;
      continue;
    }
    CFileItemList children;
    if (progress)
      progress(++directories, 0);
    if (XFILE::CDirectory::GetDirectory(directory, children, LOCAL_VIDEO_EXTENSIONS, flags))
    {
      for (const auto& child : children)
        entries.emplace_back(child, depth + 1);
    }
    else
      complete = false;
  }

  std::unique_lock lock(titleIndexMutex);
  auto anchorPaths = FindAnchors(library);
  CVariant folders = ReadJson(root + "folders.json");
  const bool rescan = folders.isMember(folder);
  auto& sourceRecord = folders[folder];
  std::map<std::string, CVariant> known;
  std::map<std::string, std::string> indexedPaths;
  for (const auto& [key, path] : anchorPaths)
  {
    const auto title = GetTitle(CFileItem(path, false), library);
    const auto& row = known.emplace(key, LoadIndexEntry(title, root)).first->second;
    const auto& copies = row["local"];
    for (auto it = copies.begin_array(); it != copies.end_array(); ++it)
    {
      const auto [existing, inserted] = indexedPaths.emplace(LocalPath(*it), key);
      if (!inserted && existing->second != key)
        existing->second.clear();
    }
  }

  std::map<std::string, size_t> videosPerDirectory;
  for (const auto& file : files)
    ++videosPerDirectory[URIUtils::GetDirectory(file->GetPath())];

  FolderCatalog catalog;
  std::map<std::string, std::string> scanned;
  std::set<std::string> scanPaths;
  int current = 0;
  for (const auto& file : files)
  {
    if (progress)
      progress(++current, files.Size());
    const std::string path = URIUtils::GetRealPath(CURL(file->GetPath()).GetWithoutUserDetails());
    if (file->m_bIsFolder || !IsLocalVideo(path, CURL(path)) ||
        !GetTitle(*file, library).key.empty())
      continue;

    auto& matchedKey = scanned[path];
    std::optional<LocalEpisode> episode;
    const auto manual = std::as_const(sourceRecord)["manual"][path].asString();
    // Reading a sidecar can block on a sleeping NAS. Keep title actions responsive.
    lock.unlock();
    std::string nfo = ReadState(URIUtils::ReplaceExtension(path, ".nfo"));
    lock.lock();
    if (nfo.empty() && manual.empty())
    {
      // A previously indexed copy is still usable when a rescan is offline.
      const auto existing = indexedPaths.find(path);
      if (existing != indexedPaths.end() && !existing->second.empty() &&
          CatalogIdentifier(URIUtils::GetFileName(path)).first.empty())
      {
        const auto title = GetTitle(CFileItem(anchorPaths.at(existing->second), false), library);
        if (AddLocalCopy(root, title, folder, path, LoadIndexEntry(title, root)))
          sourceRecord["unmatched"].erase(path);
        continue;
      }
      if (root != CSpecialProtocol::TranslatePath(ROOT))
        return {};
      // Only send a cleaned title or explicit ID to the catalog. Never hold
      // the shared index lock while waiting for a network response.
      lock.unlock();
      episode = ParseLocalEpisode(path, folder);
      const auto directory = URIUtils::GetDirectory(file->GetPath());
      const auto match = catalog.Lookup(path, episode, videosPerDirectory.at(directory) == 1 &&
                                                       !URIUtils::PathEquals(directory, folder, true));
      lock.lock();
      if (match.details.isObject())
      {
        if (root != CSpecialProtocol::TranslatePath(ROOT))
          return {};
        if (const auto item = StoreCatalogTitle(match.details, match.series, root, anchorPaths))
        {
          const auto matched = GetTitle(*item, library);
          if (!matched.key.empty() &&
              AddLocalCopy(root, matched, folder, path, LoadIndexEntry(matched, root)))
          {
            matchedKey = matched.key;
            sourceRecord["unmatched"].erase(path);
            continue;
          }
        }
      }
      if (!episode)
        nfo = MovieNfoFromFilename(URIUtils::GetFileName(path));
    }
    CVideoInfoTag tag;
    CVideoInfoTag show;
    Title title;
    CVariant entry;
    std::string showNfo;
    if (!manual.empty() && anchorPaths.count(manual))
      title = GetTitle(CFileItem(anchorPaths.at(manual), false), library);
    else if (LoadNfo(nfo, tag, "movie"))
    {
      const std::string id = tag.GetUniqueID("tmdb");
      const std::string key = "movie:tmdb:" + id;
      const auto anchor = anchorPaths.emplace(key, library + "movies/movie-tmdb-" + id + ".mkv");
      title = {anchor.first->second, key, {}};
    }
    else if (LoadNfo(nfo, tag, "episodedetails") && tag.m_iSeason >= 0 && tag.m_iSeason <= 99 &&
             tag.m_iEpisode > 0 && tag.m_iEpisode <= 999)
    {
      for (std::string dir = URIUtils::GetDirectory(path);
           URIUtils::PathHasParent(dir, folder) || URIUtils::PathEquals(dir, folder, true);
           dir = URIUtils::GetParentPath(dir))
      {
        lock.unlock();
        showNfo = ReadState(dir + "tvshow.nfo");
        lock.lock();
        if (LoadNfo(showNfo, show, "tvshow") || URIUtils::PathEquals(dir, folder, true))
          break;
      }
      if (ValidTmdbId(show.GetUniqueID("tmdb")))
      {
        const std::string id = tag.GetUniqueID("tmdb");
        const std::string key = "episode:tmdb:" + id;
        const std::string marker = StringUtils::Format("s{:02}e{:02}", tag.m_iSeason, tag.m_iEpisode);
        const std::string showPath = library + "shows/tv-tmdb-" + show.GetUniqueID("tmdb") + "/";
        const auto anchor = anchorPaths.emplace(key, showPath + "episode-tmdb-" + id + "." +
                                                         marker + ".mkv");
        title = GetTitle(CFileItem(anchor.first->second, false), library);
      }
    }
    else if (nfo.empty() && manual.empty() && (!episode || episode->episode > 0) &&
             CatalogIdentifier(URIUtils::GetFileName(path)).first.empty())
    {
      CVariant evidence;
      evidence["name"] = path;
      for (const auto& [key, row] : known)
      {
        if (!MatchesFile(evidence, row))
          continue;
        if (!title.key.empty())
        {
          title = {};
          break;
        }
        title = GetTitle(CFileItem(anchorPaths.at(key), false), library);
      }
    }
    if (title.key.empty())
    {
      // Older profiles used true here. Preserve known dates across rescans.
      auto& added = sourceRecord["unmatched"][path];
      if (added.isNull())
        added = CDateTime::GetCurrentDateTime().GetAsDBDateTime();
      continue;
    }
    entry = LoadIndexEntry(title, root);
    if (entry["title"].asString().empty() && !tag.m_strTitle.empty())
      entry["title"] = tag.m_strTitle;
    if (!show.m_strTitle.empty())
    {
      entry["seriesId"] = "tmdb:" + show.GetUniqueID("tmdb");
      if (entry["query"].asString().empty())
        entry["query"] = show.m_strTitle;
    }
    if (!AddLocalCopy(root, title, folder, path, entry))
      continue;
    matchedKey = title.key;
    sourceRecord["unmatched"].erase(path);
    const std::string anchorNfo = URIUtils::ReplaceExtension(title.path, ".nfo");
    if ((!nfo.empty() && manual.empty() && !XFILE::CFile::Exists(anchorNfo) && !WriteState(anchorNfo, nfo)) ||
        (!XFILE::CFile::Exists(title.path) && !WriteState(title.path, "")))
      continue;
    if (title.episode.empty())
      scanPaths.insert(URIUtils::GetDirectory(title.path));
    else
    {
      const std::string showPath = URIUtils::GetDirectory(title.path) + "tvshow.nfo";
      if (!showNfo.empty() && !XFILE::CFile::Exists(showPath) && !WriteState(showPath, showNfo))
        continue;
      scanPaths.insert(library + "shows/");
    }
  }
  // An unreachable subtree is not evidence of deletion. Still import new
  // files from accessible directories, then reconcile on the next full scan.
  if (rescan && complete)
  {
    for (const auto& [key, row] : known)
    {
      const auto& copies = row["local"];
      if (std::none_of(copies.begin_array(), copies.end_array(), [&](const auto& copy)
                       {
                         return URIUtils::PathHasParent(LocalPath(copy), folder) &&
                                StaleCopy(key, copy, scanned);
                       }))
        continue;
      const auto title = GetTitle(CFileItem(anchorPaths.at(key), false), library);
      if (!RemoveFolderCopies(root, title, folder, scanned))
        return {};
    }
    for (const auto* field : {"unmatched", "manual"})
    {
      const auto& records = std::as_const(sourceRecord)[field];
      for (auto it = records.begin_map(); it != records.end_map();)
      {
        const auto current = it++;
        if (!scanned.count(current->first))
          sourceRecord[field].erase(current->first);
      }
    }
  }
  if (sourceRecord.isNull())
    sourceRecord = CVariant(CVariant::VariantTypeObject);
  if (!SaveDocument(root + "folders.json", folders))
    return std::nullopt;
  XFILE::READ_ONLY_MEDIA::SetFolders(root, folders);
  if (files.IsEmpty() && (!rescan || !complete))
    return std::nullopt;
  return scanPaths;
}

Profile GetQualityProfile()
{
  const auto value =
      CServiceBroker::GetSettingsComponent()->GetSettings()->GetString("appliance.quality");
  if (value == "high")
    return Profile::HighQuality;
  if (value == "data")
    return Profile::DataSaver;
  return Profile::Balanced;
}

SelectionPreferences GetSelectionPreferences(const CVariant& entry)
{
  const auto settings = CServiceBroker::GetSettingsComponent()->GetSettings();
  const auto limit = [&](const char* id)
  {
    return StringUtils::ToUint32(settings->GetString(id));
  };
  SelectionPreferences preferences;
  preferences.profile = GetQualityProfile();
  preferences.maxStreamBytes = limit("appliance.streamsize") * 1'000'000'000ULL;
  preferences.maxStreamBitsPerSecond = limit("appliance.bandwidth") * 1'000'000ULL;
  preferences.capabilityOverrides.maxResolution = limit("appliance.maxresolution");
  preferences.preferredAudio =
      PreferredAudio(entry, settings->GetString("appliance.animelanguage") == "sub");
  return preferences;
}

DeviceCapabilities GetPlaybackDevice()
{
  DeviceCapabilities device;
  device.hardware = GetHardware();
  if (const auto* window = CServiceBroker::GetWinSystem())
  {
    const auto hdr = window->GetDisplayHDRCapabilities();
    std::set<std::string> formats;
    if (hdr.SupportsHDR10())
      formats.insert("hdr10");
    if (hdr.SupportsHDR10Plus())
      formats.insert("hdr10plus");
    if (hdr.SupportsHLG())
      formats.insert("hlg");
    if (hdr.SupportsDolbyVision())
      formats.insert("dolbyvision");
    if (!formats.empty())
      device.hdrFormats = std::move(formats);
  }
  return device;
}

bool IsAnime(const CVariant& details)
{
  const auto& genres = details["genres"];
  if (std::none_of(genres.begin_array(), genres.end_array(),
                   [](const CVariant& genre) { return ReadId(genre["id"]) == 16; }))
    return false;
  const auto language = NormalizeLanguage(details["original_language"].asString());
  if (language == "jpn" || language == "chi")
    return true;

  // TMDb uses results for series and keywords for movies. Some co-productions
  // have an English original language but carry the explicit anime keyword.
  const auto& group = details["keywords"];
  const auto& tags = group["results"].isArray() ? group["results"] : group["keywords"];
  return std::any_of(tags.begin_array(), tags.end_array(),
                     [](const CVariant& tag) { return ReadId(tag["id"]) == 210024; });
}

std::string PreferredAudio(const CVariant& entry, bool preferSub)
{
  if (preferSub && entry["anime"].asBoolean())
  {
    const auto original = NormalizeLanguage(entry["originalLanguage"].asString());
    return original == "chi" ? "chi" : "jpn";
  }
  return "eng";
}

int AudioPriority(const std::string& language, const std::string& preferred)
{
  const auto code = NormalizeLanguage(language);
  if (code == preferred)
    return 3;
  if (preferred != "eng" && (code == "jpn" || code == "chi"))
    return 2;
  return code == "eng" ? 1 : 0;
}

bool EnableSubtitles(const std::string& audio, bool always)
{
  const auto language = NormalizeLanguage(audio);
  return always || (!language.empty() && language != "eng");
}

std::optional<int> AudioFallbackScore(CApplicationPlayer& player, const std::string& preferred)
{
  AudioStreamInfo audio;
  player.GetAudioStreamInfo(CURRENT_STREAM, audio);
  // Untagged audio may already be English. Avoid discarding usable files on a guess.
  if (!audio.valid || NormalizeLanguage(audio.language).empty())
    return std::nullopt;
  const int priority = AudioPriority(audio.language, preferred);
  if (priority == 3)
    return std::nullopt;

  // Among non-matches favour full English dialogue, then the anime language order.
  for (int i = 0, count = player.GetSubtitleCount(); i < count; ++i)
  {
    SubtitleStreamInfo info;
    player.GetSubtitleStreamInfo(i, info);
    if (info.valid && !(info.flags & (FLAG_FORCED | FLAG_COMMENT | FLAG_LYRICS | FLAG_KARAOKE)) &&
        NormalizeLanguage(info.language) == "eng")
      return priority + 4;
  }
  return priority;
}

void ApplySubtitlePreference(CApplicationPlayer& player)
{
  // Only the opened audio stream can confirm the language. Neither catalog metadata
  // nor a release name is sufficient evidence for overriding the viewer's preference.
  AudioStreamInfo audio;
  player.GetAudioStreamInfo(CURRENT_STREAM, audio);
  const bool always =
      CServiceBroker::GetSettingsComponent()->GetSettings()->GetBool("appliance.alwayssubtitles");
  const bool visible = EnableSubtitles(audio.valid ? audio.language : "", always);

  int selected = -1;
  int best = 0;
  for (int i = 0, count = player.GetSubtitleCount(); i < count; ++i)
  {
    SubtitleStreamInfo info;
    player.GetSubtitleStreamInfo(i, info);
    if (!info.valid || (info.flags & (FLAG_COMMENT | FLAG_LYRICS | FLAG_KARAOKE)))
      continue;
    const auto code = NormalizeLanguage(info.language);
    int score = 0;
    if (code == "eng")
      score = info.flags & FLAG_FORCED ? 2 : 3;
    else if (code.empty())
      score = 1;
    if (score > best)
    {
      selected = i;
      best = score;
    }
  }
  if (selected >= 0 && player.GetSubtitle() != selected)
    player.SetSubtitle(selected);
  player.SetSubtitleVisible(visible && selected >= 0);
}

TitleContext GetTitleContext(const Title& title, const CFileItem& item, const CVariant& entry)
{
  const int64_t duration = item.HasVideoInfoTag() ? item.GetVideoInfoTag()->GetDuration() : 0;
  const int64_t indexedDuration = std::max<int64_t>(0, ReadId(entry["runtimeSeconds"]));
  return {title.key, std::chrono::seconds{duration > 0 ? duration : indexedDuration},
          entry["lowMotionAnimation"].asBoolean(), entry["grainOrRestoration"].asBoolean()};
}

CVariant LoadProviders()
{
  return ReadJson(std::string(ROOT) + "providers.json");
}

bool IsLocalOnly()
{
  const auto mode = LoadProviders()["accountMode"].asString();
  if (mode == "online")
    return false;
  return mode == "local" ||
         CServiceBroker::GetSettingsComponent()->GetSettings()->GetBool("appliance.localonly");
}

bool IsSetupComplete()
{
  return IsLocalOnly() || LoadProviders()["accountMode"].asString() == "online";
}

bool ReleasedBy(const std::string& date, const std::string& cutoff)
{
  return ValidAirDate(date) && date <= cutoff;
}

bool IsHomeCatalogTitle(const CVariant& row, bool anime)
{
  const auto language = NormalizeLanguage(row["original_language"].asString());
  if (!anime)
    return language == "eng";
  const auto& genres = row["genre_ids"];
  return (language == "jpn" || language == "chi") &&
         std::any_of(genres.begin_array(), genres.end_array(),
                     [](const CVariant& genre) { return ReadId(genre) == 16; });
}

void IdentifyUniqueAirDates(CVariant& season)
{
  if (!season.isMember("episodes"))
    return;
  auto& episodes = season["episodes"];
  std::map<std::string, unsigned int> counts;
  for (auto it = episodes.begin_array(); it != episodes.end_array(); ++it)
    ++counts[(*it)["air_date"].asString()];
  for (auto it = episodes.begin_array(); it != episodes.end_array(); ++it)
  {
    const auto date = (*it)["air_date"].asString();
    (*it)["uniqueAirDate"] = counts.at(date) == 1 && ValidAirDate(date);
  }
}

CVariant QueryCatalog(const std::string& route,
                      const std::atomic_bool& cancelled,
                      bool& configured,
                      bool background)
{
  std::unique_lock lock(backgroundCatalog, std::defer_lock);
  if (background)
    lock.lock();
  return CatalogJson(CatalogRequest(route, cancelled, configured));
}

RecommendationResponse QueryRecommendations(const std::string& route,
                                             const std::atomic_bool& cancelled)
{
  std::lock_guard lock(backgroundCatalog);
  if (cancelled || IsLocalOnly())
    return {};

  bool configured = false;
  const auto reply = CatalogRequest(route, cancelled, configured);
  // A title removed from TMDb has no recommendations. Don't let it block
  // every other source in the refresh.
  if (reply.status == 404)
    return {CVariant::VariantTypeArray, 0};
  return {CatalogJson(reply)["results"], reply.retryAfter};
}

std::vector<std::string> LocalTrailerPaths(const CFileItem& item, int season)
{
  // Library items point at private anchors. Resolve the real copies first,
  // then list each distinct directory only once, outside the database query.
  std::map<std::string, std::set<std::string>> targets;
  const auto add = [&](const std::string& path, const std::string& folder, bool show)
  {
    if (!IsLocalVideo(path, CURL(path)) || !URIUtils::PathHasParent(path, folder))
      return;
    auto directory = URIUtils::GetDirectory(path);
    if (!show)
    {
      targets[directory].insert(VideoStem(path) + "-trailer");
      return;
    }

    URIUtils::RemoveSlashAtEnd(directory);
    const auto parent = URIUtils::GetFileName(directory);
    std::smatch match;
    const bool seasonFolder = std::regex_match(parent, match, SeasonFolderPattern());
    if (season >= 0)
    {
      if (!seasonFolder || (match[2].matched ? std::stoi(match[2].str()) : 0) != season)
        return;
    }
    else if (seasonFolder)
    {
      // A flat "Show Name Season 1" folder has no unambiguous show parent.
      if (match[1].matched)
        return;
      directory = URIUtils::GetDirectory(directory);
    }
    URIUtils::AddSlashAtEnd(directory);
    if (URIUtils::PathHasParent(directory, folder))
      targets[directory].insert("trailer");
  };
  const auto addCopies = [&](const Title& title, bool show)
  {
    const auto entry = LoadIndexEntry(title);
    const auto& copies = entry["local"];
    for (auto copy = copies.begin_array(); copy != copies.end_array(); ++copy)
    {
      const auto& owners = (*copy)["folders"];
      for (auto owner = owners.begin_array(); owner != owners.end_array(); ++owner)
        add(LocalPath(*copy), owner->asString(), show);
    }
  };

  if (item.HasProperty("ApplianceMediaFolder"))
    add(item.GetPath(), item.GetProperty("ApplianceMediaFolder").asString(),
        item.HasProperty("ApplianceUnmatchedShow"));
  else if (const auto title = GetTitle(item); !title.key.empty() && title.episode.empty())
    addCopies(title, false);
  else if (auto scope = GetWatchScope(item); scope && scope->showId > 0)
  {
    scope->season = season;
    CFileItemList episodes;
    if (GetGroupEpisodes(*scope, episodes))
    {
      for (const auto& episode : episodes)
      {
        if (const auto anchor = GetTitle(*episode); !anchor.episode.empty())
          addCopies(anchor, true);
      }
    }
  }

  std::vector<std::string> paths;
  for (const auto& [directory, stems] : targets)
  {
    CFileItemList files;
    if (!XFILE::CDirectory::GetDirectory(directory, files, LOCAL_VIDEO_EXTENSIONS,
                                         XFILE::DIR_FLAG_NO_FILE_DIRS | XFILE::DIR_FLAG_NO_FILE_INFO))
      continue;
    for (const auto& file : files)
    {
      const auto path = URIUtils::GetRealPath(CURL(file->GetPath()).GetWithoutUserDetails());
      if (!file->m_bIsFolder && URIUtils::PathEquals(URIUtils::GetDirectory(path), directory, true) &&
          IsLocalVideo(path, CURL(path)) && stems.count(VideoStem(path)))
        paths.push_back(path);
    }
  }
  std::sort(paths.begin(), paths.end());
  return paths;
}

TrailerStreams ResolveTrailer(const std::string& candidate, const std::atomic_bool& cancelled)
{
  if (cancelled)
    return {};
  if (IsLocalVideo(candidate, CURL(candidate)))
    return {candidate, {}};
  static const std::regex videoId("[A-Za-z0-9_-]{11}");
  if (!std::regex_match(candidate, videoId) || IsLocalOnly())
    return {};

  // The public web page can offer only server-driven adaptive playback. Request the
  // mobile player response and use only directly playable, unrestricted formats.
  const std::string post =
      R"({"context":{"client":{"clientName":"IOS","clientVersion":"21.02.3"}},"videoId":")" +
      candidate + R"("})";
  // Retry a transient transport or server failure once within the original
  // lookup budget. Never retry a policy rejection or rate limit.
  const auto fetch = [&](long timeout)
  {
    return Request("https://www.youtube.com/youtubei/v1/player?prettyPrint=false", cancelled, {},
                   post, "Content-Type: application/json", timeout, MAX_RESPONSE,
                   std::min(timeout, 6500L));
  };
  const auto start = PlaybackClock::now();
  auto reply = fetch(8500);
  const auto elapsed =
      std::chrono::duration_cast<std::chrono::milliseconds>(PlaybackClock::now() - start).count();
  if (!cancelled && elapsed < 7000 && !reply.overflow && !reply.retryAfter &&
      (reply.status == 0 || reply.status >= 500))
    reply = fetch(8500 - elapsed);
  CVariant response;
  if (cancelled || reply.status != 200 || !CJSONVariantParser::Parse(reply.body, response))
    return {};
  return SelectTrailerStreams(response, candidate);
}

std::vector<std::string> RankTrailerVideos(const CVariant& results,
                                           const std::string& originalLanguage,
                                           bool movie,
                                           int season,
                                           const std::string& firstAirDate,
                                           bool seriesFeed)
{
  // TMDb's series feed can include promotional videos from every season.
  // Accept an unnumbered series trailer only if published by the premiere.
  static const std::regex numbered(R"(\b(?:season *|series *|s)0*([0-9]{1,4})\b)");
  static const std::regex excluded(
      R"(\b(?:recap|reaction|review|breakdown|explained|interview|featurette|behind the scenes|deleted scene|fan made|fan trailer|concept|parody|mashup|clip|sneak peek|episode)\b)");
  static const std::regex youtubeId("[A-Za-z0-9_-]{11}");
  std::vector<std::tuple<bool, int, std::string>> ranked;
  for (auto it = results.begin_array(); it != results.end_array(); ++it)
  {
    const auto& video = *it;
    const auto key = video["key"].asString();
    const auto language = video["iso_639_1"].asString();
    const auto type = video["type"].asString();
    const bool official = video["official"].asBoolean();
    if (video["site"].asString() != "YouTube" || !std::regex_match(key, youtubeId) ||
        (type != "Trailer" && !(official && type == "Teaser")) ||
        (language != "en" && (originalLanguage.empty() || language != originalLanguage)))
      continue;

    const auto name = video["name"].asString();
    if (name.empty() || name.size() > 512)
      continue;
    const auto words = Words(name);
    if (std::regex_search(words, excluded))
      continue;
    if (!movie)
    {
      std::smatch match;
      if (std::regex_search(words, match, numbered))
      {
        if (std::stoi(match[1].str()) != (season < 0 ? 1 : season))
          continue;
      }
      else if (seriesFeed && season >= 0)
        continue; // Only an explicit season number can qualify cross-feed.
      else if (season < 0)
      {
        const auto published = video["published_at"].asString().substr(0, 10);
        if (!ValidAirDate(firstAirDate) || !ValidAirDate(published) || published > firstAirDate)
          continue;
      }
    }

    int priority = 3;
    if (!official)
      priority = 5;
    else if (type == "Teaser")
      priority = 4;
    else if (words.find("official trailer") != std::string::npos)
      priority = 0;
    else if (words.find("theatrical") != std::string::npos)
      priority = 1;
    else if (words.find("main trailer") != std::string::npos)
      priority = 2;
    ranked.emplace_back(!official, priority + (language != "en" ? 1 : 0), key);
  }

  std::sort(ranked.begin(), ranked.end());
  std::vector<std::string> ids;
  for (const auto& [unofficial, priority, key] : ranked)
  {
    if (std::find(ids.begin(), ids.end(), key) == ids.end())
      ids.push_back(key);
    if (ids.size() == 8)
      break;
  }
  return ids;
}

std::optional<std::vector<std::string>> QueryTrailers(int tmdbId,
                                                      bool movie,
                                                      int season,
                                                      const std::atomic_bool& cancelled)
{
  if (cancelled || tmdbId <= 0 || season < -1 || (movie && season != -1))
    return std::nullopt;
  if (IsLocalOnly())
    return std::vector<std::string>{};

  // Keep only public video IDs in memory. Never cache resolved playback URLs,
  // failed requests, or results from a profile that is no longer active.
  struct Entry
  {
    PlaybackClock::time_point expires;
    std::vector<std::string> ids;
  };
  static std::mutex mutex;
  static std::map<std::tuple<std::string, int, bool, int>, Entry> cache;
  const auto root = CSpecialProtocol::TranslatePath(ROOT);
  const auto key = std::make_tuple(root, tmdbId, movie, season);
  {
    std::unique_lock lock(mutex);
    const auto it = cache.find(key);
    if (it != cache.end() && it->second.expires > PlaybackClock::now())
      return it->second.ids;
  }

  const auto series = movie ? CVariant{} : CachedSeries(tmdbId);
  const auto language = movie
                            ? LoadIndexEntry({{}, "movie:tmdb:" + std::to_string(tmdbId), {}})
                                  ["originalLanguage"].asString()
                            : series["original_language"].asString();
  const auto path = StringUtils::Format("/{}/{}", movie ? "movie" : "tv", tmdbId);
  const auto fetch = [&](int number) -> std::optional<std::vector<std::string>>
  {
    auto route = path;
    if (number >= 0)
      route += "/season/" + std::to_string(number);
    route += "/videos";
    if (language.size() == 2 && language != "en" &&
        language.find_first_not_of("abcdefghijklmnopqrstuvwxyz") == std::string::npos)
      route += "?include_video_language=en," + language;
    bool configured;
    const auto response = QueryCatalog(route, cancelled, configured);
    // For season videos the response ID belongs to the season, not the show.
    if (!response["results"].isArray() || (number < 0 && ReadId(response["id"]) != tmdbId))
      return std::nullopt;
    return RankTrailerVideos(response["results"], language, movie, number < 0 ? season : number,
                             series["first_air_date"].asString(), !movie && number < 0);
  };

  const bool overview = !movie && season < 0;
  auto ids = fetch(overview ? 1 : season);
  // TMDb often files a season trailer only under the show. Keep alternatives
  // even when the first ID exists, since it may no longer be playable.
  if (!movie && (!ids || ids->size() < 8) && !cancelled)
  {
    auto fallback = fetch(-1);
    if (!ids)
    {
      if (!fallback || fallback->empty())
        return std::nullopt;
      ids = std::move(fallback);
    }
    else if (!fallback && ids->empty())
      return std::nullopt;
    else if (fallback)
    {
      for (const auto& id : *fallback)
        if (ids->size() < 8 && std::find(ids->begin(), ids->end(), id) == ids->end())
          ids->push_back(id);
    }
  }
  if (!ids || cancelled || root != CSpecialProtocol::TranslatePath(ROOT))
    return std::nullopt;

  std::unique_lock lock(mutex);
  if (cache.size() >= 128)
  {
    const auto oldest = std::min_element(cache.begin(), cache.end(), [](const auto& a, const auto& b)
                                         { return a.second.expires < b.second.expires; });
    cache.erase(oldest);
  }
  const auto ttl = ids->empty() ? std::chrono::minutes{10} : std::chrono::minutes{360};
  cache[key] = {PlaybackClock::now() + ttl, *ids};
  return ids;
}

namespace
{
std::string SeriesCachePath(const std::string& root, int showId, int season)
{
  const auto suffix = season < 0 ? "" : "-season-" + std::to_string(season);
  return StringUtils::Format("{}catalog/tv-{}{}.json", root, showId, suffix);
}

bool CacheSeriesResponse(const std::string& root, int showId, int season, const CVariant& response)
{
  const bool valid = season < 0
                         ? response["id"].asInteger() == showId && response["seasons"].isArray()
                         : response["season_number"].asInteger(-1) == season &&
                               response["episodes"].isArray();
  if (!valid || root != CSpecialProtocol::TranslatePath(ROOT))
    return false;

  std::unique_lock lock(titleIndexMutex);
  SaveDocument(SeriesCachePath(root, showId, season), response);
  return true;
}
} // namespace

CVariant CachedSeries(int showId, int season)
{
  auto result = ReadJson(SeriesCachePath(ROOT, showId, season));
  if (season >= 0)
    IdentifyUniqueAirDates(result);
  return result;
}

CVariant QuerySeries(int showId, int season, const std::atomic_bool& cancelled, bool* refreshed)
{
  if (refreshed)
    *refreshed = false;
  if (!IsLocalOnly() && !cancelled)
  {
    const auto root = CSpecialProtocol::TranslatePath(ROOT);
    const auto suffix = season < 0 ? "" : "/season/" + std::to_string(season);
    bool configured;
    auto result = QueryCatalog(StringUtils::Format("/tv/{}{}", showId, suffix),
                               cancelled, configured);
    if (!cancelled && CacheSeriesResponse(root, showId, season, result))
    {
      if (refreshed)
        *refreshed = true;
      if (season >= 0)
        IdentifyUniqueAirDates(result);
      return result;
    }
  }
  return cancelled ? CVariant{} : CachedSeries(showId, season);
}

std::string CatalogImage(const CVariant& path)
{
  const std::string image = path.asString();
  static const std::regex filename(R"(/[A-Za-z0-9_-]{1,100}\.(jpg|png|webp))");
  return std::regex_match(image, filename) ? "https://image.tmdb.org/t/p/w500" + image
                                           : std::string{};
}

int SeriesFavoriteId(const std::string& path)
{
  constexpr std::string_view prefix = "appliance://catalog/tv:tmdb:";
  if (path.compare(0, prefix.size(), prefix) != 0)
    return 0;
  auto value = path.substr(prefix.size());
  if (!value.empty() && value.back() == '/')
    value.pop_back();
  if (!StringUtils::IsNaturalNumber(value) || value.size() > 9)
    return 0;
  return std::stoi(value);
}

std::shared_ptr<CFileItem> SeriesFavorite(int id, const std::string& name, const std::string& poster)
{
  if (id <= 0 || name.empty())
    return {};
  auto item = std::make_shared<CFileItem>("appliance://catalog/tv:tmdb:" + std::to_string(id), true);
  item->SetLabel(name);
  item->SetArt("thumb", poster);
  return item;
}

int FavoriteActionLabel(const CFileItem& target, bool fromEpisode)
{
  const bool saved = CServiceBroker::GetFavouritesService().IsFavourited(target, WINDOW_HOME);
  if (fromEpisode)
    return saved ? 42117 : 42116;
  return saved ? 42113 : 42112;
}

std::shared_ptr<CFileItem> FavoriteTarget(const CFileItem& item)
{
  const Title title = GetTitle(item);
  if (title.key.empty())
    return {};
  if (title.episode.empty())
  {
    auto movie = std::make_shared<CFileItem>(item);
    movie->SetPath(title.path);
    return movie;
  }
  const auto* tag = item.GetVideoInfoTag();
  CVideoDatabase database;
  CVideoInfoTag show;
  if (!tag || tag->m_iIdShow < 0 || !database.Open() ||
      !database.GetTvShowInfo("", show, tag->m_iIdShow))
    return {};
  const auto id = show.GetUniqueID("tmdb");
  if (!StringUtils::IsNaturalNumber(id) || id.size() > 9)
    return {};
  return SeriesFavorite(std::stoi(id), show.m_strTitle,
                        database.GetArtForItem(tag->m_iIdShow, MediaTypeTvShow, "poster"));
}

std::shared_ptr<CFileItem> SaveCatalogTitle(const CVariant& details, const CVariant& series)
{
  const std::string root = CSpecialProtocol::TranslatePath(ROOT);
  std::unique_lock lock(titleIndexMutex);
  auto anchors = FindAnchors(root + "library/");
  return StoreCatalogTitle(details, series, root, anchors);
}

bool RefreshCatalogMovie(const std::string& key, const std::string& root)
{
  constexpr std::string_view prefix = "movie:tmdb:";
  if (key.compare(0, prefix.size(), prefix) != 0)
    return false;
  const auto id = key.substr(prefix.size());
  if (!ValidTmdbId(id))
    return false;
  bool configured;
  const auto details = QueryCatalog("/movie/" + id, std::atomic_bool{false}, configured);
  if (std::to_string(ReadId(details["id"])) != id || root != CSpecialProtocol::TranslatePath(ROOT))
    return false;

  // Update the existing anchor in place. Replacing its file would orphan the
  // resume point and the viewer's saved title.
  std::unique_lock lock(titleIndexMutex);
  auto anchors = FindAnchors(root + "library/");
  if (!anchors.count(key))
    return false;
  const auto item = StoreCatalogTitle(details, {}, root, anchors);
  if (!item)
    return false;
  auto& tag = *item->GetVideoInfoTag();
  tag.SetTitle(details["title"].asString());
  if (details["overview"].isString())
    tag.SetPlot(details["overview"].asString());
  if (details["release_date"].asString().size() == 10)
    tag.SetPremieredFromDBDate(details["release_date"].asString());
  const auto runtime = ReadId(details["runtime"]);
  if (runtime > 0 && runtime <= 24 * 60)
    tag.SetDuration(static_cast<int>(runtime * 60));
  const auto poster = CatalogImage(details["poster_path"]);
  if (!poster.empty())
    item->SetArt("poster", poster);
  CVideoDatabase database;
  return database.Open() &&
         database.UpdateDetailsForMovie(tag.m_iDbId, tag, item->GetArt(), {"art.altered"}) >= 0;
}

bool SaveCatalogEpisodes(const std::vector<CVariant>& episodes, const CVariant& series)
{
  const std::string root = CSpecialProtocol::TranslatePath(ROOT);
  std::unique_lock lock(titleIndexMutex);
  auto anchors = FindAnchors(root + "library/");
  std::pair<int, std::string> show{-1, {}};
  return std::all_of(episodes.begin(), episodes.end(),
                     [&](const CVariant& episode)
                     { return StoreCatalogTitle(episode, series, root, anchors, &show) != nullptr; });
}

namespace
{
std::shared_ptr<CFileItem> StoreCatalogTitle(const CVariant& details,
                                            const CVariant& series,
                                            const std::string& root,
                                            std::map<std::string, std::string>& anchors,
                                            std::pair<int, std::string>* storedShow)
{
  const bool episode = series.isObject();
  const auto id = ReadId(details["id"]);
  const auto seriesId = ReadId(series["id"]);
  const auto season = ReadId(details["season_number"]);
  const auto number = ReadId(details["episode_number"]);
  const std::string name = details[episode ? "name" : "title"].asString();
  const std::string seriesName = series["name"].asString();
  if (id <= 0 || name.empty() || name.size() > 255 ||
      (episode && (seriesId <= 0 || seriesName.empty() || seriesName.size() > 255 ||
                   season < 0 || season > 99 || number <= 0 || number > 999)))
    return {};

  const std::string library = root + "library/";
  const std::string type = episode ? "episode" : "movie";
  const std::string key = type + ":tmdb:" + std::to_string(id);
  const std::string marker = episode ? StringUtils::Format("s{:02}e{:02}", season, number) : "";
  CVideoDatabase database;
  if (!database.Open())
    return {};

  std::string directory = library + "movies/";
  int showId = -1;
  if (episode && storedShow && storedShow->first >= 0)
  {
    showId = storedShow->first;
    directory = storedShow->second;
  }
  else if (episode)
  {
    directory = library + "shows/tv-tmdb-" + std::to_string(seriesId) + "/";
    CFileItemList shows;
    database.GetTvShowsNav("videodb://tvshows/titles/", shows);
    for (const auto& item : shows)
    {
      const auto* tag = item->GetVideoInfoTag();
      if (tag && tag->GetUniqueID("tmdb") == std::to_string(seriesId) &&
          URIUtils::PathHasParent(CSpecialProtocol::TranslatePath(tag->m_strPath), library))
      {
        showId = tag->m_iDbId;
        directory = tag->m_strPath;
        URIUtils::AddSlashAtEnd(directory);
        break;
      }
    }
    if (showId < 0)
    {
      CVideoInfoTag show;
      show.SetTitle(seriesName);
      show.SetUniqueID(std::to_string(seriesId), "tmdb", true);
      show.SetPath(directory);
      show.SetPlot(series["overview"].asString());
      show.SetPremieredFromDBDate(series["first_air_date"].asString());
      const auto poster = CatalogImage(series["poster_path"]);
      std::map<std::string, std::string> art;
      if (!poster.empty())
        art.emplace("poster", poster);
      if (!XFILE::CDirectory::Create(directory))
        return {};
      showId = database.SetDetailsForTvShow({{directory, library + "shows/"}}, show, art, {});
      if (showId < 0)
        return {};
    }
    if (storedShow)
      *storedShow = {showId, directory};
  }

  const auto [anchor, inserted] = anchors.emplace(
      key, directory + type + "-tmdb-" + std::to_string(id) + (episode ? "." + marker : "") + ".mkv");
  const Title title = inserted ? Title{anchor->second, key, marker}
                                : GetTitle(CFileItem(anchor->second, false), library);
  const std::string date = details[episode ? "air_date" : "release_date"].asString();
  const std::string query = episode ? seriesName
                                  : (date.size() == 10 ? name + " (" + date.substr(0, 4) + ")" : name);
  CVariant entry = LoadIndexEntry(title, root);
  entry["title"] = name;
  entry["query"] = query.size() <= 255 ? query : name;
  entry["episode"] = title.episode;
  const auto runtime = std::clamp<int64_t>(ReadId(details["runtime"]), 0, 24 * 60) * 60;
  if (runtime > 0)
    entry["runtimeSeconds"] = runtime;
  const auto& origin = episode ? series : details;
  if (origin["original_language"].isString())
    entry["originalLanguage"] = origin["original_language"];
  const auto& genres = origin["genres"];
  if (episode)
  {
    entry["seriesId"] = "tmdb:" + std::to_string(seriesId);
    if (details["uniqueAirDate"].asBoolean())
      entry["airDate"] = date;
    else
      entry.erase("airDate");
    entry["talkShow"] = series["type"].asString() == "Talk Show" ||
                        std::any_of(genres.begin_array(), genres.end_array(),
                                    [](const CVariant& genre) { return ReadId(genre["id"]) == 10767; });
  }
  if (genres.isArray())
  {
    entry["anime"] = IsAnime(origin);
    if (!episode)
      entry["genres"] = genres;
  }
  std::string json;
  if (!CJSONVariantWriter::Write(entry, json, true) || json.size() > MAX_RESPONSE ||
      !WriteState(IndexPath(root, title), json) ||
      (!XFILE::CFile::Exists(title.path) && !WriteState(title.path, "")))
    return {};

  CVideoInfoTag tag;
  int libraryId = episode ? database.GetEpisodeId(title.path) : database.GetMovieId(title.path);
  if (libraryId < 0)
  {
    tag.m_strFileNameAndPath = title.path;
    tag.m_strPath = URIUtils::GetDirectory(title.path);
    tag.SetBasePath(title.path);
    tag.SetTitle(name);
    tag.SetUniqueID(std::to_string(id), "tmdb", true);
    tag.SetPlot(details["overview"].asString());
    tag.SetDuration(static_cast<int>(runtime));
    tag.SetPremieredFromDBDate(date);
    std::map<std::string, std::string> art;
    const auto image = CatalogImage(details[episode ? "still_path" : "poster_path"]);
    if (!image.empty())
      art.emplace(episode ? "thumb" : "poster", image);
    if (episode)
    {
      tag.m_iSeason = static_cast<int>(season);
      tag.m_iEpisode = static_cast<int>(number);
      tag.m_strShowTitle = seriesName;
      tag.m_firstAired.SetFromDBDate(date);
      libraryId = database.SetDetailsForEpisode(tag, art, showId);
    }
    else
      libraryId = database.SetDetailsForMovie(tag, art);
    if (libraryId < 0)
      return {};
  }
  else
  {
    const auto image = CatalogImage(details[episode ? "still_path" : "poster_path"]);
    const auto type = episode ? MediaTypeEpisode : MediaTypeMovie;
    const auto artType = episode ? "thumb" : "poster";
    if (!image.empty() && database.GetArtForItem(libraryId, type, artType).empty())
      database.SetArtForItem(libraryId, type, artType, image);
  }

  const auto seasonPoster = CatalogImage(details["season_poster_path"]);
  if (episode && !seasonPoster.empty())
  {
    const int seasonId = database.GetSeasonId(showId, season);
    if (seasonId >= 0 && database.GetArtForItem(seasonId, MediaTypeSeason, "poster").empty())
      database.SetArtForItem(seasonId, MediaTypeSeason, "poster", seasonPoster);
  }

  const bool found = episode ? database.GetEpisodeInfo(title.path, tag, libraryId)
                             : database.GetMovieInfo(title.path, tag, libraryId);
  if (!found)
    return {};
  auto item = std::make_shared<CFileItem>(tag);
  std::map<std::string, std::string> art;
  if (database.GetArtForItem(libraryId, tag.m_type, art))
    item->SetArt(art);
  if (episode && !seasonPoster.empty())
    item->SetArt("season.poster", seasonPoster);
  return item;
}

struct AccountResponse
{
  CVariant body;
  long status{0};
};

std::optional<AccountResponse> RequestAccount(CGUIDialogProgress& dialog,
                                              std::string url,
                                              std::string header = {},
                                              std::string post = {})
{
  using namespace std::chrono_literals;
  auto cancelled = std::make_shared<std::atomic_bool>(false);
  auto request = std::make_shared<std::packaged_task<AccountResponse()>>(
      [url = std::move(url), header = std::move(header), post = std::move(post), cancelled]
      {
        AccountResponse response;
        response.body = GetJson(url, *cancelled, header, post, &response.status);
        return response;
      });
  auto result = request->get_future();
  CServiceBroker::GetJobManager()->Submit([request] { (*request)(); }, CJob::PRIORITY_NORMAL);
  const auto deadline = std::chrono::steady_clock::now() + 6s;
  while (dialog.IsActive() && !dialog.IsCanceled() && std::chrono::steady_clock::now() < deadline)
  {
    if (result.wait_for(10ms) == std::future_status::ready)
      return result.get();
    dialog.Progress();
  }
  *cancelled = true;
  return dialog.IsActive() && !dialog.IsCanceled() ? std::optional{AccountResponse{}} : std::nullopt;
}

bool TokenValid(const std::string& token)
{
  return !token.empty() && token.size() <= 512 &&
         std::all_of(token.begin(), token.end(), [](unsigned char c) { return c > 32 && c < 127; });
}

bool SaveAccount(const std::string& token)
{
  const std::string path = std::string(ROOT) + "providers.json";
  CVariant providers = ReadJson(path);
  if (XFILE::CFile::Exists(path) && !providers.isObject())
    return false;
  if (token.empty())
    providers.erase("torboxKey");
  else
    providers["torboxKey"] = token;
  providers["accountMode"] = token.empty() ? "local" : "online";
  std::string json;
  return CJSONVariantWriter::Write(providers, json, true) && json.size() <= MAX_RESPONSE &&
         WriteState(path, json, true);
}

// Returns a localized error ID, or zero on success or cancellation.
int PollDeviceCode(CGUIDialogProgress& dialog, const std::string& base, std::string& token)
{
  using namespace std::chrono_literals;
  using Clock = std::chrono::steady_clock;
  const auto start = RequestAccount(dialog, base + "auth/device/start?app=Pi%20Media%20Appliance");
  if (!start)
    return 0;
  const CVariant& data = start->body["data"];
  const auto interval = ReadId(data["interval"]);
  const auto expires = ReadId(data["expires_in"]);
  const std::string deviceCode = data["device_code"].asString();
  const std::string code = data["code"].asString();
  const std::string link = data["verification_url"].asString();
  const CURL verification(link);
  if (start->status != 200 || !start->body["success"].asBoolean() || interval < 1 ||
      expires < interval || expires > 3600 || !TokenValid(deviceCode) || !TokenValid(code) ||
      code.size() > 20 || link.size() > 160 || !IsHttp(verification) ||
      !verification.IsProtocol("https") || verification.GetHostName() != "torbox.app")
    return start->status == 429 ? 42044 : 42040;

  CVariant payload;
  payload["device_code"] = deviceCode;
  std::string post;
  if (!CJSONVariantWriter::Write(payload, post, true))
    return 42040;

  const bool showQr = data["friendly_verification_url"].asString() == TORBOX_VERIFICATION;
  dialog.SetProperty("ApplianceTorBoxQr", showQr);
  const auto instructions = StringUtils::Format(g_localizeStrings.Get(42041),
                                                showQr ? TORBOX_VERIFICATION : link, code);
  dialog.SetText(CVariant{instructions});
  auto delay = std::chrono::seconds{interval};
  const auto deadline = Clock::now() + std::chrono::seconds{expires};
  auto next = Clock::now() + delay;
  while (dialog.IsActive() && !dialog.IsCanceled() && Clock::now() < deadline)
  {
    if (Clock::now() < next)
    {
      std::this_thread::sleep_for(10ms);
      dialog.Progress();
      continue;
    }

    const auto response = RequestAccount(dialog, base + "auth/device/token",
                                         "Content-Type: application/json", post);
    if (!response)
      return 0;
    if (Clock::now() >= deadline)
      break;
    if (response->status == 200 && response->body["success"].asBoolean())
    {
      const auto& credentials = response->body["data"];
      if (credentials.isObject())
      {
        token = credentials["access_token"].asString();
        if (token.empty())
          token = credentials["token"].asString();
        if (token.empty())
          token = credentials["api_key"].asString();
      }
      else
        token = credentials.asString();
      return TokenValid(token) ? 0 : 42040;
    }
    const std::string error = response->body["error"].asString();
    if (error == "ITEM_NOT_FOUND")
      return 42042;
    if (error == "DEVICE_CODE_USED")
      return 42043;
    if (response->status == 429)
    {
      delay = std::min(delay * 2, std::chrono::seconds{expires});
      dialog.SetText(CVariant{StringUtils::Format("{}\n{}", instructions,
                                                 g_localizeStrings.Get(42044))});
    }
    else if (error != "DEVICE_CODE_NOT_USED")
      return 42040;
    next = Clock::now() + delay;
  }
  return dialog.IsActive() && !dialog.IsCanceled() ? 42042 : 0;
}
} // namespace

void ConfigureProwlarr()
{
  const auto& profiles = *CServiceBroker::GetSettingsComponent()->GetProfileManager();
  const int profile = profiles.GetCurrentProfileId();
  const auto original = LoadProviders();
  const auto previous = original["prowlarr"].asString();
  std::string url = previous;
  if (!CGUIKeyboardFactory::ShowAndGetInput(url, CVariant{42070}, true))
    return;
  StringUtils::Trim(url);
  URIUtils::RemoveSlashAtEnd(url);
  const CURL endpoint(url);
  if (!url.empty() && (!IsHttp(endpoint) || !endpoint.GetOptions().empty() ||
                       url.find_first_of("\r\n#") != std::string::npos))
  {
    CGUIDialogOK::ShowAndGetInput(CVariant{42069}, CVariant{42072});
    return;
  }

  std::string token;
  if (!url.empty() &&
      !CGUIKeyboardFactory::ShowAndGetInput(token, CVariant{42071}, url == previous, true))
    return;
  if (profile != profiles.GetCurrentProfileId())
    return;
  if (!url.empty() && token.empty())
    token = original["prowlarrKey"].asString();
  if (!url.empty() && !TokenValid(token))
  {
    CGUIDialogOK::ShowAndGetInput(CVariant{42069}, CVariant{42072});
    return;
  }

  const std::string path = std::string(ROOT) + "providers.json";
  CVariant providers = ReadJson(path);
  if (XFILE::CFile::Exists(path) && !providers.isObject())
  {
    CGUIDialogOK::ShowAndGetInput(CVariant{42069}, CVariant{42032});
    return;
  }
  if (url.empty())
  {
    providers.erase("prowlarr");
    providers.erase("prowlarrKey");
  }
  else
  {
    providers["prowlarr"] = url;
    providers["prowlarrKey"] = token;
  }
  std::string json;
  if (!CJSONVariantWriter::Write(providers, json, true) || json.size() > MAX_RESPONSE ||
      !WriteState(path, json, true))
    CGUIDialogOK::ShowAndGetInput(CVariant{42069}, CVariant{42032});
}

namespace
{
bool ApplyTorBoxAction(int action)
{
  auto& windows = CServiceBroker::GetGUI()->GetWindowManager();
  if (action == 2)
  {
    if (SaveAccount({}))
      return true;
    CGUIDialogOK::ShowAndGetInput(CVariant{42033}, CVariant{42032});
    return false;
  }

  const int profile = CServiceBroker::GetSettingsComponent()->GetProfileManager()->GetCurrentProfileId();
  const CVariant providers = LoadProviders();
  const std::string fixture = providers["fixture"].asString();
  // A profile fixture can replace the live account endpoint only on loopback.
  const CURL fixtureUrl(fixture);
  const bool localFixture = fixtureUrl.IsProtocol("http") && fixtureUrl.GetHostName() == "127.0.0.1";
  const std::string base = (localFixture ? fixture : TORBOX) + std::string("/v1/api/user/");
  std::string token;
  if (action == 1 && !CGUIKeyboardFactory::ShowAndGetInput(token, CVariant{42035}, false, true))
    return false;
  auto* progress = windows.GetWindow<CGUIDialogProgress>(WINDOW_DIALOG_PROGRESS);
  progress->Reset();
  progress->SetProperty("ApplianceTorBoxQr", false);
  progress->SetHeading(CVariant{42033});
  progress->SetText(CVariant{42037});
  progress->Open();
  progress->ShowProgressBar(false);
  int error = action == 0 ? PollDeviceCode(*progress, base, token) : 0;
  progress->SetProperty("ApplianceTorBoxQr", false);
  bool validated = false;
  if (error == 0 && !token.empty() && progress->IsActive() && !progress->IsCanceled())
  {
    progress->SetText(CVariant{42037});
    const auto check = TokenValid(token)
                           ? RequestAccount(*progress, base + "me", "Authorization: Bearer " + token)
                           : std::optional{AccountResponse{}};
    if (check)
    {
      validated = check->status == 200 && check->body["success"].asBoolean();
      if (!validated)
        error = check->status == 429 ? 42044 :
                (check->status == 401 || check->status == 403) ? 42130 : 42038;
    }
  }
  progress->Close(true);
  if (profile != CServiceBroker::GetSettingsComponent()->GetProfileManager()->GetCurrentProfileId())
    return false;
  if (validated)
  {
    if (SaveAccount(token))
    {
      CGUIDialogKaiToast::QueueNotification(CGUIDialogKaiToast::Info, g_localizeStrings.Get(42033),
                                            g_localizeStrings.Get(42145));
      return true;
    }
    error = 42032;
  }
  if (error)
    CGUIDialogOK::ShowAndGetInput(CVariant{42033}, CVariant{error});
  return false;
}
} // namespace

bool ConfigureTorBox(bool fromSettings)
{
  auto* choices = CServiceBroker::GetGUI()->GetWindowManager().GetWindow<CGUIDialogSelect>(
      WINDOW_DIALOG_SELECT);
  const auto profiles = CServiceBroker::GetSettingsComponent()->GetProfileManager();
  const int profile = profiles->GetCurrentProfileId();
  int selected = 0;
  do
  {
    choices->Reset();
    const bool linked = !LoadProviders()["torboxKey"].asString().empty();
    choices->SetHeading(CVariant{linked ? 42144 : 42033});
    choices->Add(g_localizeStrings.Get(42034));
    choices->Add(g_localizeStrings.Get(42035));
    if (linked)
      choices->Add(g_localizeStrings.Get(42036));
    choices->SetInitialFocus(selected);
    choices->Open();
    if (!choices->IsConfirmed() || profile != profiles->GetCurrentProfileId())
      return false;
    selected = choices->GetSelectedItem();
    if (ApplyTorBoxAction(selected))
      return true;
  } while (fromSettings && profile == profiles->GetCurrentProfileId());
  return false;
}

std::vector<FileCandidate> LocalFiles(const CVariant& entry, const Title& title)
{
  std::vector<FileCandidate> files;
  const auto& local = entry["local"];
  if (!local.isArray())
    return files;
  for (auto it = local.begin_array(); it != local.end_array(); ++it)
  {
    const std::string path = LocalPath(*it);
    const CURL url(path);
    if (!IsLocalVideo(path, url))
      continue;

    const std::string canonical = URIUtils::GetRealPath(url.GetWithoutUserDetails());
    const auto format = (*it)["format"].asString();
    FileEvidence evidence = NameEvidence(format.empty() ? URIUtils::GetFileName(path) : format, false);
    evidence.titleKey = title.key;
    evidence.reportedBy = "local index";
    evidence.size = FileSize::FromMemberBytes((*it)["bytes"]);
    if ((*it)["is3D"].isBoolean())
      evidence.is3D = (*it)["is3D"].asBoolean();
    if ((*it)["audioLanguages"].isArray())
      evidence.audio = VerifiedLanguages((*it)["audioLanguages"]);
    if ((*it)["fullSubtitleLanguages"].isArray())
      evidence.subtitles = VerifiedLanguages((*it)["fullSubtitleLanguages"]);
    files.push_back({{Tier::Local, {}, canonical}, {}, {std::move(evidence)}, path});
  }
  return files;
}

static CVariant MatchingMember(const CVariant& files,
                               const CVariant& entry,
                               const std::string& torrentRoot)
{
  CVariant selected;
  if (!files.isArray())
    return selected;

  for (auto it = files.begin_array(); it != files.end_array(); ++it)
  {
    if (!MatchesFile(*it, entry, torrentRoot))
      continue;
    if (!selected.isNull())
      return {};
    selected = *it;
  }
  return selected;
}

CVariant SelectFile(const CVariant& files,
                    const CVariant& entry,
                    const std::string& torrentRoot)
{
  const auto selected = MatchingMember(files, entry, torrentRoot);
  return ReadId(selected["id"]) >= 0 ? selected : CVariant{};
}

namespace
{
std::string MemberPath(const CVariant& file, const CVariant& torrent)
{
  std::string name = file["name"].asString();
  StringUtils::Replace(name, '\\', '/');
  // Account and cache listings can differ only in whether they include the
  // torrent's own root directory. Retain every directory below that root.
  const auto root = torrent["name"].asString();
  if (!root.empty() && root.find_first_of("/\\") == std::string::npos &&
      StringUtils::StartsWith(name, root + "/"))
    name.erase(0, root.size() + 1);
  return name;
}

FileCandidate ConfirmedCandidate(const std::string& titleKey,
                                 const std::string& hash,
                                 const CVariant& selected,
                                 const CVariant& torrent,
                                 int64_t torrentId,
                                 std::vector<FileEvidence> evidence)
{
  std::string member = MemberPath(selected, torrent);
  FileEvidence file = NameEvidence(URIUtils::GetFileName(member), true);
  file.reportedBy = TORBOX_PROVIDER;
  file.titleKey = titleKey;
  file.size = FileSize::FromMemberBytes(selected["size"]);
  file.availability = Availability::Available;

  // The account listing can carry a format hint even when the member has a generic name.
  evidence.push_back(NameEvidence(torrent["name"].asString(), true));
  for (auto& report : evidence)
  {
    if (file.bitDepth)
      report.bitDepth = 0;
    if (file.frameRate)
      report.frameRate = 0;
    if (file.resolution)
      report.resolution = 0;
    if (!file.codec.empty())
      report.codec.clear();
    if (file.source != Source::Unknown)
      report.source = Source::Unknown;
    if (!file.hdr.empty())
      report.hdr.clear();
  }
  evidence.push_back(std::move(file));
  ResolverRoute route = torrentId >= 0
                            ? ResolverRoute{TORBOX_PROVIDER, std::to_string(torrentId),
                                            std::to_string(ReadId(selected["id"]))}
                            : ResolverRoute{TORBOX_CACHE_ROUTE, hash, member};
  return {{Tier::Remote, hash, std::move(member)}, {std::move(route)}, std::move(evidence),
          {}, torrent["name"].asString()};
}

bool TorrentReady(const CVariant& torrent)
{
  return ReadId(torrent["id"]) >= 0 && torrent["download_finished"].asBoolean() &&
         torrent["download_present"].asBoolean();
}

std::string PlaybackFixture(const CVariant& providers)
{
  const std::string base = providers["fixture"].asString();
  const CURL url(base);
  return url.IsProtocol("http") && url.GetHostName() == "127.0.0.1" && IsHttp(url) ? base : "";
}

CVariant ProviderJson(const std::string& url,
                      const std::atomic_bool& cancelled,
                      const std::string& header,
                      const char* stage,
                      ProviderIssue failure,
                      ProviderIssue& issue,
                      long timeoutMs = 5000,
                      const std::string& post = {},
                      const char* contentType = nullptr)
{
  const auto start = PlaybackClock::now();
  auto reply = Request(url, cancelled, header, post, contentType, timeoutMs, 8 * MAX_RESPONSE);
  // One retry for a transient TorBox read timeout, still subject to the
  // playback lookup deadline. Never repeat a possibly accepted cache add.
  if (reply.timedOut && !cancelled && post.empty() &&
      (failure == ProviderIssue::TorBoxUnavailable || failure == ProviderIssue::Link))
  {
    CLog::Log(LOGDEBUG, "Appliance: retrying timed out provider stage {}", stage);
    reply = Request(url, cancelled, header, post, contentType, timeoutMs, 8 * MAX_RESPONSE);
  }
  CVariant body;
  const bool parsed = CJSONVariantParser::Parse(reply.body, body);
  const auto elapsed =
      std::chrono::duration_cast<std::chrono::milliseconds>(PlaybackClock::now() - start).count();
  CLog::Log(LOGDEBUG, "Appliance: provider stage {} HTTP {} in {} ms (response limit exceeded: {})",
            stage, reply.status, elapsed, reply.overflow);
  if (reply.status >= 200 && reply.status < 300 && parsed &&
      (body.isArray() || (body.isObject() && body["success"].asBoolean())))
    return body;
  issue = failure;
  if (reply.status == 429)
    issue = ProviderIssue::Throttled;
  else if (reply.timedOut)
    issue = ProviderIssue::TimedOut;
  else if (reply.status == 401 || reply.status == 403)
  {
    if (std::string_view(stage) == "prowlarr")
      issue = ProviderIssue::ProwlarrAuth;
    else if (failure != ProviderIssue::SearchFailed)
      issue = ProviderIssue::Account;
  }
  else if (body["error"].asString() == "DOWNLOAD_NOT_CACHED")
    issue = ProviderIssue::Uncached;
  return {};
}

CVariant SearchPublicReleases(const std::string& base,
                              const std::string& parameters,
                              const std::atomic_bool& cancelled,
                              ProviderIssue& issue)
{
  const std::string route = base + "/api/torznab?limit=" + std::to_string(RELEASE_LIMIT);
  const auto start = PlaybackClock::now();
  const auto reply = Request(route + parameters, cancelled, {}, {}, nullptr, 5000, MAX_RESPONSE);
  const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                           PlaybackClock::now() - start).count();
  CLog::Log(LOGDEBUG, "Appliance: public discovery HTTP {} in {} ms", reply.status, elapsed);
  tinyxml2::XMLDocument document;
  const tinyxml2::XMLElement* channel = nullptr;
  if (reply.status == 200 &&
      document.Parse(reply.body.data(), reply.body.size()) == tinyxml2::XML_SUCCESS)
  {
    const auto* rss = document.FirstChildElement("rss");
    if (rss)
      channel = rss->FirstChildElement("channel");
  }
  if (!channel || channel->FirstChildElement("error"))
  {
    issue = reply.status == 429 ? ProviderIssue::Throttled
            : reply.timedOut    ? ProviderIssue::TimedOut
                                : ProviderIssue::SearchFailed;
    return {};
  }
  CVariant releases(CVariant::VariantTypeArray);
  for (auto* row = channel->FirstChildElement("item"); row && releases.size() < RELEASE_LIMIT;
       row = row->NextSiblingElement("item"))
  {
    const auto* name = row->FirstChildElement("title");
    if (!name || !name->GetText())
      continue;
    CVariant release(CVariant::VariantTypeObject);
    release["title"] = name->GetText();
    if (const auto* size = row->FirstChildElement("size"))
      release["size"] = size->Unsigned64Text();
    for (auto* attribute = row->FirstChildElement("torznab:attr"); attribute;
         attribute = attribute->NextSiblingElement("torznab:attr"))
    {
      if (attribute->Attribute("name", "infohash") && attribute->Attribute("value"))
        release["infoHash"] = attribute->Attribute("value");
      if (attribute->Attribute("name", "seeders"))
        release["seeders"] = attribute->IntAttribute("value", -1);
    }
    releases.push_back(std::move(release));
  }
  return releases;
}

int64_t AcquireTorrent(const std::string& base,
                      const std::string& auth,
                      const FileIdentity& identity,
                      const std::atomic_bool& cancelled,
                      ProviderIssue& issue,
                      bool cachedOnly)
{
  const auto findAccountTorrent = [&]() -> std::pair<bool, int64_t>
  {
    constexpr unsigned int pageSize = 200;
    for (unsigned int offset = 0; !cancelled; offset += pageSize)
    {
      const CVariant listing =
          ProviderJson(base + "mylist?bypass_cache=true&files=false&limit=" +
                      std::to_string(pageSize) + "&offset=" + std::to_string(offset),
                  cancelled, auth, "account-lookup", ProviderIssue::TorBoxUnavailable, issue);
      const CVariant& torrents = listing["data"];
      if (!listing["success"].asBoolean() || !torrents.isArray())
        break;
      for (auto it = torrents.begin_array(); it != torrents.end_array(); ++it)
      {
        if (NormalizeInfoHash((*it)["hash"].asString()) == identity.torrentHash)
          return {true, ReadId((*it)["id"])};
      }
      if (torrents.size() < pageSize)
        return {false, -1};
    }
    // A failed lookup cannot establish that the account needs a new torrent.
    return {true, -1};
  };

  const auto [found, existing] = findAccountTorrent();
  if (found || cancelled)
    return existing;

  constexpr char contentType[] = "Content-Type: multipart/form-data; boundary=KodiAppliance";
  const std::string post =
      "--KodiAppliance\r\nContent-Disposition: form-data; name=\"magnet\"\r\n\r\n"
      "magnet:?xt=urn:btih:" +
      identity.torrentHash +
      "\r\n--KodiAppliance\r\nContent-Disposition: form-data; name=\"add_only_if_cached\"\r\n\r\n"
      + (cachedOnly ? "true" : "false") + "\r\n--KodiAppliance--\r\n";
  const CVariant added = ProviderJson(base + "createtorrent", cancelled, auth, "cache-acquisition",
                                      cachedOnly ? ProviderIssue::Link : ProviderIssue::CacheFailed,
                                      issue, 5000, post, contentType);
  const CVariant& data = added["data"];
  if (added["success"].asBoolean() &&
      NormalizeInfoHash(data["hash"].asString()) == identity.torrentHash &&
      ReadId(data["torrent_id"]) >= 0)
    return ReadId(data["torrent_id"]);

  // The server may have accepted the POST before the client lost the reply.
  return findAccountTorrent().second;
}
} // namespace

int ProviderMessage(ProviderIssue issue)
{
  switch (issue)
  {
    case ProviderIssue::Account:
      return 42130;
    case ProviderIssue::NoDiscovery:
      return 42131;
    case ProviderIssue::SearchFailed:
      return 42132;
    case ProviderIssue::NoReleases:
      return 42133;
    case ProviderIssue::NoHashes:
      return 42134;
    case ProviderIssue::TorBoxUnavailable:
      return 42135;
    case ProviderIssue::Uncached:
      return 42136;
    case ProviderIssue::Member:
      return 42137;
    case ProviderIssue::Filtered:
      return 42138;
    case ProviderIssue::Link:
      return 42139;
    case ProviderIssue::Throttled:
      return 42140;
    case ProviderIssue::TimedOut:
      return 42141;
    case ProviderIssue::ProwlarrAuth:
      return 42142;
    case ProviderIssue::Playback:
      return 42143;
    case ProviderIssue::CacheFailed:
      return 42207;
    case ProviderIssue::CacheWaiting:
      return 42208;
    case ProviderIssue::CacheSubmitted:
    case ProviderIssue::NoIssue:
      break;
  }
  return 0;
}

// Private, account-scoped pointer to the last accepted download for this title.
// Even if a search result disappears, recheck its hash and exact member on Play.
static std::string DownloadPath(const CVariant& providers, const std::string& titleKey)
{
  using KODI::UTILITY::CDigest;
  const auto fixture = PlaybackFixture(providers);
  const auto account = fixture.empty() ? providers["torboxKey"].asString() : fixture;
  return std::string(ROOT) + "downloads/" +
         CDigest::Calculate(CDigest::Type::SHA256, account + ":" + titleKey);
}

struct DiscoveryState
{
  std::set<std::string> checked;
  bool searchPublic{true};
  bool searchBitSearch{true};
  RetrievalProgress& progress;
  std::vector<CacheOffer>& offers;
  bool searchProwlarr{true};
};

static std::vector<FileCandidate> DiscoverPass(const CVariant& entry,
                                               const CVariant& providers,
                                               const std::string& titleKey,
                                               const std::atomic_bool& cancelled,
                                               ProviderIssue& issue,
                                               bool wider,
                                               DiscoveryState& state)
{
  const std::string fixture = PlaybackFixture(providers);
  issue = ProviderIssue::NoDiscovery;
  const std::string query = entry["query"].asString();
  if (query.empty())
    return {};

  const bool cacheFixture = !fixture.empty() && providers["cacheFixture"].asBoolean();
  const bool publicFixture = !fixture.empty() && providers["publicDiscoveryFixture"].asBoolean();
  const bool both = !fixture.empty() && providers["combinedFixture"].asBoolean();
  const bool legacyFixture = !fixture.empty() && !cacheFixture && !publicFixture && !both;
  const std::string prowlarr = legacyFixture ? fixture : providers["prowlarr"].asString();
  const std::string apiKey = providers["prowlarrKey"].asString();
  const std::string torboxKey = providers["torboxKey"].asString();
  if (fixture.empty() && !TokenValid(torboxKey))
  {
    issue = ProviderIssue::Account;
    return {};
  }

  std::map<std::string, std::vector<FileEvidence>> releaseEvidence;
  std::map<std::string, CacheOffer> possible;
  unsigned int releasesSeen = 0;
  const auto addReleases = [&](const CVariant& releases, const std::string& provider)
  {
    if (!releases.isArray())
      return;
    if (issue == ProviderIssue::NoDiscovery)
      issue = ProviderIssue::NoReleases;
    const unsigned int count = std::min(releases.size(), RELEASE_LIMIT);
    releasesSeen += count;
    unsigned int proxyRequests = 0;
    const auto proxyDeadline = PlaybackClock::now() + std::chrono::seconds{4};
    for (unsigned int i = 0; i < count && !cancelled; ++i)
    {
      const auto& release = releases[i];
      auto hash = provider == "bitsearch" ? NormalizeInfoHash(release["infohash"].asString())
                                           : ProwlarrHash(release);
      if (hash.empty() && provider == "prowlarr" && proxyRequests < 6)
      {
        const auto proxy = ProwlarrProxy(release, prowlarr);
        const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
                                   proxyDeadline - PlaybackClock::now()).count();
        if (!proxy.empty() && remaining > 0)
        {
          ++proxyRequests;
          const auto reply = Request(proxy, cancelled, {}, {}, nullptr,
                                     static_cast<long>(std::min<int64_t>(remaining, 1500)),
                                     MAX_RESPONSE);
          if (reply.status == 200)
            hash = TorrentInfoHash(reply.body);
          else if (!reply.redirect.empty())
            hash = MagnetInfoHash(reply.redirect);
        }
      }
      if (hash.empty() || state.checked.count(hash))
        continue;
      FileEvidence evidence = NameEvidence(release["title"].asString(), true);
      evidence.reportedBy = provider;
      evidence.size = FileSize::FromMemberBytes(release["size"]);
      if (evidence.size.bytes)
        evidence.size.kind = SizeKind::PackTotal;
      const auto name = release["title"].asString();
      CVariant hint;
      hint["name"] = URIUtils::HasExtension(name, VIDEO_EXTENSIONS) ? name : name + ".mkv";
      if (name.size() <= 255 && name.find_first_of("/\\") == std::string::npos &&
          MatchesFile(hint, entry))
      {
        const auto seeds = ReadId(release["seeders"]);
        if (!possible.count(hash) || seeds > possible.at(hash).seeders)
          possible[hash] = {hash, name, seeds, evidence};
      }
      releaseEvidence[hash].push_back(std::move(evidence));
    }
    CLog::Log(LOGDEBUG, "Appliance: {} returned {} releases, {} proxy requests, {} distinct hashes so far",
              provider, count, proxyRequests, releaseEvidence.size());
  };
  const std::string episode = entry["episode"].asString();
  const std::string series = entry["seriesId"].asString();
  static const std::regex movieId(R"(movie:tmdb:([1-9][0-9]{0,9}))");
  static const std::regex seriesId(R"(tmdb:([1-9][0-9]{0,9}))");
  static const std::regex episodeNumber(R"(s([0-9]{2})e([0-9]{2,3}))");
  std::smatch id;
  std::smatch number;
  const bool numbered = std::regex_match(episode, number, episodeNumber);
  const bool bySeries = numbered && std::regex_match(series, id, seriesId);
  const auto season = numbered ? std::to_string(std::stoi(number[1].str())) : "";
  const auto standalone = episode.empty() ? query : query + " " + episode;
  const auto seasonCode = query + " " + episode.substr(0, 3);
  std::string dated;
  std::string hosted;
  if (wider && numbered && ValidAirDate(entry["airDate"].asString()))
  {
    auto date = entry["airDate"].asString();
    StringUtils::Replace(date, '-', '.');
    dated = query + " " + date;
    if (const auto host = TalkShowHost(entry); !host.empty())
      hosted = host + " " + date;
  }
  state.progress.phase = wider ? 42201 : 42200;
  // Workers only collect responses. Merge in a fixed order on this thread so
  // timing cannot affect rank, deduplication or a different provider's fallback.
  struct Search
  {
    std::string provider;
    bool& enabled;
    ProviderIssue issue{ProviderIssue::NoReleases};
    std::vector<CVariant> batches{};
  };
  state.searchPublic &= publicFixture || both ||
      (fixture.empty() && CEnvironment::getenv("APPLIANCE_BITSEARCH_EVALUATION") != "1");
  state.searchBitSearch &= cacheFixture || both || fixture.empty();
  state.searchProwlarr &= !prowlarr.empty() && (legacyFixture || !apiKey.empty());
  Search rar{"therarbg", state.searchPublic}, bit{"bitsearch", state.searchBitSearch},
      optional{"prowlarr", state.searchProwlarr};
  auto publicJob = std::async(std::launch::async, [&]
  {
    if (!rar.enabled)
      return;
    auto& issue = rar.issue;
    auto& batches = rar.batches;
    const auto search = [&](const std::string& parameters)
    {
      if (!cancelled && issue == ProviderIssue::NoReleases)
        batches.push_back(SearchPublicReleases(fixture.empty() ? PUBLIC_DISCOVERY : fixture, parameters,
                                         cancelled, issue));
    };
    if (wider)
    {
      if (!hosted.empty())
        search("&t=tvsearch&q=" + CURL::Encode(hosted));
      if (!dated.empty())
        search("&t=tvsearch&q=" + CURL::Encode(dated));
      if (bySeries)
        search("&t=tvsearch&q=" + CURL::Encode(standalone));
      search("&t=tvsearch&q=" + CURL::Encode(seasonCode));
      search("&t=tvsearch&q=" + CURL::Encode(query + " Season " + season));
    }
    else if (bySeries)
    {
      const auto request = "&t=tvsearch&tmdbid=" + id[1].str() + "&season=" + season;
      search(request + "&ep=" + std::to_string(std::stoi(number[2].str())));
      search(request);
    }
    else if (episode.empty() && std::regex_match(titleKey, id, movieId))
    {
      search("&t=movie&tmdbid=" + id[1].str());
      if (issue == ProviderIssue::NoReleases && !batches.empty() && batches.front().empty())
        search("&t=movie&q=" + CURL::Encode(query));
    }
    else
      search(std::string(episode.empty() ? "&t=movie&q=" : "&t=tvsearch&q=") +
             CURL::Encode(standalone));
  });
  auto bitJob = std::async(std::launch::async, [&]
  {
    if (!bit.enabled)
      return;
    auto& issue = bit.issue;
    auto& batches = bit.batches;
    const auto search = [&](const std::string& terms)
    {
      if (cancelled || issue != ProviderIssue::NoReleases)
        return;
      const auto reply = ProviderJson((!fixture.empty() ? fixture : BITSEARCH) +
                                          "/api/v1/search?limit=" + std::to_string(RELEASE_LIMIT) +
                                          "&q=" + CURL::Encode(terms),
                                      cancelled, {}, "bitsearch", ProviderIssue::SearchFailed, issue);
      if (reply["success"].asBoolean())
        batches.push_back(reply["results"]);
    };
    if (wider)
    {
      if (!hosted.empty())
        search(hosted);
      if (!dated.empty())
        search(dated);
      search(query + " Season " + season);
    }
    else
    {
      search(standalone);
      if (!episode.empty())
        search(seasonCode);
    }
  });
  if (optional.enabled && !cancelled)
  {
    auto& issue = optional.issue;
    const auto& fallback = !hosted.empty() ? hosted
                           : !dated.empty() && entry["talkShow"].asBoolean() ? dated
                                                                             : seasonCode;
    const auto releases = ProviderJson(prowlarr + "/api/v1/search?type=search&limit=" +
                                            std::to_string(RELEASE_LIMIT) + "&query=" +
                                            CURL::Encode(wider ? fallback : query),
                                        cancelled, apiKey.empty() ? "" : "X-Api-Key: " + apiKey,
                                        "prowlarr", ProviderIssue::SearchFailed, issue,
                                        wider ? 5000 : 15000);
    if (releases.isArray())
      optional.batches.push_back(releases);
  }
  publicJob.get();
  bitJob.get();
  if (cancelled)
    return {};
  for (auto* result : {&rar, &bit, &optional})
  {
    if (!result->enabled)
      continue;
    result->enabled = result->issue == ProviderIssue::NoReleases;
    if (!result->enabled && issue == ProviderIssue::NoDiscovery)
      issue = result->issue;
    for (const auto& batch : result->batches)
      addReleases(batch, result->provider);
  }
  if (!wider && !legacyFixture)
  {
    const auto saved = NormalizeInfoHash(ReadState(DownloadPath(providers, titleKey)));
    if (!saved.empty())
      releaseEvidence.try_emplace(saved);
  }
  if (releaseEvidence.empty())
  {
    if (releasesSeen && issue == ProviderIssue::NoReleases)
      issue = ProviderIssue::NoHashes;
    return {};
  }
  for (const auto& [hash, evidence] : releaseEvidence)
    state.checked.insert(hash);
  issue = ProviderIssue::Uncached;

  const std::string base = (fixture.empty() ? TORBOX : fixture) + std::string(TORBOX_TORRENTS);
  const std::string auth = fixture.empty() ? "Authorization: Bearer " + torboxKey : "";
  std::vector<FileCandidate> candidates;
  state.progress.phase = 42202;
  const CVariant listing =
      ProviderJson(base + "mylist?files=true&limit=" + std::to_string(TORRENT_LIMIT), cancelled, auth,
                   "account-list", ProviderIssue::TorBoxUnavailable, issue);
  const CVariant& torrents = listing["data"];
  std::set<std::string> inAccount;
  if (listing["success"].asBoolean() && torrents.isArray())
  {
    for (unsigned int i = 0; i < std::min(torrents.size(), TORRENT_LIMIT); ++i)
    {
      const auto& torrent = torrents[i];
      const std::string hash = NormalizeInfoHash(torrent["hash"].asString());
      if (!releaseEvidence.count(hash))
        continue;
      if (!TorrentReady(torrent) || !torrent["files"].isArray() || torrent["files"].empty())
      {
        const auto status = torrent["download_state"].asString();
        if (status == "failed" || status == "error" || status == "cancelled")
        {
          inAccount.insert(hash);
          issue = ProviderIssue::CacheFailed;
          continue;
        }
        const auto id = ReadId(torrent["id"]);
        if (id >= 0 && (!torrent["download_finished"].asBoolean()) &&
            (possible.count(hash) || releaseEvidence.at(hash).empty()))
        {
          auto offer = possible.count(hash) ? possible.at(hash) : CacheOffer{hash, query, -1, {}};
          offer.pendingId = id;
          state.offers.push_back(std::move(offer));
          inAccount.insert(hash);
        }
        continue;
      }
      inAccount.insert(hash);
      const CVariant selected = SelectFile(torrent["files"], entry, torrent["name"].asString());
      if (issue == ProviderIssue::Uncached)
        issue = ProviderIssue::Member;
      if (!selected.isNull())
        candidates.push_back(ConfirmedCandidate(titleKey, hash, selected, torrent,
                                                ReadId(torrent["id"]), releaseEvidence.at(hash)));
    }
  }

  if (cacheFixture || publicFixture || both || fixture.empty())
  {
    state.progress.phase = 42203;
    std::set<std::string> batch;
    const auto checkCached = [&](const std::string& hashes)
    {
      const CVariant reply = ProviderJson(base + "checkcached?format=object&list_files=true" + hashes,
                                          cancelled, auth, "cache-check", ProviderIssue::TorBoxUnavailable, issue);
      if (!reply["success"].asBoolean() || !reply["data"].isObject())
        return;
      for (auto it = reply["data"].begin_map(); it != reply["data"].end_map(); ++it)
      {
        const std::string hash = NormalizeInfoHash(it->first);
        if (!batch.count(hash))
          continue;
        batch.erase(hash);
        if (issue == ProviderIssue::Uncached)
          issue = ProviderIssue::Member;
        const CVariant selected =
            MatchingMember(it->second["files"], entry, it->second["name"].asString());
        if (!selected.isNull())
          candidates.push_back(ConfirmedCandidate(titleKey, hash, selected, it->second, -1,
                                                  releaseEvidence.at(hash)));
      }
      // Offer only explicit misses from successful checks, never ambiguous hits.
      for (const auto& hash : batch)
        if (possible.count(hash))
          state.offers.push_back(possible.at(hash));
    };
    // Bound each cache reply independently of the number of discovery sources.
    unsigned int count = 0;
    std::string hashes;
    for (const auto& [hash, evidence] : releaseEvidence)
    {
      if (inAccount.count(hash))
        continue;
      batch.insert(hash);
      hashes += "&hash=" + hash;
      if (++count % RELEASE_LIMIT == 0)
      {
        checkCached(hashes);
        hashes.clear();
        batch.clear();
      }
    }
    if (!hashes.empty())
      checkCached(hashes);
  }
  CLog::Log(LOGDEBUG, "Appliance: {} releases, {} distinct hashes, {} matched account hashes, {} playable routes",
            releasesSeen, releaseEvidence.size(), inAccount.size(), candidates.size());
  if (!candidates.empty())
    issue = ProviderIssue::NoIssue;
  return candidates;
}

std::vector<FileCandidate> Discover(const CVariant& entry,
                                    const CVariant& providers,
                                    const std::string& titleKey,
                                    const std::atomic_bool& cancelled,
                                    ProviderIssue& issue,
                                    RetrievalProgress& progress,
                                    std::vector<CacheOffer>& offers)
{
  DiscoveryState state{{}, true, true, progress, offers};
  auto files = DiscoverPass(entry, providers, titleKey, cancelled, issue, false, state);
  // Keep the same cancellation token and playback deadline. Alternate search
  // terms may reveal a pack, but never change the requested episode identity.
  static const std::regex marker("s[0-9]{2}e[0-9]{2,3}");
  if (cancelled || !files.empty() || !std::regex_match(entry["episode"].asString(), marker) ||
      (issue != ProviderIssue::NoReleases && issue != ProviderIssue::NoHashes &&
       issue != ProviderIssue::Uncached && issue != ProviderIssue::Member))
    return files;

  ProviderIssue fallback{};
  files = DiscoverPass(entry, providers, titleKey, cancelled, fallback, true, state);
  if (!files.empty() || fallback == ProviderIssue::Member ||
      (fallback == ProviderIssue::Uncached && issue != ProviderIssue::Member))
    issue = fallback;
  return files;
}

std::optional<CacheOffer> ChooseCacheOffer(const std::vector<CacheOffer>& offers,
                                          const TitleContext& title,
                                          const SelectionPreferences& preferences,
                                          const DeviceCapabilities& device)
{
  std::map<std::string, const CacheOffer*> byHash;
  std::vector<FileCandidate> proposals;
  for (const auto& offer : offers)
  {
    if ((offer.seeders == 0 && offer.pendingId < 0) ||
        std::any_of(preferences.skipped.begin(), preferences.skipped.end(),
                    [&](const auto& skip) { return skip.torrentHash == offer.hash; }))
      continue;
    auto hint = offer.evidence;
    hint.titleKey = title.key;
    proposals.push_back({{Tier::Remote, offer.hash, offer.name}, {}, {hint}});
    byHash[offer.hash] = &offer;
  }
  // Prefer healthy swarms, then preserve the profile order within each band.
  // A release's total bytes cannot establish the size of the selected member.
  int best = -1;
  std::optional<CacheOffer> chosen;
  for (const auto& ranked : RankFiles(std::move(proposals), title, preferences, device))
  {
    const auto& offer = *byHash.at(ranked.file.identity.torrentHash);
    const int health = offer.pendingId >= 0 ? 3
                       : offer.seeders >= 10 ? 2
                       : offer.seeders > 0   ? 1
                                             : 0;
    if (health > best)
    {
      chosen = offer;
      best = health;
    }
  }
  return chosen;
}

std::vector<FileCandidate> RequestCache(const CacheOffer& offer,
                                        const CVariant& entry,
                                        const CVariant& providers,
                                        const std::string& titleKey,
                                        const std::atomic_bool& cancelled,
                                        RetrievalProgress& progress,
                                        ProviderIssue& issue,
                                        bool later)
{
  const auto fixture = PlaybackFixture(providers);
  const auto key = providers["torboxKey"].asString();
  issue = ProviderIssue::CacheFailed;
  if (NormalizeInfoHash(offer.hash).empty() || (fixture.empty() && !TokenValid(key)))
    return {};
  const auto base = (fixture.empty() ? TORBOX : fixture) + std::string(TORBOX_TORRENTS);
  const std::string auth = fixture.empty() ? "Authorization: Bearer " + key : "";
  const auto id = offer.pendingId >= 0
                      ? offer.pendingId
                      : AcquireTorrent(base, auth, {Tier::Remote, offer.hash, {}}, cancelled,
                                       issue, false);
  if (id < 0)
    return {};
  if (!cancelled && offer.pendingId < 0 &&
      !WriteState(DownloadPath(providers, titleKey), offer.hash, true))
    CLog::Log(LOGWARNING, "Appliance: could not remember TorBox request");
  issue = ProviderIssue::CacheFailed;
  if (later)
  {
    issue = ProviderIssue::CacheSubmitted;
    return {};
  }
  progress.phase = 42205;
  const auto torrentId = std::to_string(id);
  while (!cancelled)
  {
    const auto reply = ProviderJson(base + "mylist?bypass_cache=true&files=true&id=" + torrentId,
                                    cancelled, auth, "cache-progress",
                                    ProviderIssue::TorBoxUnavailable, issue);
    if (!reply["success"].asBoolean())
      return {};
    const auto& torrent = reply["data"];
    if (ReadId(torrent["id"]) != id || NormalizeInfoHash(torrent["hash"].asString()) != offer.hash)
      return {};
    if (TorrentReady(torrent) && torrent["files"].isArray() && !torrent["files"].empty())
    {
      const auto selected = SelectFile(torrent["files"], entry, torrent["name"].asString());
      if (selected.isNull())
      {
        issue = ProviderIssue::Member;
        return {};
      }
      issue = ProviderIssue::NoIssue;
      return {ConfirmedCandidate(titleKey, offer.hash, selected, torrent, id, {offer.evidence})};
    }
    const auto status = torrent["download_state"].asString();
    if (status == "failed" || status == "error" || status == "cancelled")
      return {};
    progress.phase = status == "stalled" ? 42210 : status == "queued" ? 42211 : 42205;
    const double fraction = torrent["progress"].asDouble(-1);
    progress.percent = fraction >= 0 && fraction <= 1 ? static_cast<int>(fraction * 100) : -1;
    for (int tick = 0; tick < 30 && !cancelled; ++tick)
      std::this_thread::sleep_for(std::chrono::milliseconds{100});
  }
  return {};
}

std::string Resolve(const CVariant& providers,
                    const ResolverRoute& route,
                    const FileIdentity& identity,
                    const CVariant& entry,
                    const std::atomic_bool& cancelled,
                    ProviderIssue& issue)
{
  issue = ProviderIssue::Link;
  if (route.torrentId.empty() || route.fileId.empty())
    return {};

  const std::string fixture = PlaybackFixture(providers);
  const std::string key = providers["torboxKey"].asString();
  if (fixture.empty() && !TokenValid(key))
  {
    issue = ProviderIssue::Account;
    return {};
  }

  const std::string base = (fixture.empty() ? TORBOX : fixture) + std::string(TORBOX_TORRENTS);
  std::string torrentId = route.torrentId;
  std::string fileId = route.fileId;
  if (route.provider == TORBOX_CACHE_ROUTE)
  {
    if (NormalizeInfoHash(identity.torrentHash).empty() || identity.torrentHash != torrentId ||
        identity.member != fileId)
      return {};
    const std::string auth = fixture.empty() ? "Authorization: Bearer " + key : "";
    const int64_t acquired = AcquireTorrent(base, auth, identity, cancelled, issue, true);
    if (acquired < 0)
      return {};
    torrentId = std::to_string(acquired);
    // A cache-only add can succeed before the account exposes the member IDs.
    // Poll only the account entry, never submit another add.
    CVariant selected;
    std::string member;
    for (unsigned int check = 0; check < 3 && !cancelled; ++check)
    {
      const CVariant reply = ProviderJson(base + "mylist?bypass_cache=true&files=true&id=" + torrentId,
                                          cancelled, auth, "account-member",
                                          ProviderIssue::TorBoxUnavailable, issue);
      if (!reply["success"].asBoolean())
        return {};
      const auto& torrent = reply["data"];
      if (ReadId(torrent["id"]) != acquired ||
          NormalizeInfoHash(torrent["hash"].asString()) != identity.torrentHash)
        return {};
      if (TorrentReady(torrent) && torrent["files"].isArray() && !torrent["files"].empty())
      {
        selected = SelectFile(torrent["files"], entry, torrent["name"].asString());
        member = MemberPath(selected, torrent);
        break;
      }
      if (check < 2)
      {
        const auto next = PlaybackClock::now() + std::chrono::milliseconds{250 * (check + 1)};
        while (!cancelled && PlaybackClock::now() < next)
          std::this_thread::sleep_for(std::chrono::milliseconds{20});
      }
    }
    if (member != identity.member)
    {
      issue = ProviderIssue::Member;
      return {};
    }
    fileId = std::to_string(ReadId(selected["id"]));
  }
  else if (route.provider != TORBOX_PROVIDER)
    return {};

  const CVariant response =
      ProviderJson(base + "requestdl?" + (fixture.empty() ? "token=" + CURL::Encode(key) + "&" : "") +
                  "torrent_id=" + CURL::Encode(torrentId) + "&file_id=" + CURL::Encode(fileId),
              cancelled, {}, "file-link", ProviderIssue::Link, issue);
  if (!response["success"].asBoolean())
    return {};

  const std::string path = response["data"].asString();
  const CURL url(path);
  return IsHttp(url) && (!fixture.empty() || url.IsProtocol("https")) ? path : std::string{};
}
} // namespace KODI::APPLIANCE
