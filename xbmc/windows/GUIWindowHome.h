/*
 *  Copyright (C) 2005-2018 Team Kodi
 *  This file is part of Kodi - https://kodi.tv
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSES/README.md for more information.
 */

#pragma once

#include "FileItem.h"
#include "guilib/GUIWindow.h"
#include "favourites/FavouritesService.h"
#include "interfaces/IAnnouncer.h"
#include "utils/Variant.h"
#include "video/ApplianceCatalogCache.h"
#include "video/ApplianceWatch.h"
#include "video/RecommendationService.h"
#include "video/dialogs/ApplianceTrailerButton.h"

#include <atomic>
#include <chrono>
#include <map>
#include <set>
#include <vector>

class CGUIWindowHome : public CGUIWindow, public ANNOUNCEMENT::IAnnouncer
{
public:
  CGUIWindowHome(void);
  ~CGUIWindowHome(void) override;
  void OnInitWindow() override;
  void FrameMove() override;
  void Announce(ANNOUNCEMENT::AnnouncementFlag flag,
                const std::string& sender,
                const std::string& message,
                const CVariant& data) override;

  bool OnMessage(CGUIMessage& message) override;
  bool OnAction(const CAction &action) override;

private:
  enum class CatalogRequest
  {
    Shelf,
    Search,
    More,
    Show,
    Season,
    Movie,
    MovieMenu
  };

  bool Load(TiXmlElement* root) override;
  void OnDeinitWindow(int nextWindowID) override;
  void ShowHomeFeed();
  void UpdateActivePage();
  std::vector<int> HomeRows() const;
  void RestoreBrowseFocus();
  void OpenTitleGrid(int view);
  void ShowTitles();
  void DecorateCards(const CFileItemList& cards);
  void PrefetchGrid(bool retry);
  void BindShelf(int control, const CFileItemList& cards);
  void BindCatalogShelf(int control);
  void AddCatalogCards(const CVariant& rows, CFileItemList& cards, std::set<std::string>& keys,
                       int control, bool browsing);
  void RequestNextShelf();
  void CancelShelves();
  void OpenCatalogItem(const CFileItem& item, bool context);
  void BrowseShow(int id, int season = -1, bool local = false);
  bool BrowseLocalShow(int id, int season, bool downloadedOnly);
  void BrowseSeason(int season);
  void ShowWatchMenu(const CFileItem& item);
  void OnFavoritesUpdated(const CFavouritesService::FavouritesUpdated&);
  void BindCards(int control, CFileItemList& current, const CFileItemList& cards,
                 const std::string& restore = {});
  void RequestCatalog(CatalogRequest request,
                      const std::string& route,
                      int showId = 0,
                      int season = -1);
  void CancelCatalog();
  void OpenApplianceSettings();
  bool OpenBackupSettings();
  void OpenScreensaverSettings();
  CFileItemPtr m_shareToggle;
  std::chrono::steady_clock::time_point m_shareCheck{};
  bool OpenMediaFolders();
  bool MatchFile(const std::string& folder,
                 const std::string& path,
                 const CFileItem* previous = nullptr);
  bool BrowseUnmatched(const std::string& folder, const CVariant& unmatched);
  void ScanMediaFolder(std::string folder);
  void RefreshData(int showId, const CFileItem* item = nullptr);
  void StartImport(const std::string& folder, int showId,
                   const std::string& movieKey);

  CFileItemList m_titles;
  int m_shelfCapacity{0};
  int m_gridPrefetch{0};
  int m_gridWidth{0};
  int m_gridInset{0};
  std::map<int, CFileItemList> m_shelves;
  KODI::APPLIANCE::CatalogCache m_catalogCache;
  KODI::APPLIANCE::RecommendationService m_recommendations;
  std::chrono::steady_clock::time_point m_nextRecommendationCheck{};
  bool m_cacheLoaded{false};
  std::map<int, CVariant> m_feeds;
  std::map<std::string, KODI::APPLIANCE::WatchProgress> m_catalogProgress;
  std::map<std::string, CFileItemPtr> m_libraryTitles;
  std::map<int, std::set<int>> m_downloadedSeasons;
  size_t m_nextShelf{0};
  std::set<int> m_failedFeeds;
  unsigned int m_feedRetries{0};
  bool m_retryingFeeds{false};
  std::chrono::steady_clock::time_point m_feedExpiry{};
  CVariant m_pendingShelf;
  CVariant m_catalogGrid;
  std::set<std::string> m_gridKeys;
  int m_emptyPages{0};
  KODI::APPLIANCE::TrailerButton m_trailer;
  CFileItemPtr m_browseFavorite;
  CVariant m_catalogShow;
  CVariant m_catalogSeason;
  std::shared_ptr<std::atomic_bool> m_catalogRequest;
  std::shared_ptr<std::atomic_bool> m_shelfRequest;
  std::string m_restoreCard;
  std::string m_showCard;
  std::string m_seasonCard;
  int m_openSeason{-1};
  int m_originShelf{0};
  int m_railReturn{0};
  bool m_settingsOpen{false};
  bool m_waitingForContent{false};
  int m_shelfColumn{0};
  int m_trendingError{0};
  std::string m_search;
  int m_titleView{0};
  int m_catalogError{0};
  bool m_importing{false};
  std::chrono::steady_clock::time_point m_nextCleanup{};
};
