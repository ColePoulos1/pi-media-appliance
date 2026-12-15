/*
 *  Copyright (C) 2026 Team Kodi
 *  This file is part of Kodi - https://kodi.tv
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSES/README.md for more information.
 */

#include "AppliancePlayback.h"

#include "ApplianceTorrent.h"

#include "FileItem.h"
#include "LangInfo.h"
#include "ServiceBroker.h"
#include "URL.h"
#include "Util.h"
#include "application/ApplicationPlayer.h"
#include "cores/IPlayer.h"
#include "cores/VideoPlayer/Interface/StreamInfo.h"
#include "dialogs/GUIDialogKaiToast.h"
#include "dialogs/GUIDialogOK.h"
#include "dialogs/GUIDialogProgress.h"
#include "dialogs/GUIDialogSelect.h"
#include "favourites/FavouritesService.h"
#include "filesystem/Directory.h"
#include "filesystem/DllLibCurl.h"
#include "filesystem/File.h"
#include "filesystem/SpecialProtocol.h"
#include "guilib/GUIComponent.h"
#include "guilib/GUIKeyboardFactory.h"
#include "guilib/GUIWindowManager.h"
#include "guilib/LocalizeStrings.h"
#include "platform/Environment.h"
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

#ifndef TARGET_WINDOWS
#include <unistd.h>
#endif

namespace KODI::APPLIANCE
{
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
  if (value.empty() || StringUtils::EqualsNoCase(value, "und") ||
      StringUtils::EqualsNoCase(value, "zxx") || StringUtils::EqualsNoCase(value, "mul"))
    return {};
  const auto primary = value.substr(0, value.find_first_of("-_"));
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

bool FullSubtitle(const SubtitleStreamInfo& info)
{
  return info.valid && !(info.flags & (FLAG_FORCED | FLAG_COMMENT | FLAG_LYRICS | FLAG_KARAOKE));
}

std::string ChoicePath(const PlaybackLanguage& language)
{
  std::string filename = language.key;
  StringUtils::Replace(filename, ':', '-');
  return std::string(ROOT) + "language/" + filename;
}

LanguageChoice ReadChoice(const PlaybackLanguage& language)
{
  XFILE::CFile file;
  char value = 0;
  if (file.Open(ChoicePath(language)) && file.GetLength() == 1 && file.Read(&value, 1) == 1)
  {
    if (value == 's')
      return LanguageChoice::Sub;
    if (value == 'd')
      return LanguageChoice::Dub;
  }
  return LanguageChoice::Ordinary;
}

bool WriteState(const std::string& path, const std::string& value, bool privateFile = false)
{
  XFILE::CDirectory::Create(URIUtils::GetDirectory(path));
  const auto target = std::filesystem::u8path(CSpecialProtocol::TranslatePath(path));
  std::string pending = path + ".tmp";
#ifndef TARGET_WINDOWS
  if (privateFile)
  {
    pending = CSpecialProtocol::TranslatePath(path) + ".XXXXXX";
    const int descriptor = mkstemp(pending.data());
    if (descriptor == -1)
      return false;
    close(descriptor);
  }
#else
  (void)privateFile;
#endif
  XFILE::CFile file;
  if (!file.OpenForWrite(pending, true))
  {
    if (privateFile)
      XFILE::CFile::Delete(pending);
    return false;
  }
  const bool written = file.Write(value.data(), value.size()) == static_cast<ssize_t>(value.size());
  file.Flush();
  file.Close();
  std::error_code error;
  if (written)
    std::filesystem::rename(std::filesystem::u8path(CSpecialProtocol::TranslatePath(pending)),
                            target, error);
  if (!written || error)
  {
    XFILE::CFile::Delete(pending);
    return false;
  }
  return true;
}

bool SaveChoice(const PlaybackLanguage& language, LanguageChoice choice)
{
  const std::string path = ChoicePath(language);
  if (choice == LanguageChoice::Ordinary)
    return !XFILE::CFile::Exists(path) || XFILE::CFile::Delete(path);
  return WriteState(path, choice == LanguageChoice::Sub ? "s" : "d");
}

std::string LanguageName(const std::string& code)
{
  std::string name;
  return g_LangCodeExpander.Lookup(code, name) ? name : code;
}

std::string ChoiceLabel(const PlaybackLanguage& language, LanguageChoice choice)
{
  if (choice == LanguageChoice::Dub)
    return StringUtils::Format(g_localizeStrings.Get(42012), LanguageName(language.audio));
  return StringUtils::Format(g_localizeStrings.Get(42011), LanguageName(language.original),
                             LanguageName(language.subtitles));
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

std::string ReadState(const std::string& path)
{
  XFILE::CFile file;
  if (!file.Open(path))
    return {};

  const int64_t length = file.GetLength();
  if (length <= 0 || length > static_cast<int64_t>(MAX_RESPONSE))
    return {};
  std::string data(static_cast<size_t>(length), '\0');
  if (file.Read(data.data(), data.size()) != static_cast<ssize_t>(data.size()))
    return {};
  return data;
}

CVariant ReadJson(const std::string& path)
{
  const std::string data = ReadState(path);
  CVariant json;
  if (data.empty() || !CJSONVariantParser::Parse(data, json))
    return {};
  return json;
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
};

HttpReply Request(const std::string& url,
                  const std::atomic_bool& cancelled,
                  const std::string& header,
                  const std::string& post,
                  const char* contentType,
                  long timeoutMs,
                  size_t limit)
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
  g_curlInterface.easy_setopt(curl.get(), CURLOPT_CONNECTTIMEOUT_MS, 2500L);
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
  for (char& ch : value)
  {
    if (ch == '.' || ch == '_' || ch == '-')
      ch = ' ';
  }
  static const std::regex spaces(" +");
  value = std::regex_replace(value, spaces, " ");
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
      R"( (?:2160p|1080[pi]|720p|576p|480p|web dl|webdl|web rip|webrip|blu ray|bluray|bdrip|brrip|dvdrip|hdtv|remux|x264|x265|hevc)(?: |$))");
  std::smatch match;
  return std::regex_search(stem, match, suffix) ? match.position() : std::string::npos;
}

bool MatchesFile(const CVariant& file, const CVariant& entry)
{
  std::string path = file["name"].asString();
  if (path.size() > 4096)
    return false;
  StringUtils::Replace(path, '\\', '/');
  const std::string name = URIUtils::GetFileName(path);
  if (name.size() > 255 || !URIUtils::HasExtension(name, VIDEO_EXTENSIONS))
    return false;

  const auto titleWords = [](std::string text)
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
  };
  std::string stem = titleWords(name.substr(0, name.rfind('.')));
  const std::string title = titleWords(entry["title"].asString());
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
    const std::string query = titleWords(entry["query"].asString());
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
           titleWords(name.substr(0, dash)) == expected;
  }

  static const std::regex episodeNumber("s[0-9]{2}e[0-9]{2,3}");
  if (!std::regex_match(episode, episodeNumber))
    return false;

  const auto series = titleWords(entry["query"].asString());
  if (series.empty())
    return false;

  const auto components = StringUtils::Split(path, '/');
  const auto parent = components.size() < 2 ? "" : titleWords(components[components.size() - 2]);
  if (parent == "sample" || parent == "samples" || parent == "trailers")
    return false;

  // Many releases omit the episode title entirely. Require an exact series
  // and season/episode marker, and reject any conflicting title or range.
  const auto season = episode.substr(1, 2);
  const auto number = episode.substr(4);
  const auto alternate = std::to_string(std::stoi(season)) + "x" + number;
  const auto matchesEpisode = [&](const std::string& prefix)
  {
    return stem == prefix + episode || stem == prefix + episode + " " + title ||
           stem == prefix + alternate || stem == prefix + alternate + " " + title;
  };
  if (matchesEpisode(series + " "))
    return true;

  // Packs often put the show and season in directories instead of repeating
  // them in each file. Bare episode numbers still need a title and season.
  if (components.size() < 2)
    return false;
  const auto seasonLabel = "season " + std::to_string(std::stoi(season));
  const auto seasonPadded = "season " + season;
  const auto seasonCode = "s" + season;
  const bool underSeries =
      components.size() >= 3 && titleWords(components[components.size() - 3]) == series;
  const bool seasonFolder =
      (underSeries && (parent == seasonCode || parent == seasonLabel || parent == seasonPadded)) ||
      parent == series + " " + seasonCode || parent == series + " " + seasonLabel ||
      parent == series + " " + seasonPadded;
  const bool showFolder = parent == series || seasonFolder;
  if (showFolder && matchesEpisode(""))
    return true;
  return seasonFolder && (stem == number + " " + title || stem == "e" + number + " " + title ||
                          stem == std::to_string(std::stoi(number)) + " " + title);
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

  const std::string normalized = Words(name);
  const size_t suffix = containsTitle ? ReleaseSuffix(normalized) : 0;
  if (suffix == std::string::npos)
    return evidence;

  const std::string words = " " + normalized.substr(suffix) + " ";
  const auto has = [&](const char* word) { return words.find(word) != std::string::npos; };
  if (has(" 2160p "))
    evidence.resolution = 2160;
  else if (has(" 1080p "))
    evidence.resolution = 1080;
  else if (has(" 720p "))
    evidence.resolution = 720;
  else if (has(" 480p "))
    evidence.resolution = 480;

  if (has(" hevc ") || has(" x265 ") || has(" h265 ") || has(" h 265 "))
    evidence.codec = "hevc";
  else if (has(" av1 "))
    evidence.codec = "av1";
  else if (has(" vp9 "))
    evidence.codec = "vp9";
  else if (has(" x264 ") || has(" h264 ") || has(" h 264 "))
    evidence.codec = "h264";

  if (has(" remux "))
    evidence.source = Source::Remux;
  else if (has(" bluray ") || has(" blu ray "))
    evidence.source = Source::BluRay;
  else if (has(" web dl ") || has(" webdl "))
    evidence.source = Source::WebDl;

  if (has(" dolby vision ") || has(" dovi "))
    evidence.hdr = "dolbyvision";
  else if (has(" hdr10+ ") || has(" hdr10plus "))
    evidence.hdr = "hdr10plus";
  else if (has(" hdr10 "))
    evidence.hdr = "hdr10";
  else if (has(" hlg "))
    evidence.hdr = "hlg";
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

bool TrackMismatch(const TrackEvidence& tracks,
                   const std::string& required,
                   const std::string& fallback = {})
{
  return tracks.verified && !required.empty() && !tracks.languages.count(required) &&
         (fallback.empty() || !tracks.languages.count(fallback));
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
  int tracks{0};
  double quality{0.0};
  std::array<size_t, 5> sort{};
};

std::optional<OrderedFile> Evaluate(FileCandidate file,
                                    const TitleContext& title,
                                    const SelectionPreferences& preferences,
                                    const DeviceCapabilities& device)
{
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
        (IsHdr(report.hdr) && IsExcluded(report.hdr, hdrFormats)) ||
        TrackMismatch(report.audio, preferences.requiredAudio) ||
        TrackMismatch(report.subtitles, preferences.requiredSubtitles,
                      preferences.fallbackSubtitles))
      return std::nullopt;

    matched |= !report.titleKey.empty();
    available |= report.availability != Availability::Unavailable;
    if (report.size.kind >= SizeKind::Estimate && report.size.bytes &&
        std::tie(report.size.kind, report.size.bytes) > std::tie(size.kind, size.bytes))
      size = report.size;

    audio = std::max(audio, TrackScore(report.audio, preferences.requiredAudio));
    const int preferred = TrackScore(report.subtitles, preferences.requiredSubtitles);
    const int fallback = TrackScore(report.subtitles, preferences.fallbackSubtitles);
    subtitles = std::max(subtitles, preferred ? preferred + 1 : fallback);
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

  const std::set<ResolverRoute> routes(file.routes.begin(), file.routes.end());
  file.routes.assign(routes.begin(), routes.end());
  for (const auto& route : file.routes)
    result.sort[4] =
        std::max(result.sort[4], SortPreference(preferences.providerOrder, route.provider));

  result.tracks = audio + subtitles;
  result.quality = result.ranked.sizeScore + (source >= Source::BluRay ? 0.15 : 0.0) +
                   (supportedHdr ? 0.1 : 0.0);
  result.ranked.file = std::move(file);
  return result;
}
} // namespace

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

void PlaybackHistory::Stopped(int profile, const std::string& title, Stop stop)
{
  for (auto it = m_stops.begin(); it != m_stops.end();)
    it = stop.time >= it->second.time + QUICK_REPLAY_WINDOW ? m_stops.erase(it) : std::next(it);
  m_stops[{profile, title}] = std::move(stop);
}

void PlaybackHistory::Started(int profile, const std::string& title)
{
  m_stops.erase({profile, title});
}

const PlaybackHistory::Stop* PlaybackHistory::RecentStop(int profile,
                                                        const std::string& title,
                                                        PlaybackClock::time_point now)
{
  const auto stop = m_stops.find({profile, title});
  if (stop != m_stops.end() && now < stop->second.time + QUICK_REPLAY_WINDOW)
    return &stop->second;
  return nullptr;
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

  std::map<FileIdentity, size_t> positions;
  std::vector<FileCandidate> merged;
  for (auto& candidate : candidates)
  {
    if (!NormalizeIdentity(candidate.identity) || skipped.count(candidate.identity))
      continue;
    const auto [position, inserted] = positions.try_emplace(candidate.identity, merged.size());
    if (inserted)
    {
      merged.push_back(std::move(candidate));
      continue;
    }
    auto& file = merged[position->second];
    file.routes.insert(file.routes.end(), std::make_move_iterator(candidate.routes.begin()),
                       std::make_move_iterator(candidate.routes.end()));
    file.evidence.insert(file.evidence.end(), std::make_move_iterator(candidate.evidence.begin()),
                         std::make_move_iterator(candidate.evidence.end()));
  }

  std::vector<OrderedFile> ordered;
  for (auto& file : merged)
  {
    if (auto eligible = Evaluate(std::move(file), title, preferences, device))
      ordered.push_back(std::move(*eligible));
  }
  std::stable_sort(ordered.begin(), ordered.end(),
                   [](const auto& left, const auto& right)
                   {
                     const auto& a = left.ranked.file.identity;
                     const auto& b = right.ranked.file.identity;
                     if (a.tier != b.tier)
                       return a.tier < b.tier;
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

bool HasKnownLanguage(const std::vector<RankedFile>& files, const SelectionPreferences& preferences)
{
  for (const auto& candidate : files)
  {
    bool audio = false;
    bool subtitles = preferences.requiredSubtitles.empty();
    for (const auto& evidence : candidate.file.evidence)
    {
      audio |= evidence.audio.verified && evidence.audio.languages.count(preferences.requiredAudio);
      subtitles |= evidence.subtitles.verified &&
                   (evidence.subtitles.languages.count(preferences.requiredSubtitles) ||
                    evidence.subtitles.languages.count(preferences.fallbackSubtitles));
    }
    if (audio && subtitles)
      return true;
  }
  return false;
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
  std::string provider, id;
  if (!CUtil::GetFilenameIdentifier(name, provider, id) || provider != "tmdb" || !ValidTmdbId(id))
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

bool SaveDocument(const std::string& path, const CVariant& document)
{
  std::string json;
  return CJSONVariantWriter::Write(document, json, true) && json.size() <= MAX_RESPONSE &&
         WriteState(path, json);
}

bool AddLocalCopy(const std::string& root,
                  const Title& title,
                  const std::string& folder,
                  const std::string& path,
                  CVariant entry)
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
  entry["episode"] = title.episode;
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

bool HasDownloadedCopy(const Title& title)
{
  const auto entry = LoadIndexEntry(title);
  const auto& copies = entry["local"];
  return copies.isArray() &&
         std::any_of(copies.begin_array(), copies.end_array(),
                     [](const CVariant& copy) { return !LocalPath(copy).empty(); });
}

std::set<int> DownloadedSeasons(int64_t showId)
{
  const std::string directory =
      std::string(ROOT) + "library/shows/tv-tmdb-" + std::to_string(showId) + "/";
  std::set<int> seasons;
  CFileItemList anchors;
  if (XFILE::CDirectory::Exists(directory) &&
      XFILE::CDirectory::GetDirectory(directory, anchors, ".mkv", XFILE::DIR_FLAG_NO_FILE_DIRS))
  {
    for (const auto& anchor : anchors)
    {
      const auto title = GetTitle(*anchor);
      if (!title.episode.empty())
      {
        const auto season = StringUtils::ToUint32(title.episode.substr(1, 2));
        if (!seasons.count(season) && HasDownloadedCopy(title))
          seasons.insert(season);
      }
    }
  }
  return seasons;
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
    CVariant entry = ReadJson(IndexPath(root, title));
    const auto& copies = std::as_const(entry)["local"];
    if (!copies.isArray())
      continue;
    bool changed = false;
    CVariant retained(CVariant::VariantTypeArray);
    for (auto it = copies.begin_array(); it != copies.end_array(); ++it)
    {
      CVariant copy = *it;
      if (copy.isObject() && copy.isMember("folders"))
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
      continue;
    entry["local"] = std::move(retained);
    if (!SaveDocument(IndexPath(root, title), entry))
      return false;
  }
  folders.erase(folder);
  return SaveDocument(root + "folders.json", folders);
}

bool MatchMediaFile(const std::string& folder, const std::string& path, const Title& title)
{
  std::unique_lock lock(titleIndexMutex);
  auto folders = MediaFolders();
  if (!folders.isMember(folder) || !IsLocalVideo(path, CURL(path)) ||
      !URIUtils::PathHasParent(path, folder) || title.key.empty())
    return false;
  auto& source = folders[folder];
  source["manual"][path] = title.key;
  source["unmatched"].erase(path);
  return AddLocalCopy(ROOT, title, folder, path, LoadIndexEntry(title, ROOT)) &&
         SaveDocument(std::string(ROOT) + "folders.json", folders);
}

std::optional<std::set<std::string>> ImportMediaFolder(const std::string& folder,
                                                     const std::string& root)
{
  const std::string library = root + "library/";
  const CURL source(folder);
  if ((!source.GetProtocol().empty() && !source.IsProtocol("smb") && !source.IsProtocol("nfs")) ||
      !CURL::IsFullPath(folder) || !source.GetUserName().empty() || !source.GetPassWord().empty() ||
      URIUtils::PathHasParent(URIUtils::GetRealPath(folder), library))
    return {};

  CFileItemList first;
  if (!XFILE::CDirectory::GetDirectory(folder, first, LOCAL_VIDEO_EXTENSIONS,
                                       XFILE::DIR_FLAG_NO_FILE_DIRS))
    return {};
  CFileItemList files;
  std::vector<std::pair<CFileItemPtr, int>> entries;
  for (const auto& file : first)
    entries.emplace_back(file, 0);
  std::set<std::string> visited{folder};
  while (!entries.empty())
  {
    auto [file, depth] = std::move(entries.back());
    entries.pop_back();
    if (!file->m_bIsFolder)
    {
      files.Add(file);
      continue;
    }
    const CURL url(file->GetPath());
    const auto directory = URIUtils::GetRealPath(url.GetWithoutUserDetails());
    // shortcut: bound traversal depth for SMB aliases or symlink loops, lift with stable VFS IDs.
    if (depth >= 32 || !URIUtils::PathHasParent(directory, folder) ||
        URIUtils::PathHasParent(directory, library) || !visited.insert(directory).second)
      continue;
    CFileItemList children;
    if (XFILE::CDirectory::GetDirectory(directory, children, LOCAL_VIDEO_EXTENSIONS,
                                       XFILE::DIR_FLAG_NO_FILE_DIRS))
    {
      for (const auto& child : children)
        entries.emplace_back(child, depth + 1);
    }
  }

  std::unique_lock lock(titleIndexMutex);
  auto anchorPaths = FindAnchors(library);
  CVariant folders = ReadJson(root + "folders.json");
  auto& sourceRecord = folders[folder];
  std::map<std::string, CVariant> known;
  for (const auto& [key, path] : anchorPaths)
  {
    const auto title = GetTitle(CFileItem(path, false), library);
    known.emplace(key, LoadIndexEntry(title, root));
  }

  std::set<std::string> scanPaths;
  for (const auto& file : files)
  {
    const std::string path = URIUtils::GetRealPath(CURL(file->GetPath()).GetWithoutUserDetails());
    if (file->m_bIsFolder || !IsLocalVideo(path, CURL(path)) ||
        !GetTitle(*file, library).key.empty())
      continue;

    const auto manual = std::as_const(sourceRecord)["manual"][path].asString();
    std::string nfo = ReadState(URIUtils::ReplaceExtension(path, ".nfo"));
    if (nfo.empty() && manual.empty())
      nfo = MovieNfoFromFilename(URIUtils::GetFileName(path));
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
        showNfo = ReadState(dir + "tvshow.nfo");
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
    else if (nfo.empty() && manual.empty())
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
      sourceRecord["unmatched"][path] = true;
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
  if (sourceRecord.isNull())
    sourceRecord = CVariant(CVariant::VariantTypeObject);
  if (!SaveDocument(root + "folders.json", folders) || files.IsEmpty())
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

void ApplySelectionSettings(SelectionPreferences& preferences)
{
  const auto settings = CServiceBroker::GetSettingsComponent()->GetSettings();
  const auto limit = [&](const char* id)
  {
    return StringUtils::ToUint32(settings->GetString(id));
  };
  preferences.profile = GetQualityProfile();
  preferences.maxStreamBytes = limit("appliance.streamsize") * 1'000'000'000ULL;
  preferences.maxStreamBitsPerSecond = limit("appliance.bandwidth") * 1'000'000ULL;
  preferences.capabilityOverrides.maxResolution = limit("appliance.maxresolution");
}

DeviceCapabilities GetPlaybackDevice()
{
  DeviceCapabilities device;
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

PlaybackLanguage GetPlaybackLanguage(const Title& title,
                                     const CFileItem& item,
                                     const CVariant& entry)
{
  const bool episode = !title.episode.empty();
  const char* setting = entry["anime"].asBoolean() ? "appliance.animelanguage"
                        : episode                  ? "appliance.tvlanguage"
                                                   : "appliance.movielanguage";
  PlaybackLanguage language{title.key, NormalizeLanguage(entry["originalLanguage"].asString()),
                            NormalizeLanguage(g_langInfo.GetAudioLanguage()),
                            NormalizeLanguage(g_langInfo.GetSubtitleLanguage()), setting};
  if (language.subtitles.empty())
    language.subtitles = language.audio;
  if (!episode || language.original.empty() || language.original == language.audio)
    return language;

  static const std::regex seriesId(R"([a-z][a-z0-9_-]{0,31}:[a-zA-Z0-9_]{1,64})");
  std::string series = entry["seriesId"].asString();
  if (!std::regex_match(series, seriesId) && item.HasVideoInfoTag() &&
      item.GetVideoInfoTag()->m_iIdShow > 0)
  {
    CVideoDatabase database;
    CVideoInfoTag show;
    if (database.Open() && database.GetTvShowInfo("", show, item.GetVideoInfoTag()->m_iIdShow))
      series = "tmdb:" + show.GetUniqueID("tmdb");
  }
  if (std::regex_match(series, seriesId))
    language.key = "series:" + series;
  return language;
}

std::optional<LanguageChoice> ChooseLanguage(const PlaybackLanguage& language, bool& remember)
{
  remember = false;
  if (language.original.empty() || language.audio.empty() || language.original == language.audio)
    return LanguageChoice::Ordinary;

  const auto saved = ReadChoice(language);
  if (saved != LanguageChoice::Ordinary)
    return saved;

  const auto value =
      CServiceBroker::GetSettingsComponent()->GetSettings()->GetString(language.setting);
  if (value == "sub")
    return LanguageChoice::Sub;
  if (value == "dub")
    return LanguageChoice::Dub;

  auto* dialog = CServiceBroker::GetGUI()->GetWindowManager().GetWindow<CGUIDialogSelect>(
      WINDOW_DIALOG_SELECT);
  if (!dialog)
    return std::nullopt;
  dialog->Reset();
  dialog->SetHeading(CVariant{42010});
  dialog->Add(ChoiceLabel(language, LanguageChoice::Sub));
  dialog->Add(ChoiceLabel(language, LanguageChoice::Dub));
  dialog->Open();
  const int index = dialog->GetSelectedItem();
  if (!dialog->IsConfirmed() || index < 0)
    return std::nullopt;
  remember = true;
  return index == 0 ? LanguageChoice::Sub : LanguageChoice::Dub;
}

void RememberLanguageChoice(const PlaybackLanguage& language, LanguageChoice choice)
{
  if (!SaveChoice(language, choice))
    CLog::Log(LOGWARNING, "Appliance: could not save the profile language choice");
}

bool EditLanguageChoice(const CFileItem& item)
{
  const auto title = GetTitle(item);
  if (title.key.empty())
    return false;
  const auto language = GetPlaybackLanguage(title, item, LoadIndexEntry(title));
  if (language.original.empty() || language.audio.empty() || language.original == language.audio)
    return false;

  auto* dialog = CServiceBroker::GetGUI()->GetWindowManager().GetWindow<CGUIDialogSelect>(
      WINDOW_DIALOG_SELECT);
  if (!dialog)
    return false;
  dialog->Reset();
  dialog->SetHeading(CVariant{42014});
  dialog->Add(ChoiceLabel(language, LanguageChoice::Sub));
  dialog->Add(ChoiceLabel(language, LanguageChoice::Dub));
  dialog->Add(g_localizeStrings.Get(42013));
  const auto current = ReadChoice(language);
  dialog->SetSelected(current == LanguageChoice::Sub ? 0 : current == LanguageChoice::Dub ? 1 : 2);
  const auto profiles = CServiceBroker::GetSettingsComponent()->GetProfileManager();
  const int profile = profiles->GetCurrentProfileId();
  dialog->Open();
  if (!dialog->IsConfirmed() || profiles->GetCurrentProfileId() != profile)
    return false;
  switch (dialog->GetSelectedItem())
  {
    case 0:
      return SaveChoice(language, LanguageChoice::Sub);
    case 1:
      return SaveChoice(language, LanguageChoice::Dub);
    case 2:
      return SaveChoice(language, LanguageChoice::Ordinary);
    default:
      return false;
  }
}

bool OfferLanguageAlternative(const PlaybackLanguage& language, LanguageChoice choice)
{
  auto* dialog = CServiceBroker::GetGUI()->GetWindowManager().GetWindow<CGUIDialogSelect>(
      WINDOW_DIALOG_SELECT);
  if (!dialog)
    return false;
  dialog->Reset();
  dialog->SetHeading(CVariant{42015});
  dialog->Add(ChoiceLabel(language, choice));
  dialog->Open();
  return dialog->IsConfirmed() && dialog->GetSelectedItem() == 0;
}

void SetLanguageRequirements(SelectionPreferences& preferences,
                             const PlaybackLanguage& language,
                             LanguageChoice choice)
{
  preferences.requiredAudio = choice == LanguageChoice::Sub ? language.original : language.audio;
  if (choice == LanguageChoice::Ordinary)
    preferences.requiredAudio.clear();
  preferences.requiredSubtitles = choice == LanguageChoice::Sub ? language.subtitles : "";
  preferences.fallbackSubtitles = choice == LanguageChoice::Sub ? language.audio : "";
}

bool PlaybackTracks::Matches(LanguageChoice choice) const
{
  return audio >= 0 && (choice != LanguageChoice::Sub || subtitle >= 0);
}

PlaybackTracks FindPlaybackTracks(CApplicationPlayer& player,
                                  const PlaybackLanguage& language,
                                  LanguageChoice choice)
{
  PlaybackTracks tracks;
  const auto& required = choice == LanguageChoice::Sub ? language.original : language.audio;
  const int currentAudio = player.GetAudioStream();
  for (int i = 0, count = player.GetAudioStreamCount(); i < count; ++i)
  {
    AudioStreamInfo info;
    player.GetAudioStreamInfo(i, info);
    if (info.valid && !(info.flags & FLAG_COMMENT) && NormalizeLanguage(info.language) == required)
    {
      tracks.audio = i;
      if (i == currentAudio)
        break;
    }
  }
  if (choice != LanguageChoice::Sub)
    return tracks;

  for (int i = 0, count = player.GetSubtitleCount(); i < count; ++i)
  {
    SubtitleStreamInfo info;
    player.GetSubtitleStreamInfo(i, info);
    if (!FullSubtitle(info))
      continue;
    const auto code = NormalizeLanguage(info.language);
    if (code == language.subtitles)
    {
      tracks.subtitle = i;
      break;
    }
    if (code == language.audio && tracks.subtitle < 0)
      tracks.subtitle = i;
  }
  return tracks;
}

bool VerifyPlaybackTracks(CApplicationPlayer& player,
                          const PlaybackLanguage& language,
                          LanguageChoice choice,
                          const PlaybackTracks& tracks)
{
  AudioStreamInfo audio;
  player.GetAudioStreamInfo(CURRENT_STREAM, audio);
  if (!audio.valid || (audio.flags & FLAG_COMMENT) ||
      NormalizeLanguage(audio.language) !=
          (choice == LanguageChoice::Sub ? language.original : language.audio))
    return false;
  if (choice == LanguageChoice::Dub)
    return true;

  SubtitleStreamInfo subtitle;
  player.GetSubtitleStreamInfo(CURRENT_STREAM, subtitle);
  if (!FullSubtitle(subtitle) || !player.GetSubtitleVisible())
    return false;
  SubtitleStreamInfo preferred;
  player.GetSubtitleStreamInfo(tracks.subtitle, preferred);
  return FullSubtitle(preferred) &&
         NormalizeLanguage(subtitle.language) == NormalizeLanguage(preferred.language);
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

CVariant QueryCatalog(const std::string& route, const std::atomic_bool& cancelled, bool& configured)
{
  configured = true;
  const std::string fixture = LoadProviders()["catalogFixture"].asString();
  const CURL url(fixture);
  if (url.IsProtocol("http") && url.GetHostName() == "127.0.0.1")
    return GetJson(fixture + "/3" + route, cancelled);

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
    return GetJson(endpoint + (route.find('?') == std::string::npos ? "?" : "&") +
                       "api_key=" + credential,
                   cancelled);
  return GetJson(endpoint, cancelled, "Authorization: Bearer " + credential);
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

  const std::string root = CSpecialProtocol::TranslatePath(ROOT);
  const std::string library = root + "library/";
  const std::string type = episode ? "episode" : "movie";
  const std::string key = type + ":tmdb:" + std::to_string(id);
  const std::string marker = episode ? StringUtils::Format("s{:02}e{:02}", season, number) : "";
  std::unique_lock lock(titleIndexMutex);
  auto anchors = FindAnchors(library);
  CVideoDatabase database;
  if (!database.Open())
    return {};

  std::string directory = library + "movies/";
  int showId = -1;
  if (episode)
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
  if (episode)
    entry["seriesId"] = "tmdb:" + std::to_string(seriesId);
  const auto& genres = origin["genres"];
  if (genres.isArray())
  {
    const bool animation = std::any_of(genres.begin_array(), genres.end_array(),
                                      [](const CVariant& genre) { return ReadId(genre["id"]) == 16; });
    entry["anime"] = animation && entry["originalLanguage"].asString() == "ja";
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

  const bool found = episode ? database.GetEpisodeInfo(title.path, tag, libraryId)
                             : database.GetMovieInfo(title.path, tag, libraryId);
  if (!found)
    return {};
  auto item = std::make_shared<CFileItem>(tag);
  std::map<std::string, std::string> art;
  if (database.GetArtForItem(libraryId, tag.m_type, art))
    item->SetArt(art);
  return item;
}

namespace
{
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

bool ConfigureTorBox()
{
  auto& windows = CServiceBroker::GetGUI()->GetWindowManager();
  auto* choices = windows.GetWindow<CGUIDialogSelect>(WINDOW_DIALOG_SELECT);
  choices->Reset();
  const bool linked = !LoadProviders()["torboxKey"].asString().empty();
  choices->SetHeading(CVariant{linked ? 42144 : 42033});
  choices->Add(g_localizeStrings.Get(42034));
  choices->Add(g_localizeStrings.Get(42035));
  if (linked)
    choices->Add(g_localizeStrings.Get(42036));
  choices->Open();
  if (!choices->IsConfirmed())
    return false;

  const int action = choices->GetSelectedItem();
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
    FileEvidence evidence = NameEvidence((*it)["format"].asString(), false);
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

static CVariant MatchingMember(const CVariant& files, const CVariant& entry)
{
  CVariant selected;
  if (!files.isArray())
    return selected;

  for (auto it = files.begin_array(); it != files.end_array(); ++it)
  {
    if (!MatchesFile(*it, entry))
      continue;
    if (!selected.isNull())
      return {};
    selected = *it;
  }
  return selected;
}

CVariant SelectFile(const CVariant& files, const CVariant& entry)
{
  const auto selected = MatchingMember(files, entry);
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
                             const std::string& titleKey,
                             const CVariant& entry,
                             const std::atomic_bool& cancelled,
                             ProviderIssue& issue)
{
  const std::string episode = entry["episode"].asString();
  const std::string series = entry["seriesId"].asString();
  static const std::regex movieId(R"(movie:tmdb:([1-9][0-9]{0,9}))");
  static const std::regex seriesId(R"(tmdb:([1-9][0-9]{0,9}))");
  static const std::regex episodeNumber(R"(s([0-9]{2,3})e([0-9]{2,3}))");
  std::smatch id;
  std::smatch number;
  const std::string route = base + "/api/torznab?limit=" + std::to_string(RELEASE_LIMIT);
  std::string request;
  if (episode.empty() && std::regex_match(titleKey, id, movieId))
    request = "&t=movie&tmdbid=" + id[1].str();
  else if (std::regex_match(series, id, seriesId) && std::regex_match(episode, number, episodeNumber))
    request = "&t=tvsearch&tmdbid=" + id[1].str() + "&season=" +
              std::to_string(std::stoi(number[1].str()));

  const auto search = [&](const std::string& parameters) -> CVariant
  {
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
      }
      releases.push_back(std::move(release));
    }
    return releases;
  };
  if (!request.empty())
  {
    if (!episode.empty())
    {
      CVariant standalone = search(request + "&ep=" + std::to_string(std::stoi(number[2].str())));
      if (cancelled || standalone.size() >= RELEASE_LIMIT || issue == ProviderIssue::Throttled)
        return standalone;
      const CVariant season = search(request);
      if (!standalone.isArray())
        return season;
      for (auto it = season.begin_array();
           it != season.end_array() && standalone.size() < RELEASE_LIMIT; ++it)
        standalone.push_back(*it);
      if (!standalone.empty() || !season.isArray())
        return standalone;
    }
    else
    {
      CVariant releases = search(request);
      if (!releases.isArray() || !releases.empty())
        return releases;
    }
  }
  const std::string query = entry["query"].asString() + (episode.empty() ? "" : " " + episode);
  return search((episode.empty() ? "&t=movie" : "&t=tvsearch") + std::string("&q=") +
                CURL::Encode(query));
}

int64_t AcquireCached(const std::string& base,
                      const std::string& auth,
                      const FileIdentity& identity,
                      const std::atomic_bool& cancelled,
                      ProviderIssue& issue)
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
  if (found)
    return existing;

  constexpr char contentType[] = "Content-Type: multipart/form-data; boundary=KodiAppliance";
  const std::string post =
      "--KodiAppliance\r\nContent-Disposition: form-data; name=\"magnet\"\r\n\r\n"
      "magnet:?xt=urn:btih:" +
      identity.torrentHash +
      "\r\n--KodiAppliance\r\nContent-Disposition: form-data; name=\"add_only_if_cached\"\r\n\r\n"
      "true\r\n--KodiAppliance--\r\n";
  const CVariant added = ProviderJson(base + "createtorrent", cancelled, auth, "cache-acquisition",
                                      ProviderIssue::Link, issue, 5000, post, contentType);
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
    case ProviderIssue::NoIssue:
      break;
  }
  return 0;
}

std::vector<FileCandidate> Discover(const CVariant& entry,
                                    const CVariant& providers,
                                    const std::string& titleKey,
                                    const std::atomic_bool& cancelled,
                                    ProviderIssue& issue)
{
  const std::string fixture = PlaybackFixture(providers);
  issue = ProviderIssue::NoDiscovery;
  const std::string query = entry["query"].asString();
  if (query.empty())
    return {};

  const bool cacheFixture = !fixture.empty() && providers["cacheFixture"].asBoolean();
  const bool publicFixture = !fixture.empty() && providers["publicDiscoveryFixture"].asBoolean();
  const bool legacyFixture = !fixture.empty() && !cacheFixture && !publicFixture;
  const std::string prowlarr = legacyFixture ? fixture : providers["prowlarr"].asString();
  const std::string apiKey = providers["prowlarrKey"].asString();
  const std::string torboxKey = providers["torboxKey"].asString();
  if (fixture.empty() && !TokenValid(torboxKey))
  {
    issue = ProviderIssue::Account;
    return {};
  }

  std::map<std::string, std::vector<FileEvidence>> releaseEvidence;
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
      if (hash.empty())
        continue;
      FileEvidence evidence = NameEvidence(release["title"].asString(), true);
      evidence.reportedBy = provider;
      evidence.size = FileSize::FromMemberBytes(release["size"]);
      if (evidence.size.bytes)
        evidence.size.kind = SizeKind::PackTotal;
      releaseEvidence[hash].push_back(std::move(evidence));
    }
    CLog::Log(LOGDEBUG, "Appliance: {} returned {} releases, {} proxy requests, {} distinct hashes so far",
              provider, count, proxyRequests, releaseEvidence.size());
  };
  const bool bitsearch = CEnvironment::getenv("APPLIANCE_BITSEARCH_EVALUATION") == "1";
  if ((fixture.empty() && !bitsearch) || publicFixture)
    addReleases(SearchPublicReleases(fixture.empty() ? PUBLIC_DISCOVERY : fixture, titleKey, entry,
                                    cancelled, issue),
                "therarbg");
  if (cacheFixture || (fixture.empty() && bitsearch))
  {
    const auto search = [&](const std::string& terms)
    {
      return ProviderJson((cacheFixture ? fixture : BITSEARCH) + "/api/v1/search?limit=" +
                         std::to_string(RELEASE_LIMIT) + "&q=" + CURL::Encode(terms),
                     cancelled, {}, "bitsearch", ProviderIssue::SearchFailed, issue);
    };
    const std::string episode = entry["episode"].asString();
    const CVariant standalone = search(episode.empty() ? query : query + " " + episode);
    if (standalone["success"].asBoolean())
      addReleases(standalone["results"], "bitsearch");
    if (!episode.empty())
    {
      const CVariant season = search(query + " " + episode.substr(0, 3));
      if (season["success"].asBoolean())
        addReleases(season["results"], "bitsearch");
    }
  }
  if (!prowlarr.empty() && (legacyFixture || !apiKey.empty()))
    addReleases(ProviderJson(prowlarr + "/api/v1/search?type=search&limit=" +
                            std::to_string(RELEASE_LIMIT) + "&query=" + CURL::Encode(query),
                        cancelled, apiKey.empty() ? "" : "X-Api-Key: " + apiKey,
                        "prowlarr", ProviderIssue::SearchFailed, issue, 15000),
                "prowlarr");
  if (releaseEvidence.empty())
  {
    if (releasesSeen && issue == ProviderIssue::NoReleases)
      issue = ProviderIssue::NoHashes;
    return {};
  }
  issue = ProviderIssue::Uncached;

  const std::string base = (fixture.empty() ? TORBOX : fixture) + std::string(TORBOX_TORRENTS);
  const std::string auth = fixture.empty() ? "Authorization: Bearer " + torboxKey : "";
  std::vector<FileCandidate> candidates;
  const auto addCandidate = [&](const std::string& hash, const CVariant& selected,
                                const CVariant& torrent, int64_t torrentId)
  {
    std::string member = MemberPath(selected, torrent);
    FileEvidence file = NameEvidence(URIUtils::GetFileName(member), true);
    file.reportedBy = TORBOX_PROVIDER;
    file.titleKey = titleKey;
    file.size = FileSize::FromMemberBytes(selected["size"]);
    file.availability = Availability::Available;

    auto evidence = releaseEvidence.at(hash);
    for (auto& report : evidence)
    {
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
    candidates.push_back({{Tier::Remote, hash, std::move(member)},
                          {std::move(route)}, std::move(evidence)});
  };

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
        continue;
      inAccount.insert(hash);
      const CVariant selected = SelectFile(torrent["files"], entry);
      if (issue == ProviderIssue::Uncached)
        issue = ProviderIssue::Member;
      if (!selected.isNull())
        addCandidate(hash, selected, torrent, ReadId(torrent["id"]));
    }
  }

  if (cacheFixture || publicFixture || fixture.empty())
  {
    const auto checkCached = [&](const std::string& hashes)
    {
      const CVariant reply = ProviderJson(base + "checkcached?format=object&list_files=true" + hashes,
                                          cancelled, auth, "cache-check", ProviderIssue::TorBoxUnavailable, issue);
      if (!reply["success"].asBoolean() || !reply["data"].isObject())
        return;
      for (auto it = reply["data"].begin_map(); it != reply["data"].end_map(); ++it)
      {
        const std::string hash = NormalizeInfoHash(it->first);
        if (!releaseEvidence.count(hash) || inAccount.count(hash))
          continue;
        if (issue == ProviderIssue::Uncached)
          issue = ProviderIssue::Member;
        const CVariant selected = MatchingMember(it->second["files"], entry);
        if (!selected.isNull())
          addCandidate(hash, selected, it->second, -1);
      }
    };
    // Bound each cache reply independently of the number of discovery sources.
    unsigned int count = 0;
    std::string hashes;
    for (const auto& [hash, evidence] : releaseEvidence)
    {
      if (inAccount.count(hash))
        continue;
      hashes += "&hash=" + hash;
      if (++count % RELEASE_LIMIT == 0)
      {
        checkCached(hashes);
        hashes.clear();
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
    const int64_t acquired = AcquireCached(base, auth, identity, cancelled, issue);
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
        selected = SelectFile(torrent["files"], entry);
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
