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
#include "utils/Job.h"
#include "utils/Variant.h"
#include "video/ApplianceWatch.h"

#include <atomic>
#include <chrono>
#include <map>
#include <set>
#include <vector>

class CGUIWindowHome :
      public CGUIWindow,
      public ANNOUNCEMENT::IAnnouncer,
      public IJobCallback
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

  void OnJobComplete(unsigned int jobID, bool success, CJob *job) override;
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

  void OnDeinitWindow(int nextWindowID) override;
  void ShowHomeFeed();
  void RestoreBrowseFocus();
  void ShowTitles();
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
  bool OpenMediaFolders();
  bool MatchUnmatched(const std::string& folder, const std::string& path);
  bool BrowseUnmatched(const std::string& folder, const CVariant& unmatched);
  void ScanMediaFolder(std::string folder);
  void RefreshData(int showId, const std::string& movieKey = {});
  void StartImport(std::vector<std::string> folders, bool refresh, int showId,
                   const std::string& movieKey);

  CFileItemList m_titles;
  std::map<int, CFileItemList> m_shelves;
  std::map<int, CVariant> m_feeds;
  std::map<std::string, KODI::APPLIANCE::WatchProgress> m_catalogProgress;
  std::map<std::string, CFileItemPtr> m_libraryTitles;
  size_t m_nextShelf{0};
  bool m_feedFailed{false};
  std::chrono::steady_clock::time_point m_feedExpiry{};
  CVariant m_catalogGrid;
  CVariant m_catalogShow;
  CVariant m_catalogSeason;
  std::shared_ptr<std::atomic_bool> m_catalogRequest;
  std::shared_ptr<std::atomic_bool> m_shelfRequest;
  std::string m_restoreCard;
  std::string m_showCard;
  std::string m_seasonCard;
  int m_openSeason{-1};
  int m_originShelf{11};
  int m_trendingError{0};
  std::string m_search;
  int m_titleView{0};
  int m_catalogError{0};
  bool m_importing{false};

  int m_updateRA; // flag for which recently added items needs to be queried
  void AddRecentlyAddedJobs(int flag);

  bool m_recentlyAddedRunning = false;
  int m_cumulativeUpdateFlag = 0;
};
