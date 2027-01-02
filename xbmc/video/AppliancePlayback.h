/*
 *  Copyright (C) 2026 Team Kodi
 *  This file is part of Kodi - https://kodi.tv
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSES/README.md for more information.
 */

#pragma once

#include "ApplianceHardware.h"
#include "utils/Variant.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

struct VideoStreamInfo;
class CFileItem;
class CApplicationPlayer;

namespace KODI::APPLIANCE
{
inline constexpr char SOURCE_TOKEN[] = "appliance.sourceToken";
inline constexpr char PREFERRED_AUDIO[] = "appliance.preferredAudio";

std::string SourceDetails(int64_t bytes, uint64_t pick);

struct Title
{
  std::string path;
  std::string key;
  std::string episode;
};

//! Filename evidence for a local series, independent of catalog availability.
//! An ambiguous or conflicting marker can be grouped but must not be auto-matched.
struct LocalEpisode
{
  std::string series;
  int season{-1};
  int episode{-1};
};
std::optional<LocalEpisode> ParseLocalEpisode(const std::string& path, const std::string& folder);

struct LocalTitle
{
  std::string name;
  std::string year;
};
//! Clean a filename stem or a series name before searching the catalog.
LocalTitle ParseLocalTitle(std::string stem);

enum class Tier
{
  Local,
  Remote
};
enum class Profile
{
  Balanced,
  HighQuality,
  DataSaver
};

enum class Source
{
  Unknown,
  WebDl,
  BluRay,
  Remux
};
enum class Availability
{
  Unknown,
  Available,
  Unavailable
};
enum class SizeKind
{
  Unknown,
  PackTotal,
  Estimate,
  Exact
};

struct FileIdentity
{
  Tier tier{Tier::Local};
  std::string torrentHash;
  // A local library ID or canonical path, or a path/stable member ID within the torrent.
  std::string member;

  bool operator<(const FileIdentity& other) const;
};

struct ResolverRoute
{
  std::string provider;
  std::string torrentId;
  std::string fileId;

  bool operator<(const ResolverRoute& other) const;
};

using PlaybackClock = std::chrono::steady_clock;

// Provisional pilot limits. The time budget starts with failure or intentional recovery.
inline constexpr auto ROUTE_COOLDOWN = std::chrono::seconds{5};
inline constexpr auto RETRY_TIME = std::chrono::seconds{30};
inline constexpr unsigned int MAX_SOURCE_ATTEMPTS = 16;

struct RetryBudget
{
  unsigned int attempts{0};
  PlaybackClock::time_point deadline{PlaybackClock::time_point::max()};

  void Start(PlaybackClock::time_point now);
  bool CanTry(PlaybackClock::time_point now) const;
};

class PlaybackHistory
{
public:
  void CoolRoute(int profile, const ResolverRoute& route, PlaybackClock::time_point now);
  bool RouteCoolingDown(int profile, const ResolverRoute& route, PlaybackClock::time_point now);

private:
  std::map<std::pair<int, ResolverRoute>, PlaybackClock::time_point> m_cooldowns;
};

struct FileSize
{
  SizeKind kind{SizeKind::Unknown};
  uint64_t bytes{0};

  static FileSize FromMemberBytes(const CVariant& value);
};

struct TrackEvidence
{
  // Use the same normalized language codes as the selection preferences.
  std::set<std::string> languages;
  // A verified list is complete. Subtitle languages here refer to full dialogue tracks.
  bool verified{false};
};

struct FileEvidence
{
  std::string reportedBy;
  // Set only from a confirmed match. Different provider-qualified keys conflict.
  std::string titleKey;
  // Estimates are credible selected-member estimates, with pack totals labeled separately.
  FileSize size;
  unsigned int resolution{0};
  std::string codec;
  Source source{Source::Unknown};
  // Empty means unknown. Use "sdr" for a known SDR file.
  std::string hdr;
  std::optional<bool> is3D;
  Availability availability{Availability::Unknown};
  TrackEvidence audio;
  TrackEvidence subtitles;
  std::set<std::string> forcedSubtitles;
  unsigned int bitDepth{0};
  double frameRate{0.0};
};

struct FileCandidate
{
  FileIdentity identity;
  std::vector<ResolverRoute> routes;
  std::vector<FileEvidence> evidence;
  std::string localPath{};
  std::string torrentName{};
};

struct TitleContext
{
  std::string key;
  // Accept Kodi video tag seconds at ingestion and store minutes.
  std::chrono::duration<double, std::ratio<60>> runtime{};
  bool lowMotionAnimation{false};
  bool grainOrRestoration{false};
};

struct DeviceCapabilities
{
  unsigned int maxResolution{0};
  // An absent list means capability detection was inconclusive.
  std::optional<std::set<std::string>> codecs;
  std::optional<std::set<std::string>> hdrFormats;
  std::optional<bool> supports3D{};
  Hardware hardware{Hardware::Desktop};
};

struct SelectionPreferences
{
  Profile profile{Profile::Balanced};
  bool allow3D{false};
  bool allowUnknownSize{true};
  unsigned int maxResolution{0};
  uint64_t maxStreamBytes{0};
  uint64_t maxStreamBitsPerSecond{0};
  std::set<unsigned int> excludedResolutions;
  std::set<std::string> excludedCodecs;
  DeviceCapabilities capabilityOverrides;
  std::string preferredAudio{"eng"};
  std::vector<unsigned int> resolutionOrder;
  std::vector<std::string> codecOrder;
  std::vector<Source> sourceOrder;
  std::vector<std::string> hdrOrder;
  std::vector<std::string> providerOrder;
  std::set<FileIdentity> skipped;
};

struct RankedFile
{
  FileCandidate file;
  std::optional<double> mbPerMinute;
  double sizeScore{0.0};
};

std::string StableFileKey(const FileIdentity& identity);
std::string LastWorkingFile(const Title& title);
void RememberWorkingFile(const Title& title, const std::string& key);
void PreferWorkingFile(std::vector<RankedFile>& files, const std::string& key);

std::vector<RankedFile> RankFiles(std::vector<FileCandidate> candidates,
                                  const TitleContext& title,
                                  const SelectionPreferences& preferences,
                                  const DeviceCapabilities& device);
Title GetTitle(const CFileItem& item);
CVariant LoadIndexEntry(const Title& title);
CVariant LoadIndexEntry(const Title& title, const std::string& root);
bool PruneCatalog();
bool HasDownloadedCopy(const Title& title, std::string* latestAdded = nullptr);
bool HasDownloadedCopyInEntry(const CVariant& entry, std::string* latestAdded = nullptr);
//! A zero total reports the directory being enumerated before the file count is known.
using ScanProgress = std::function<void(int current, int total)>;
std::optional<std::set<std::string>> ImportMediaFolder(const std::string& folder,
                                                      const std::string& root,
                                                      const ScanProgress& progress = {});
CVariant MediaFolders();
bool RemoveMediaFolder(const std::string& folder);
bool MatchMediaFile(const std::string& folder,
                    const std::string& path,
                    const Title& title,
                    const Title& previous = {});
Profile GetQualityProfile();
SelectionPreferences GetSelectionPreferences(const CVariant& entry);
DeviceCapabilities GetPlaybackDevice();
bool CompatibleVideo(const VideoStreamInfo& video, Hardware hardware);
bool CompatibleSource(const FileCandidate& file, Hardware hardware);
bool IsAnime(const CVariant& details);
std::string PreferredAudio(const CVariant& entry, bool preferSub);
int AudioPriority(const std::string& language, const std::string& preferred);
bool EnableSubtitles(const std::string& audio, bool always);
std::optional<int> AudioFallbackScore(CApplicationPlayer& player, const std::string& preferred);
void ApplySubtitlePreference(CApplicationPlayer& player);
TitleContext GetTitleContext(const Title& title, const CFileItem& item, const CVariant& entry);
CVariant LoadProviders();
bool IsLocalOnly();
bool IsSetupComplete();
bool ConfigureTorBox(bool fromSettings = false);
void ConfigureProwlarr();
bool ReleasedBy(const std::string& date, const std::string& cutoff);
bool IsHomeCatalogTitle(const CVariant& row, bool anime);
void IdentifyUniqueAirDates(CVariant& season);
CVariant QueryCatalog(const std::string& route,
                      const std::atomic_bool& cancelled,
                      bool& configured,
                      bool background = false);
std::vector<std::string> LocalTrailerPaths(const CFileItem& item, int season);
std::vector<std::string> RankTrailerVideos(const CVariant& results,
                                           const std::string& originalLanguage,
                                           bool movie,
                                           int season,
                                           const std::string& firstAirDate = {},
                                           bool seriesFeed = false);
//! Ordered YouTube IDs. Season -1 selects the movie or show overview. An empty
//! list means no match, nullopt means the lookup failed or was cancelled.
std::optional<std::vector<std::string>> QueryTrailers(int tmdbId,
                                                      bool movie,
                                                      int season,
                                                      const std::atomic_bool& cancelled);
CVariant CachedSeries(int showId, int season = -1);
CVariant QuerySeries(int showId,
                     int season,
                     const std::atomic_bool& cancelled,
                     bool* refreshed = nullptr);
bool RefreshCatalogMovie(const std::string& key, const std::string& root);
bool SaveCatalogEpisodes(const std::vector<CVariant>& episodes, const CVariant& series);
std::string CatalogImage(const CVariant& path);
//! The Home directory target used for a whole-series Kodi favorite.
std::shared_ptr<CFileItem> SeriesFavorite(int id, const std::string& name, const std::string& poster);
int SeriesFavoriteId(const std::string& path);
std::shared_ptr<CFileItem> FavoriteTarget(const CFileItem& title);
int FavoriteActionLabel(const CFileItem& target, bool fromEpisode = false);
std::shared_ptr<CFileItem> SaveCatalogTitle(const CVariant& details, const CVariant& series);
std::vector<FileCandidate> LocalFiles(const CVariant& entry, const Title& title);
CVariant SelectFile(const CVariant& files,
                    const CVariant& entry,
                    const std::string& torrentRoot = {});
enum class ProviderIssue
{
  NoIssue,
  Account,
  NoDiscovery,
  SearchFailed,
  NoReleases,
  NoHashes,
  TorBoxUnavailable,
  Uncached,
  Member,
  Filtered,
  Link,
  Throttled,
  TimedOut,
  ProwlarrAuth,
  Playback,
  CacheSubmitted,
  CacheFailed,
  CacheWaiting,
};

struct RetrievalProgress
{
  std::atomic_int phase{42200};
  std::atomic_int percent{-1};
};

// Only a proposal. Never put a release in the playback queue before verifying its member.
struct CacheOffer
{
  std::string hash;
  std::string name;
  int64_t seeders{-1};
  FileEvidence evidence;
  int64_t pendingId{-1};
};

std::optional<CacheOffer> ChooseCacheOffer(const std::vector<CacheOffer>& offers,
                                           const TitleContext& title,
                                           const SelectionPreferences& preferences,
                                           const DeviceCapabilities& device);
std::vector<FileCandidate> RequestCache(const CacheOffer& offer,
                                        const CVariant& entry,
                                        const CVariant& providers,
                                        const std::string& titleKey,
                                        const std::atomic_bool& cancelled,
                                        RetrievalProgress& progress,
                                        ProviderIssue& issue,
                                        bool later);

int ProviderMessage(ProviderIssue issue);

std::vector<FileCandidate> Discover(const CVariant& entry,
                                    const CVariant& providers,
                                    const std::string& titleKey,
                                    const std::atomic_bool& cancelled,
                                    ProviderIssue& issue,
                                    RetrievalProgress& progress,
                                    std::vector<CacheOffer>& offers);
std::string Resolve(const CVariant& providers,
                    const ResolverRoute& route,
                    const FileIdentity& identity,
                    const CVariant& entry,
                    const std::atomic_bool& cancelled,
                    ProviderIssue& issue);
} // namespace KODI::APPLIANCE
