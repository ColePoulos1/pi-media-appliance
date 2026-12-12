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

#include <atomic>

class CGUIWindowHome :
      public CGUIWindow,
      public ANNOUNCEMENT::IAnnouncer,
      public IJobCallback
{
public:
  CGUIWindowHome(void);
  ~CGUIWindowHome(void) override;
  void OnInitWindow() override;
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
    Trending,
    Search,
    More,
    Show,
    Season,
    Movie,
    FavoriteMovie
  };

  void OnDeinitWindow(int nextWindowID) override;
  void ShowHomeFeed();
  void ShowTitles();
  void OpenCatalogItem(const CFileItem& item, bool favorite);
  void BrowseShow(int id);
  void OnFavoritesUpdated(const CFavouritesService::FavouritesUpdated&);
  void BindCards(int control, CFileItemList& current, const CFileItemList& cards,
                 const std::string& restore = {});
  void RequestCatalog(CatalogRequest request, const std::string& route);
  void CancelCatalog();
  void OpenApplianceSettings();
  void OpenMediaFolders();
  void BrowseUnmatched(const std::string& folder, const CVariant& unmatched);
  void ScanMediaFolder(std::string folder);

  CFileItemList m_titles;
  CFileItemList m_favorites;
  CFileItemList m_continue;
  CFileItemList m_trending;
  CVariant m_catalogTrending;
  CVariant m_catalogSearch;
  CVariant m_catalogShow;
  CVariant m_catalogSeason;
  std::shared_ptr<std::atomic_bool> m_catalogRequest;
  std::shared_ptr<std::atomic_bool> m_trendingRequest;
  std::string m_restoreCard;
  std::string m_showCard;
  std::string m_seasonCard;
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
