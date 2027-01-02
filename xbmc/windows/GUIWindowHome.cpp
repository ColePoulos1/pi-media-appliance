/*
 *  Copyright (C) 2005-2018 Team Kodi
 *  This file is part of Kodi - https://kodi.tv
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSES/README.md for more information.
 */

#include "GUIWindowHome.h"

#include "ApplianceNetworkSettings.h"
#include "AppliancePosterLayout.h"
#include "ApplianceSlideshow.h"
#include "GUIUserMessages.h"
#include "PasswordManager.h"
#include "ServiceBroker.h"
#include "URL.h"
#include "addons/AddonManager.h"
#include "addons/Scraper.h"
#include "application/ApplianceUpdate.h"
#include "application/Application.h"
#include "application/ApplicationComponents.h"
#include "application/ApplicationPlayer.h"
#include "application/ApplicationPowerHandling.h"
#include "dialogs/ApplianceAction.h"
#include "dialogs/GUIDialogApplianceUpdate.h"
#include "dialogs/GUIDialogBusy.h"
#include "dialogs/GUIDialogContextMenu.h"
#include "dialogs/GUIDialogFileBrowser.h"
#include "dialogs/GUIDialogKaiToast.h"
#include "dialogs/GUIDialogOK.h"
#include "dialogs/GUIDialogSelect.h"
#include "dialogs/GUIDialogYesNo.h"
#include "favourites/FavouritesURL.h"
#include "filesystem/Directory.h"
#include "filesystem/ReadOnlyMedia.h"
#include "filesystem/SpecialProtocol.h"
#include "guilib/GUIComponent.h"
#include "guilib/GUIKeyboardFactory.h"
#include "guilib/GUIPanelContainer.h"
#include "guilib/GUIWindowManager.h"
#include "guilib/LocalizeStrings.h"
#include "guilib/WindowIDs.h"
#include "input/actions/Action.h"
#include "input/actions/ActionIDs.h"
#include "interfaces/AnnouncementManager.h"
#include "interfaces/builtins/Builtins.h"
#include "messaging/ApplicationMessenger.h"
#include "network/Network.h"
#include "network/NetworkServices.h"
#include "profiles/ProfileManager.h"
#include "settings/AdvancedSettings.h"
#include "settings/Settings.h"
#include "settings/SettingsComponent.h"
#include "settings/lib/Setting.h"
#include "storage/MediaManager.h"
#include "threads/IRunnable.h"
#include "utils/JobManager.h"
#include "utils/StringUtils.h"
#include "utils/URIUtils.h"
#include "utils/Variant.h"
#include "utils/XBMCTinyXML.h"
#include "video/ApplianceBackup.h"
#include "video/AppliancePlayback.h"
#include "video/ApplianceState.h"
#include "video/ApplianceTrailerPlayer.h"
#include "video/VideoDatabase.h"
#include "video/VideoInfoScanner.h"
#include "video/VideoInfoTag.h"
#include "video/VideoLibraryQueue.h"
#include "video/VideoUtils.h"
#include "video/dialogs/GUIDialogVideoInfo.h"
#include "windowing/WinSystem.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <ctime>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <string_view>
#include <utility>

namespace
{
constexpr int USE_LOCAL_MEDIA = 10;
constexpr int SEARCH = 11;
constexpr int HOME_FEED = 58;
constexpr int CONTINUE_WATCHING = 13;
constexpr int APPLIANCE_SETTINGS = 14;
constexpr int FAVORITES = 54;
constexpr int LOCAL_MEDIA = 55;
constexpr int WATCHED = 57;
constexpr int PAGE_CONTENT = 59;
constexpr int SECTION_CONTEXT = 60;
constexpr int SECTION_TITLE = 15;
constexpr int BROWSE_ACTIONS = 43;
constexpr int SORT_COLLECTION = 44;
constexpr int SAVE_SHOW = 50;
constexpr int PLAY_TRAILER = 51;
constexpr int MARK_WATCHED = 21;
constexpr int RESET_WATCHED = 22;
constexpr int REFRESH_DATA = 42;
constexpr int TORBOX_ACCOUNT = 16;
constexpr int NETWORK_SETTINGS = 17;
constexpr int TITLE_LIST = 20;
// ApplianceShelfPreview prefixes the two-digit shelf ID with 8.
constexpr int MORE_BUTTON_BASE = 800;
constexpr int RECOMMENDED_MOVIES = 27;
constexpr int RECOMMENDED_SHOWS = 52;
constexpr char EXCLUDE_FAMILY[] = "appliance.excludefamily";

bool IsRecommendation(int control)
{
  return control == RECOMMENDED_MOVIES || control == RECOMMENDED_SHOWS;
}

constexpr int TRENDING = 28;
constexpr int RETRY_FEEDS = 29;
constexpr int ANIME = 45;
struct Feed
{
  int control;
  int label;
  const char* route;
  const char* mediaType;
};

// Single-media TMDB endpoints omit media_type. Keep their type with the route
// so both the preview and subsequent pages use the same title identity.
constexpr std::array FEEDS{
    Feed{24, 42150, "/discover/movie?sort_by=popularity.desc&with_original_language=en", "movie"},
    Feed{25, 42151, "/discover/tv?sort_by=popularity.desc&with_original_language=en", "tv"},
    Feed{TRENDING, 42085, "/trending/all/day", ""},
    Feed{33, 42152, "/discover/movie?with_genres=28&with_original_language=en", "movie"},
    Feed{34, 42153, "/discover/movie?with_genres=35&with_original_language=en", "movie"},
    Feed{35, 42154, "/discover/movie?with_genres=878&with_original_language=en", "movie"},
    Feed{36, 42155, "/discover/movie?with_genres=99&with_original_language=en", "movie"},
    Feed{37, 42156, "/movie/top_rated", "movie"},
    Feed{38, 42157, "/tv/top_rated", "tv"},
    Feed{39, 42185, "/discover/tv?with_genres=18&with_original_language=en", "tv"},
    Feed{40, 42186, "/discover/tv?with_genres=9648&with_original_language=en", "tv"},
    Feed{ANIME, 42190, "/discover/tv?with_genres=16&with_original_language=ja", "tv"},
};

constexpr char FEED_CACHE[] = "special://profile/appliance/home.json";

const KODI::APPLIANCE::CatalogCache::Routes FEED_ROUTES = []
{
  KODI::APPLIANCE::CatalogCache::Routes routes;
  for (const auto& feed : FEEDS)
    routes.emplace(feed.control, feed.route);
  return routes;
}();

std::vector<int> GenreIds(const CVariant& details)
{
  std::vector<int> ids;
  const auto& genres = details["genres"];
  for (auto it = genres.begin_array(); it != genres.end_array(); ++it)
    if (const auto id = (*it)["id"].asInteger(); id > 0)
      ids.emplace_back(id);
  return ids;
}

bool IsRailButton(int control)
{
  return control == SEARCH || control == HOME_FEED || control == FAVORITES ||
         control == LOCAL_MEDIA || control == WATCHED || control == APPLIANCE_SETTINGS;
}

const char* CollectionSortSetting(int view)
{
  switch (view)
  {
    case LOCAL_MEDIA:
      return "appliance.localsort";
    case FAVORITES:
      return "appliance.savedsort";
    case WATCHED:
      return "appliance.watchedsort";
    default:
      return nullptr;
  }
}

const Feed* FindFeed(int control)
{
  for (const auto& feed : FEEDS)
    if (feed.control == control)
      return &feed;
  return nullptr;
}

bool HasNextPage(const CVariant& grid)
{
  const auto page = grid["page"].asInteger();
  return page > 0 && page < 500 && page < grid["total_pages"].asInteger();
}

std::string NextPage(std::string route, const CVariant& grid)
{
  route += route.find('?') == std::string::npos ? "?page=" : "&page=";
  return route + std::to_string(grid["page"].asInteger() + 1);
}

bool AppendPage(CVariant& grid, const CVariant& response)
{
  if (response["page"].asInteger() != grid["page"].asInteger() + 1 ||
      !response["results"].isArray())
    return false;

  const auto& rows = response["results"];
  for (auto it = rows.begin_array(); it != rows.end_array(); ++it)
    grid["results"].push_back(*it);
  grid["page"] = response["page"];
  grid["total_pages"] = response["total_pages"];
  return true;
}

constexpr int FAVORITES_CHANGED = GUI_MSG_USER + 3;
constexpr int IMPORT_FINISHED = GUI_MSG_USER + 1;
constexpr int IMPORT_PROGRESS = GUI_MSG_USER + 55;
constexpr int CATALOG_FINISHED = GUI_MSG_USER + 2;
constexpr char LOCAL_ONLY[] = "appliance.localonly";

CFileItemPtr SeasonCard(int show, int season, const std::string& label, const std::string& poster)
{
  auto item = std::make_shared<CFileItem>(
      StringUtils::Format("appliance://catalog/tv:tmdb:{}/season/{}", show, season), true);
  item->SetLabel(label);
  item->SetArt("thumb", poster);
  item->SetProperty("ApplianceCatalogType", "season");
  item->SetProperty("ApplianceWatchShow", show);
  item->SetProperty("ApplianceWatchSeason", season);
  return item;
}

std::string SeasonLabel(int season)
{
  return season == 0 ? g_localizeStrings.Get(20381)
                     : StringUtils::Format(g_localizeStrings.Get(20358), season);
}

// Kodi's GBM backend applies videoscreen.limitguisize when enumerating DRM modes.
constexpr auto GUI_LIMIT = "videoscreen.limitguisize";
constexpr int MATCH_DISPLAY = 0;
constexpr int LIMIT_1080P = 3;

bool ChooseGuiResolution(CGUIDialogSelect& dialog)
{
  const auto settings = CServiceBroker::GetSettingsComponent()->GetSettings();
  const bool pi3 = KODI::APPLIANCE::GetHardware() == KODI::APPLIANCE::Hardware::Pi3;
  const int previous = pi3 ? LIMIT_1080P : settings->GetInt(GUI_LIMIT);
  dialog.Reset();
  dialog.SetHeading(CVariant{"GUI Resolution"});
  const int match = pi3 ? -1 : dialog.Add("Match Display");
  const int capped = dialog.Add("Limit to 1080p");
  if (previous == MATCH_DISPLAY || previous == LIMIT_1080P)
    dialog.SetSelected(previous == MATCH_DISPLAY ? match : capped);
  dialog.Open();
  if (!dialog.IsConfirmed())
    return false;

  const int limit = dialog.GetSelectedItem() == match ? MATCH_DISPLAY : LIMIT_1080P;
  if (limit == previous ||
      !CGUIDialogYesNo::ShowAndGetInput(
          CVariant{"GUI Resolution"},
          CVariant{"Restart Coldi now to apply the new interface resolution? "
                   "Playback will stop. Video resolution settings will stay the same."}))
    return false;

  if (!settings->SetInt(GUI_LIMIT, limit) || !settings->Save())
  {
    settings->SetInt(GUI_LIMIT, previous);
    CGUIDialogOK::ShowAndGetInput(CVariant{"GUI Resolution"}, CVariant{42032});
    return false;
  }
  CServiceBroker::GetAppMessenger()->PostMsg(TMSG_RESTARTAPP);
  return true;
}

std::optional<std::string> BrowseApplianceFolder(const std::string& action)
{
  VECSOURCES drives;
  CServiceBroker::GetMediaManager().GetRemovableDrives(drives);
  std::string folder;
  if (!CGUIDialogFileBrowser::ShowAndGetSource(folder, true, &drives, {}, action) || folder.empty())
    return std::nullopt;
  const CURL source(folder);
  if (source.IsProtocol("smb") && !source.GetUserName().empty())
    CPasswordManager::GetInstance().SaveAuthenticatedURL(source);
  return URIUtils::GetRealPath(CSpecialProtocol::TranslatePath(source.GetWithoutUserDetails()));
}

std::string BackupLabel(const std::string& file)
{
  // Storage lists only validated Coldi-YYYYMMDD_HHMMSS-… filenames, newest first.
  return StringUtils::Format("{}-{}-{}  {}:{}:{} UTC", file.substr(6, 4), file.substr(10, 2),
                             file.substr(12, 2), file.substr(15, 2), file.substr(17, 2),
                             file.substr(19, 2));
}

bool ChooseBackupToRestore(CGUIDialogSelect& dialog)
{
  namespace backup = KODI::APPLIANCE::BACKUP;
  const auto files = backup::ListBackups();
  if (files.empty())
  {
    CGUIDialogOK::ShowAndGetInput(CVariant{"Restore"},
                                  CVariant{"No backups found. Check the folder and connection."});
    return false;
  }

  int selected = 0;
  while (!g_application.IsStopping())
  {
    dialog.Reset();
    dialog.SetHeading(CVariant{"Restore"});
    for (const auto& file : files)
      dialog.Add(BackupLabel(file));
    dialog.SetInitialFocus(selected);
    dialog.Open();
    if (!dialog.IsConfirmed())
      break;
    selected = dialog.GetSelectedItem();
    const auto& file = files.at(selected);
    if (!CGUIDialogYesNo::ShowAndGetInput(
            CVariant{"Restore and Restart"},
            CVariant{StringUtils::Format(
                "Restore the backup from {}? This erases your current settings, accounts, "
                "watch history and Saved list. Backed-up Slideshow folders replace current "
                "photos. Only restore a backup you trust.",
                BackupLabel(file))}))
      continue;
    if (backup::Restore(file))
    {
      CServiceBroker::GetAppMessenger()->PostMsg(TMSG_RESTARTAPP);
      return true;
    }
    CGUIDialogOK::ShowAndGetInput(CVariant{"Restore"},
                                  CVariant{"Could not restore this backup. Check the folder "
                                           "and available space or try another backup."});
  }
  return false;
}

constexpr auto SHARE_DIRECTORY = "/run/appliance-slideshow";

bool SlideshowShared()
{
  // systemd owns this directory for the lifetime of the service.
  std::error_code error;
  return std::filesystem::is_directory(SHARE_DIRECTORY, error);
}

void UpdateShareToggle(CFileItem& item)
{
  using namespace std::chrono;
  // systemd recreates this empty runtime directory on every activation.
  // Reopening Settings (or restarting Kodi) must not restart the countdown.
  std::error_code error;
  const auto start = std::filesystem::last_write_time(SHARE_DIRECTORY, error);
  item.SetProperty("ApplianceToggle", error ? "off" : "on");
  std::string countdown;
  if (!error)
  {
    const auto elapsed = std::filesystem::file_time_type::clock::now() - start;
    const auto left = std::clamp(ceil<seconds>(15min - elapsed), 0s, 900s).count();
    countdown = StringUtils::Format("{:02}:{:02}", left / 60, left % 60);
  }
  item.SetProperty("ApplianceCountdown", countdown);
}

void ShowRemoteConnection(bool enable)
{
  const auto settings = CServiceBroker::GetSettingsComponent()->GetSettings();
  const auto* connection = CServiceBroker::GetNetwork().GetFirstConnectedInterface();
  const auto address = connection ? connection->GetCurrentIPAddress() : std::string{};
  if (address.empty())
  {
    CGUIDialogOK::ShowAndGetInput(CVariant{42073}, CVariant{42078});
    return;
  }

  if (enable && !CServiceBroker::GetNetwork().GetServices().EnableApplianceRemote())
  {
    CGUIDialogOK::ShowAndGetInput(CVariant{42073}, CVariant{42032});
    return;
  }

  const auto tcpPort = CServiceBroker::GetSettingsComponent()->GetAdvancedSettings()->m_jsonTcpPort;
  CGUIDialogOK::ShowAndGetInput(
      CVariant{42073},
      CVariant{StringUtils::Format(g_localizeStrings.Get(42079), address,
                                   settings->GetInt(CSettings::SETTING_SERVICES_WEBSERVERPORT),
                                   tcpPort)});
}

void OpenRemoteSettings()
{
  auto& windows = CServiceBroker::GetGUI()->GetWindowManager();
  auto* dialog = windows.GetWindow<CGUIDialogSelect>(WINDOW_DIALOG_SELECT);
  const auto settings = CServiceBroker::GetSettingsComponent()->GetSettings();
  while (!g_application.IsStopping())
  {
    const bool enabled = settings->GetBool(CSettings::SETTING_SERVICES_WEBSERVER);
    dialog->Reset();
    dialog->SetHeading(CVariant{42073});
    dialog->Add(g_localizeStrings.Get(enabled ? 42074 : 42075));
    if (enabled)
      dialog->Add(g_localizeStrings.Get(42077));
    dialog->Open();
    if (!dialog->IsConfirmed())
      return;

    if (dialog->GetSelectedItem() == 1)
    {
      if (!settings->SetBool(CSettings::SETTING_SERVICES_WEBSERVER, false) || !settings->Save())
        CGUIDialogOK::ShowAndGetInput(CVariant{42073}, CVariant{42032});
      return;
    }

    ShowRemoteConnection(!enabled);
  }
}

void OfferRemoteSetup()
{
  if (!KODI::APPLIANCE::NETWORK::Available() || !CServiceBroker::GetNetwork().IsConnected() ||
      CServiceBroker::GetSettingsComponent()->GetSettings()->GetBool(
          CSettings::SETTING_SERVICES_WEBSERVER))
    return;
  auto* dialog = CServiceBroker::GetGUI()->GetWindowManager().GetWindow<CGUIDialogSelect>(
      WINDOW_DIALOG_SELECT);
  dialog->Reset();
  dialog->SetHeading(CVariant{42073});
  dialog->Add(g_localizeStrings.Get(42080));
  dialog->Add(g_localizeStrings.Get(42075));
  dialog->Open();
  if (dialog->IsConfirmed() && dialog->GetSelectedItem() == 1)
    ShowRemoteConnection(true);
}

bool EditChoice(CGUIDialogSelect& dialog, const std::shared_ptr<CSettingString>& setting)
{
  dialog.Reset();
  dialog.SetHeading(CVariant{setting->GetLabel()});
  StringSettingOptions options;
  const bool pi3Limit = setting->GetId() == "appliance.maxresolution" &&
                        KODI::APPLIANCE::GetHardware() == KODI::APPLIANCE::Hardware::Pi3;
  for (const auto& [label, value] : setting->GetTranslatableOptions())
    if (!pi3Limit || value != "2160")
      options.emplace_back(g_localizeStrings.Get(label), value);
  const auto previous = setting->GetValue();
  const auto effective = pi3Limit && previous == "2160" ? "1080" : previous;
  for (const auto& option : options)
  {
    const auto index = dialog.Add(option.label);
    if (option.value == effective)
      dialog.SetSelected(index);
  }
  dialog.Open();
  if (!dialog.IsConfirmed())
    return false;
  const auto& value = options.at(dialog.GetSelectedItem()).value;
  if (value == previous)
    return false;
  if (!setting->SetValue(value) || !CServiceBroker::GetSettingsComponent()->GetSettings()->Save())
  {
    setting->SetValue(previous);
    CGUIDialogOK::ShowAndGetInput(CVariant{setting->GetLabel()}, CVariant{42032});
    return false;
  }
  return true;
}

void EditPlaybackPreferences(CGUIDialogSelect& dialog)
{
  const auto settings = CServiceBroker::GetSettingsComponent()->GetSettings();
  constexpr auto subtitles = "appliance.alwayssubtitles";
  int selected = 0;
  while (!g_application.IsStopping())
  {
    std::vector<std::shared_ptr<CSettingString>> entries;
    dialog.Reset();
    dialog.SetHeading(CVariant{42000});
    for (const char* id : {"appliance.quality", "appliance.animelanguage", "appliance.streamsize",
                           "appliance.bandwidth", "appliance.maxresolution"})
    {
      const auto setting = std::static_pointer_cast<CSettingString>(settings->GetSetting(id));
      if (setting)
      {
        entries.push_back(setting);
        dialog.Add(g_localizeStrings.Get(setting->GetLabel()));
      }
    }
    const bool enabled = settings->GetBool(subtitles);
    CFileItem toggle(g_localizeStrings.Get(42045));
    toggle.SetProperty("ApplianceToggle", enabled ? "on" : "off");
    const int toggleIndex = dialog.Add(toggle);
    const int prowlarr = dialog.Add(g_localizeStrings.Get(42069));
    dialog.SetInitialFocus(selected);
    dialog.Open();
    if (!dialog.IsConfirmed())
      return;
    selected = dialog.GetSelectedItem();
    if (selected == toggleIndex)
    {
      if (!settings->SetBool(subtitles, !enabled) || !settings->Save())
      {
        settings->SetBool(subtitles, enabled);
        CGUIDialogOK::ShowAndGetInput(CVariant{42000}, CVariant{42032});
      }
      continue;
    }
    if (selected == prowlarr)
    {
      KODI::APPLIANCE::ConfigureProwlarr();
      continue;
    }
    EditChoice(dialog, entries.at(selected));
  }
}

struct FolderImport : public CGUIListItem
{
  std::string root;
  std::set<std::string> paths;
  bool refresh{false};
  bool failed{false};
  CVariant show;
};

struct CatalogResult : public CGUIListItem
{
  CVariant response;
  int showId{0};
  int season{-1};
  bool configured{true};
  std::shared_ptr<std::atomic_bool> cancelled;
};

// Resolve dimensions after Kodi has expanded the shared card includes. The same
// metrics drive list capacity, focus navigation, artwork, badges and overflow.
using Dimensions = std::map<std::string, int, std::less<>>;

void ApplyDimensions(TiXmlElement& element, const Dimensions& shelf, const Dimensions& grid)
{
  const char* type = element.Attribute("type");
  const auto& values = type && std::string_view(type) == "panel" ? grid : shelf;
  for (auto* attr = element.FirstAttribute(); attr; attr = attr->Next())
  {
    if (const auto it = values.find(attr->Value()); it != values.end())
      attr->SetIntValue(it->second);
  }
  if (auto* text = element.FirstChild(); text && text->ToText())
  {
    if (const auto it = values.find(text->Value()); it != values.end())
      text->SetValue(std::to_string(it->second));
  }
  for (auto* child = element.FirstChildElement(); child; child = child->NextSiblingElement())
    ApplyDimensions(*child, values, grid);
}
} // namespace

bool CGUIWindowHome::Load(TiXmlElement* root)
{
  if (!root)
    return false;

  // The skin scales each axis independently. Fit square-pixel artwork in the
  // calibrated area, keeping at least the original size on both axes.
  float sx, sy;
  CServiceBroker::GetWinSystem()->GetGfxContext().GetGUIScaling(GetCoordsRes(), sx, sy);
  const float x = std::max(1.f, sx / sy);
  const float y = std::max(1.f, sy / sx);
  using KODI::APPLIANCE::PosterLayout;
  // The fixed rail occupies the left margin. Keep the right margin for the
  // next poster on Home and the scrollbar in finite collections.
  constexpr int contentLeft = 164;
  const int shelfWidth = GetCoordsRes().iWidth - contentLeft;
  const int content = shelfWidth - 70;
  const int shelfHeight = GetCoordsRes().iHeight - 138;
  const int gridHeight = shelfHeight - 26;
  const int available = std::lround((shelfWidth - 98) / x);
  const auto shelf = PosterLayout::Calculate(available, std::lround(shelfHeight / y), true);
  const auto grid =
      PosterLayout::Calculate(std::lround(content / x), std::lround(gridHeight / y), false);
  // Collect one extra eligible title to distinguish overflow from an exact fit.
  m_shelfCapacity = shelf.columns;
  m_gridPrefetch = 4 * grid.columns;
  const auto dimensions = [x, y](const PosterLayout& layout) -> Dimensions
  {
    const int width = std::lround(layout.posterWidth * x);
    const int height = std::lround(layout.posterHeight * y);
    const int pitch = std::lround(layout.pitchX * x);
    const int row = std::lround(layout.pitchY * y);
    const int header = std::lround(layout.headerHeight * y);
    return {{"@pitchX", pitch}, {"@pitchY", row}, {"@headerHeight", header},
            {"@posterWidth", width}, {"@posterHeight", height}, {"@posterCenter", width / 2},
            {"@iconCenter", height / 2 - 16}, {"@labelTop", height - 80},
            {"@labelWidth", width - 20}, {"@watchedLeft", width - 38},
            {"@inset", std::lround(layout.left * x)}, {"@listWidth", layout.columns * pitch},
            {"@listHeight", row - header}};
  };
  auto homeDimensions = dimensions(shelf);
  // Continue the same pitch into the right margin, beyond the focusable list.
  const int moreLeft = homeDimensions.at("@inset") + homeDimensions.at("@listWidth");
  const int moreWidth = shelfWidth - moreLeft;
  constexpr int actionsLeft = 550;
  const int scrollbarInset = GetCoordsRes().iHeight / 20;
  homeDimensions.insert({{"@shelfWidth", shelfWidth}, {"@moreLeft", moreLeft},
                         {"@moreWidth", moreWidth},
                         {"@sheetWidth", shelfWidth + 8}, {"@sheetHeight", GetCoordsRes().iHeight - 44},
                         {"@sheetShadowWidth", shelfWidth + 128},
                         {"@sheetShadowHeight", GetCoordsRes().iHeight + 76},
                         {"@content", content}, {"@shelfHeight", shelfHeight},
                         {"@contentLeft", contentLeft}, {"@importLeft", -contentLeft},
                         {"@scrollbar", content + 18}, {"@scrollbarTop", scrollbarInset - 18},
                         {"@scrollbarHeight", GetCoordsRes().iHeight - 2 * scrollbarInset},
                         {"@actionsLeft", actionsLeft}, {"@actions", content - actionsLeft},
                         {"@playerTop", GetCoordsRes().iHeight - 56},
                         {"@importTop", GetCoordsRes().iHeight - 86},
                         {"@screenWidth", GetCoordsRes().iWidth}});
  auto gridDimensions = dimensions(grid);
  gridDimensions.emplace("@gridHeight", gridHeight);
  m_gridWidth = gridDimensions.at("@listWidth");
  m_gridInset = gridDimensions.at("@inset");
  ApplyDimensions(*root, homeDimensions, gridDimensions);
  return CGUIWindow::Load(root);
}

CGUIWindowHome::CGUIWindowHome(void) : CGUIWindow(WINDOW_HOME, "Home.xml")
{
  m_loadType = KEEP_IN_MEMORY;

  CServiceBroker::GetFavouritesService().Events().Subscribe(this, &CGUIWindowHome::OnFavoritesUpdated);
  CServiceBroker::GetAnnouncementManager()->AddAnnouncer(this);
}

CGUIWindowHome::~CGUIWindowHome(void)
{
  CServiceBroker::GetFavouritesService().Events().Unsubscribe(this);
  CServiceBroker::GetAnnouncementManager()->RemoveAnnouncer(this);
}

std::vector<int> CGUIWindowHome::HomeRows() const
{
  // Follow the visible order in Home.xml, independently of control IDs.
  std::vector<int> rows;
  const auto append = [&](int control)
  {
    const auto shelf = m_shelves.find(control);
    if (shelf != m_shelves.end() && !shelf->second.IsEmpty())
      rows.push_back(control);
  };
  append(CONTINUE_WATCHING);
  append(RECOMMENDED_MOVIES);
  append(RECOMMENDED_SHOWS);
  for (const auto& feed : FEEDS)
  {
    append(feed.control);
    if (feed.control == TRENDING && GetProperty("ApplianceRetryFeeds").asBoolean())
      rows.push_back(RETRY_FEEDS);
  }
  return rows;
}

bool CGUIWindowHome::OnAction(const CAction &action)
{
  const bool vertical = action.GetID() == ACTION_MOVE_UP || action.GetID() == ACTION_MOVE_DOWN;
  if (!vertical)
    m_shelfColumn = 0;

  const bool back = action.GetID() == ACTION_NAV_BACK || action.GetID() == ACTION_PREVIOUS_MENU;
  if (back && GetProperty("ApplianceLoading").asBoolean())
  {
    g_application.StopPlaying();
    return true;
  }
  int focus = GetFocusedControlID();
  if (m_shelves.count(focus - MORE_BUTTON_BASE))
  {
    focus -= MORE_BUTTON_BASE;
    if (back || action.GetID() == ACTION_MOVE_LEFT)
    {
      SET_CONTROL_FOCUS(focus, 0);
      return true;
    }
    if (!vertical)
      return CGUIWindow::OnAction(action);
  }
  if (IsRailButton(focus))
  {
    // A late catalog response shouldn't close the rail once the viewer is navigating it.
    if (vertical || action.GetID() == ACTION_SELECT_ITEM)
      m_waitingForContent = false;
    if (action.GetID() == ACTION_MOVE_RIGHT || back)
    {
      // The container keeps its own selection and scroll position while the rail is open.
      if (m_railReturn && GetFirstFocusableControl(m_railReturn))
      {
        SET_CONTROL_FOCUS(m_railReturn, 0);
        return true;
      }
      const bool home = !m_titleView && !m_catalogShow.isObject();
      if (home ? !HomeRows().empty() : !m_titles.IsEmpty())
      {
        RestoreBrowseFocus();
        return true;
      }
      // Back must still leave an empty page or cancel a pending search.
      if (!back)
        return true;
    }
  }
  if (action.GetID() == ACTION_MOVE_RIGHT && !m_titleView && !m_catalogShow.isObject())
  {
    const auto shelf = m_shelves.find(focus);
    if (shelf != m_shelves.end() &&
        GetProperty("ApplianceMore" + std::to_string(shelf->first)).asBoolean())
    {
      CGUIMessage selected(GUI_MSG_ITEM_SELECTED, GetID(), shelf->first);
      OnMessage(selected);
      const int last = shelf->second.Size() - 1;
      if (selected.GetParam1() == last)
      {
        SET_CONTROL_FOCUS(MORE_BUTTON_BASE + focus, 0);
        return true;
      }
    }
  }
  if (vertical && !m_titleView && !m_catalogShow.isObject() &&
      (focus == RETRY_FEEDS || m_shelves.count(focus)))
  {
    const auto shelves = HomeRows();
    const auto current = std::find(shelves.begin(), shelves.end(), focus);
    if (current != shelves.end())
    {
      const auto index = std::distance(shelves.begin(), current);
      const auto next = index + (action.GetID() == ACTION_MOVE_UP ? -1 : 1);
      if (next >= 0 && next < static_cast<int>(shelves.size()))
      {
        // Kodi takes a one-based column and clamps it to the last item. Keep the
        // requested column across short rows while moving vertically.
        if (!m_shelfColumn && focus != RETRY_FEEDS)
        {
          CGUIMessage selected(GUI_MSG_ITEM_SELECTED, GetID(), focus);
          OnMessage(selected);
          m_shelfColumn = selected.GetParam1() + 1;
        }
        SET_CONTROL_FOCUS(shelves[next], m_shelfColumn);
      }
      return true;
    }
  }
  static unsigned int min_hold_time = 1000;
  if (action.GetID() == ACTION_NAV_BACK && action.GetHoldTime() < min_hold_time)
  {
    const auto& components = CServiceBroker::GetAppComponents();
    const auto appPlayer = components.GetComponent<CApplicationPlayer>();
    if (appPlayer->IsPlaying() && (!appPlayer->IsRemotePlaying() || appPlayer->HasAudio()))
    {
      CGUIComponent* gui = CServiceBroker::GetGUI();
      if (gui)
        gui->GetWindowManager().SwitchToFullScreen();

      return true;
    }
  }
  if (back)
  {
    CancelCatalog();
    if (m_catalogSeason.isObject())
    {
      m_catalogSeason = {};
      m_restoreCard = m_seasonCard;
      ShowTitles();
      RestoreBrowseFocus();
      return true;
    }
    if (m_catalogShow.isObject())
    {
      m_catalogShow = {};
      m_restoreCard = m_showCard;
      ShowTitles();
      RestoreBrowseFocus();
      return true;
    }
    if (m_titleView)
    {
      ShowHomeFeed();
      RestoreBrowseFocus();
      return true;
    }
    if (focus == RETRY_FEEDS || m_shelves.count(focus))
    {
      m_originShelf = 0;
      RestoreBrowseFocus();
      return true;
    }
  }
  const bool handled = CGUIWindow::OnAction(action);
  if ((GetFocusedControlID() == TITLE_LIST || (m_titleView == SEARCH && m_titles.IsEmpty())) &&
      (action.GetID() == ACTION_MOVE_DOWN || action.GetID() == ACTION_PAGE_DOWN ||
       action.GetID() == ACTION_SCROLL_DOWN || action.GetID() == ACTION_MOUSE_WHEEL_DOWN))
    PrefetchGrid(true);
  return handled;
}

void CGUIWindowHome::RestoreBrowseFocus()
{
  m_railReturn = 0;
  int focus = SEARCH;
  if (m_titleView || m_catalogShow.isObject())
  {
    if (!m_titles.IsEmpty())
      focus = TITLE_LIST;
    else if (m_catalogShow.isObject() && GetProperty("ApplianceBrowseWatch").asBoolean())
      focus = MARK_WATCHED;
    else if (IsRailButton(m_titleView))
      focus = m_titleView;
  }
  else
  {
    const auto rows = HomeRows();
    if (std::find(rows.begin(), rows.end(), m_originShelf) != rows.end())
      focus = m_originShelf;
    else if (!rows.empty())
      focus = rows.front();
  }
  m_waitingForContent = IsRailButton(focus);
  SET_CONTROL_FOCUS(focus, 0);
}

void CGUIWindowHome::OpenTitleGrid(int view)
{
  CancelCatalog();
  m_titleView = view;
  m_originShelf = IsRailButton(view) ? 0 : view;
  m_catalogGrid = {};
  m_catalogShow = {};
  m_catalogSeason = {};
  m_catalogError = 0;
  m_restoreCard.clear();
  m_titles.Clear();
  if (FindFeed(view))
    m_catalogGrid = m_feeds.at(view);
  else if (view == SEARCH && !m_search.empty())
    RequestCatalog(CatalogRequest::Search, "/search/multi?query=" + CURL::Encode(m_search));
  ShowTitles();
  RestoreBrowseFocus();
}

void CGUIWindowHome::OnInitWindow()
{
  const bool setupComplete = KODI::APPLIANCE::IsSetupComplete();
  SetProperty("ApplianceSetupComplete", setupComplete);
  SetProperty("ApplianceNetworkSettings", KODI::APPLIANCE::NETWORK::Available());
  CGUIWindow::OnInitWindow();
  if (!setupComplete)
  {
    int step = USE_LOCAL_MEDIA;
    if (KODI::APPLIANCE::NETWORK::Available())
      step = CServiceBroker::GetNetwork().IsConnected() ? TORBOX_ACCOUNT : NETWORK_SETTINGS;
    SET_CONTROL_FOCUS(step, 0);
  }
  if (setupComplete && !m_titleView && !m_catalogShow.isObject())
  {
    ShowHomeFeed();
    if (GetFocusedControlID() == SEARCH && !m_railReturn)
      RestoreBrowseFocus();
  }
  else if (setupComplete)
    ShowTitles();
}

void CGUIWindowHome::OnDeinitWindow(int nextWindowID)
{
  CancelCatalog();
  CancelShelves();
  m_recommendations.Cancel();
  // Keep the header action visible while fullscreen temporarily owns focus.
  if (nextWindowID != WINDOW_FULLSCREEN_VIDEO || GetFocusedControlID() != PLAY_TRAILER)
    m_trailer.Bind(*this, nullptr);
  CGUIWindow::OnDeinitWindow(nextWindowID);
}

void CGUIWindowHome::OnFavoritesUpdated(const CFavouritesService::FavouritesUpdated&)
{
  CGUIMessage message(FAVORITES_CHANGED, 0, 0);
  CServiceBroker::GetGUI()->GetWindowManager().SendThreadMessage(message, WINDOW_HOME);
}

void CGUIWindowHome::FrameMove()
{
  if (m_shareToggle && std::chrono::steady_clock::now() >= m_shareCheck)
  {
    m_shareCheck = std::chrono::steady_clock::now() + std::chrono::seconds(1);
    UpdateShareToggle(*m_shareToggle);
  }

  // Wait until the viewer has left details and playback has settled. Run even
  // in local-only mode, independently of the online shelf refresh.
  const auto now = std::chrono::steady_clock::now();
  if (now >= m_nextCleanup && !m_titleView && !m_catalogShow.isObject() && !m_importing &&
      !m_catalogRequest && GetProperty("ApplianceSetupComplete").asBoolean())
  {
    m_nextCleanup = now + std::chrono::seconds(10);
    auto& components = CServiceBroker::GetAppComponents();
    if (components.GetComponent<CApplicationPowerHandling>()->GlobalIdleTime() >= 30 &&
        CServiceBroker::GetGUI()->GetWindowManager().GetActiveWindowOrDialog() == WINDOW_HOME &&
        !g_application.HasAppliancePlayback() && !components.GetComponent<CApplicationPlayer>()->IsPlaying() &&
        !CVideoLibraryQueue::GetInstance().IsRunning() && KODI::APPLIANCE::PruneCatalog())
      m_nextCleanup = now + std::chrono::hours(6);
  }

  // Only a completed or failed online request arms the timer. Keep all
  // profile and provider I/O out of the per-frame path.
  if (!m_titleView && !m_catalogShow.isObject() && !m_shelfRequest &&
      m_feedExpiry != std::chrono::steady_clock::time_point{} &&
      std::chrono::steady_clock::now() >= m_feedExpiry)
  {
    m_feedExpiry = {};
    m_nextShelf = 0;
    RequestNextShelf();
  }

  if (now >= m_nextRecommendationCheck && !m_titleView && !m_catalogShow.isObject())
  {
    m_nextRecommendationCheck = now + std::chrono::seconds(1);
    const bool available = !m_importing && !m_shelfRequest && !m_catalogRequest &&
                           GetProperty("ApplianceSetupComplete").asBoolean() &&
                           !GetProperty("ApplianceLocalOnly").asBoolean() &&
                           CServiceBroker::GetGUI()->GetWindowManager().GetActiveWindowOrDialog() ==
                               WINDOW_HOME;
    if (m_recommendations.Poll(available))
    {
      BindCatalogShelf(RECOMMENDED_MOVIES);
      BindCatalogShelf(RECOMMENDED_SHOWS);
    }
  }
}

void CGUIWindowHome::ShowHomeFeed()
{
  CancelCatalog();
  m_titleView = 0;
  m_catalogShow = {};
  m_catalogSeason = {};
  m_catalogGrid = {};
  m_catalogError = 0;
  if (KODI::APPLIANCE::IsLocalOnly())
  {
    CancelShelves();
    m_recommendations.Cancel();
    m_cacheLoaded = false;
    m_feeds.clear();
    m_failedFeeds.clear();
    m_feedRetries = 0;
    m_trendingError = 0;
    SetProperty("ApplianceRetryFeeds", false);
    m_feedExpiry = {};
  }
  else if (!m_shelfRequest)
  {
    if (!m_cacheLoaded)
    {
      const auto delay = m_catalogCache.Restore(FEED_CACHE, FEED_ROUTES, m_feeds, std::time(nullptr));
      m_feedExpiry = std::chrono::steady_clock::now() + delay;
      m_cacheLoaded = true;
    }
    if (m_trendingError == 42086 || std::chrono::steady_clock::now() >= m_feedExpiry)
    {
      m_nextShelf = 0;
      RequestNextShelf();
    }
  }
  ShowTitles();
}

void CGUIWindowHome::CancelShelves()
{
  m_pendingShelf = {};
  if (m_shelfRequest)
  {
    *m_shelfRequest = true;
    m_shelfRequest.reset();
    // An interrupted initial pass may not have visited all feeds yet.
    if (!m_retryingFeeds)
      m_failedFeeds.clear();
    m_feedExpiry = {};
  }
}

void CGUIWindowHome::RequestNextShelf()
{
  // One background request at a time, independent of search and details.
  if (m_nextShelf == 0)
  {
    m_retryingFeeds = !m_failedFeeds.empty();
    SetProperty("ApplianceRetryFeeds", false);
    if (GetFocusedControlID() == RETRY_FEEDS)
      RestoreBrowseFocus();
  }
  while (m_retryingFeeds && m_nextShelf < FEEDS.size() &&
         !m_failedFeeds.count(FEEDS[m_nextShelf].control))
    ++m_nextShelf;
  if (m_nextShelf < FEEDS.size())
  {
    RequestCatalog(CatalogRequest::Shelf, FEEDS[m_nextShelf].route);
    if (!m_titleView && !m_catalogShow.isObject() && FEEDS[m_nextShelf].control <= TRENDING)
      SetProperty("ApplianceTrendingEmpty", g_localizeStrings.Get(42062));
    return;
  }
  std::chrono::seconds retry{};
  if (m_failedFeeds.empty())
  {
    m_feedRetries = 0;
  }
  else
  {
    SetProperty("ApplianceRetryFeeds", true);
    retry = std::chrono::seconds(std::min(900u, 5u << m_feedRetries));
    m_feedRetries = std::min(8u, m_feedRetries + 1);
  }
  const auto delay = m_catalogCache.Save(FEED_CACHE, FEED_ROUTES, m_feeds, std::time(nullptr), retry);
  m_feedExpiry = std::chrono::steady_clock::now() + delay;
  if (!m_titleView && !m_catalogShow.isObject())
    BindCatalogShelf(TRENDING);
}

void CGUIWindowHome::BindCards(int control, CFileItemList& current, const CFileItemList& cards,
                               const std::string& restore)
{
  CGUIMessage selected(GUI_MSG_ITEM_SELECTED, GetID(), control);
  OnMessage(selected);
  int index = std::max(0, selected.GetParam1());
  const auto previous = index < current.Size() ? current.Get(index) : nullptr;
  const std::string path = !restore.empty() ? restore : previous ? previous->GetPath() : "";
  // A removal can shift the remaining cards in place. Opening a show's
  // seasons or episodes starts a new list and must not inherit that index.
  const bool keepIndex = previous && !m_catalogShow.isObject() &&
                         (m_titleView == FAVORITES || m_titleView == WATCHED ||
                          IsRecommendation(control) || IsRecommendation(m_titleView));
  DecorateCards(cards);
  current.Assign(cards);
  index = keepIndex ? std::min(index, std::max(0, current.Size() - 1)) : 0;
  for (int i = 0; i < current.Size(); ++i)
  {
    // A catalog result may now have a library folder for the same series.
    if (URIUtils::PathEquals(current.Get(i)->GetPath(), path, true))
    {
      index = i;
      break;
    }
  }
  CGUIMessage bind(GUI_MSG_LABEL_BIND, GetID(), control, index);
  bind.SetPointer(&current);
  OnMessage(bind);
}

void CGUIWindowHome::DecorateCards(const CFileItemList& cards)
{
  for (const auto& card : cards)
  {
    auto path = card->GetPath();
    if (card->m_bIsFolder)
      URIUtils::RemoveSlashAtEnd(path);
    // Apply the same episode inventory to Saved, activity, search and catalog cards.
    const auto type = card->GetProperty("ApplianceCatalogType").asString();
    if (type == "tv" || type == "season")
    {
      const auto scope = KODI::APPLIANCE::GetWatchScope(*card);
      if (scope && scope->showId > 0)
      {
        const auto it = m_downloadedSeasons.find(scope->showId);
        const bool downloaded = it != m_downloadedSeasons.end() &&
                                (scope->season < 0 || it->second.count(scope->season) != 0);
        card->SetProperty("ApplianceDownloaded", downloaded);
      }
    }
    if (const auto progress = m_catalogProgress.find(path); progress != m_catalogProgress.end())
      KODI::APPLIANCE::SetWatchProperties(*card, progress->second);
    else if (!card->HasProperty("ApplianceProgress"))
      KODI::APPLIANCE::SetWatchProperties(*card, {});
  }
}

void CGUIWindowHome::PrefetchGrid(bool retry)
{
  const auto* feed = FindFeed(m_titleView);
  if (retry)
    m_emptyPages = 0;
  if ((!feed && m_titleView != SEARCH) || m_catalogShow.isObject() || m_catalogRequest ||
      (m_catalogError && !retry) || m_emptyPages >= 3 || !HasNextPage(m_catalogGrid))
    return;

  CGUIMessage selected(GUI_MSG_ITEM_SELECTED, GetID(), TITLE_LIST);
  OnMessage(selected);
  if (m_titles.Size() - std::max(0, selected.GetParam1()) >= m_gridPrefetch)
    return;

  const std::string route = feed ? feed->route : "/search/multi?query=" + CURL::Encode(m_search);
  RequestCatalog(CatalogRequest::More, NextPage(route, m_catalogGrid));
}

void CGUIWindowHome::UpdateActivePage()
{
  int page = 0;
  if (m_settingsOpen)
    page = APPLIANCE_SETTINGS;
  else if (!m_catalogShow.isObject() && (!m_titleView || IsRailButton(m_titleView)))
    page = m_titleView ? m_titleView : HOME_FEED;
  SetProperty("ApplianceActivePage", page);
}

void CGUIWindowHome::ShowTitles()
{
  UpdateActivePage();
  const bool browsing = m_catalogShow.isObject();
  const bool home = m_titleView == 0 && !browsing;
  const bool expanded = m_titleView != 0 && !IsRailButton(m_titleView);
  const int depth = static_cast<int>(expanded) + static_cast<int>(browsing) +
                    static_cast<int>(m_catalogSeason.isObject());
  // Replay only on a change of destination or level, never when a page of
  // results arrives. Reset an unfinished transition before a repeated key.
  const int previousDepth = GetProperty("ApplianceDepth").asInteger();
  if (depth != previousDepth || m_titleView != GetProperty("ApplianceView").asInteger())
  {
    SetProperty("ApplianceDepth", depth);
    SetProperty("ApplianceView", m_titleView);
    SetProperty("ApplianceMotion", depth > previousDepth ? "enter" :
                                   depth < previousDepth ? "back" : "page");
    if (auto* content = GetControl(PAGE_CONTENT))
    {
      content->CGUIControl::ResetAnimation(ANIM_TYPE_WINDOW_OPEN);
      content->CGUIControl::QueueAnimation(ANIM_TYPE_WINDOW_OPEN);
    }
  }
  SetProperty("ApplianceAtHome", home);
  SetProperty("ApplianceExpandedShelf", expanded);
  SetProperty("ApplianceBrowsingShow", browsing);
  SetProperty("AppliancePagedCatalog", !browsing && (m_titleView == SEARCH || FindFeed(m_titleView)));
  if (auto* panel = dynamic_cast<CGUIPanelContainer*>(GetControl(TITLE_LIST)))
  {
    const bool query = m_titleView == SEARCH && !m_search.empty();
    const int top = depth ? 180 : (query ? 194 : 164);
    panel->SetPosition(browsing ? 8 : m_gridInset, top - 18);
    panel->SetTopPreview(top - (depth ? 22 : 0));
    panel->SetHeight(GetCoordsRes().iHeight - top - (depth ? 22 : 0));
    panel->SetWidth(browsing ? GetCoordsRes().iWidth - 170 : m_gridWidth);
  }
  const bool unmatchedShow = browsing && m_catalogShow.isMember("unmatched");
  m_browseFavorite.reset();
  if (browsing && !unmatchedShow)
    m_browseFavorite = KODI::APPLIANCE::SeriesFavorite(
        m_catalogShow["id"].asInteger(), m_catalogShow["name"].asString(),
        KODI::APPLIANCE::CatalogImage(m_catalogShow["poster_path"]));
  SetProperty("ApplianceSaveShow",
              m_browseFavorite ? g_localizeStrings.Get(
                                     KODI::APPLIANCE::FavoriteActionLabel(*m_browseFavorite, true))
                               : std::string{});
  SetProperty("ApplianceBrowseWatch", browsing && !unmatchedShow);
  SetProperty("ApplianceBrowseRefresh", browsing && !unmatchedShow && !m_catalogSeason.isObject() &&
              !KODI::APPLIANCE::IsLocalOnly());
  if (browsing && !unmatchedShow)
  {
    for (int id : {PLAY_TRAILER, MARK_WATCHED, RESET_WATCHED, REFRESH_DATA, SAVE_SHOW})
      KODI::APPLIANCE::FitAction(GetControl(id), 16.f);
  }
  // Reserve room for a trailer even before its lookup completes. Season pages
  // can use the space that Refresh Data occupies on the show page.
  if (auto* heading = GetControl(SECTION_TITLE))
  {
    const auto* actions = GetControl(BROWSE_ACTIONS);
    const auto* refresh = GetControl(REFRESH_DATA);
    float width = 1330.f;
    if (browsing && actions && !unmatchedShow)
    {
      width = actions->GetXPosition() - 24.f;
      if (refresh && !GetProperty("ApplianceBrowseRefresh").asBoolean())
        width += refresh->GetWidth();
    }
    heading->SetWidth(width);
    if (auto* context = GetControl(SECTION_CONTEXT))
      context->SetWidth(width);
  }
  SetProperty("ApplianceLocalOnly", KODI::APPLIANCE::IsLocalOnly());
  SetProperty("ApplianceQuery", m_titleView == SEARCH ? m_search : std::string{});
  auto query = m_search;
  StringUtils::ToLower(query);
  const bool search = !browsing && m_titleView == SEARCH;
  const bool showWatching = home || (!browsing && m_titleView == CONTINUE_WATCHING);
  const bool showWatched = !browsing && m_titleView == WATCHED;
  const bool localGrid = !browsing && m_titleView == LOCAL_MEDIA;
  const bool savedGrid = !browsing && m_titleView == FAVORITES;
  const auto* sortSetting = browsing ? nullptr : CollectionSortSetting(m_titleView);
  if (sortSetting)
    KODI::APPLIANCE::FitAction(GetControl(SORT_COLLECTION), 16.f);
  const auto order = sortSetting
                         ? CServiceBroker::GetSettingsComponent()->GetSettings()->GetString(sortSetting)
                         : std::string{};
  const bool byAdded = order == "added";
  const bool byWatched = order == "watched";
  const auto folders = showWatched || search || unmatchedShow || localGrid
                           ? KODI::APPLIANCE::MediaFolders()
                           : CVariant{};
  using namespace KODI::APPLIANCE;
  const bool needLocal = localGrid && !folders.empty();
  // Home builds Continue Watching here. Each other page builds only its selected collection.
  CFileItemList grid;
  m_libraryTitles.clear();
  m_downloadedSeasons.clear();
  std::map<int, CFileItemPtr> seriesCards;
  struct Series
  {
    CFileItemPtr card;
    EpisodeProgress progress;
    std::map<std::pair<int, int>, std::string> episodeKeys;
    CFileItemPtr localCard;
    bool started{false};
  };
  std::map<int, Series> series;
  std::vector<std::pair<CDateTime, CFileItemPtr>> activity;
  const auto seriesCard = [&](const CFileItem& episode) -> CFileItemPtr
  {
    auto [it, inserted] = seriesCards.try_emplace(episode.GetVideoInfoTag()->m_iIdShow);
    if (inserted)
      it->second = FavoriteTarget(episode);
    return it->second;
  };
  // A series takes the newest eligible episode date for this collection.
  const auto updateDate = [](CFileItem& card, const std::string& date)
  {
    if (date > card.GetProperty("ApplianceSortDate").asString())
      card.SetProperty("ApplianceSortDate", date);
  };
  m_gridKeys.clear();
  CVideoDatabase database;
  const auto decorateMovie = [&](CFileItem& movie, bool downloaded)
  {
    const auto* tag = movie.GetVideoInfoTag();
    std::map<std::string, std::string> art;
    if (database.GetArtForItem(tag->m_iDbId, tag->m_type, art))
      movie.SetArt(art);
    movie.SetProperty("ApplianceDownloaded", downloaded);
  };
  m_catalogProgress.clear();
  const bool localShow = browsing && m_catalogShow.isMember("localShowId");
  const bool recommended = !browsing && IsRecommendation(m_titleView);
  const bool catalogOnly = browsing || recommended || FindFeed(m_titleView);
  const bool collectHistory = !browsing;
  const bool excludeFamily =
      CServiceBroker::GetSettingsComponent()->GetSettings()->GetBool(EXCLUDE_FAMILY);
  bool historyValid = false;
  std::vector<RecommendationSeed> history;
  if (database.Open())
  {
    CFileItemList movies, episodes;
    const bool moviesRead = !browsing && database.GetMoviesNav("videodb://movies/titles/", movies);
    const bool episodesRead = database.GetEpisodesNav("videodb://tvshows/titles/-1/-1/", episodes);
    historyValid = moviesRead && episodesRead;
    for (const auto* items : {&movies, &episodes})
    {
      for (const auto& item : *items)
      {
        const auto title = GetTitle(*item);
        if (title.key.empty() || !m_libraryTitles.emplace(title.key, item).second)
          continue;
        const auto* tag = item->GetVideoInfoTag();
        const auto progress = GetWatchProgress(*tag);
        const bool inProgress = !progress.watched && progress.fraction > 0;
        SetWatchProperties(*item, progress);
        m_catalogProgress.emplace("appliance://catalog/" + title.key, progress);
        if (!title.episode.empty())
        {
          // Episodes only contribute to the parent show outside its own browser.
          if (const auto card = seriesCard(*item))
          {
            const int id = SeriesFavoriteId(card->GetPath());
            auto& group = series[id];
            group.card = card;
            if (showWatched && byAdded && tag->m_dateAdded.IsValid())
              updateDate(*card, tag->m_dateAdded.GetAsDBDateTime());
            group.started |= progress.watched || inProgress;
            group.progress[tag->m_iSeason].try_emplace(tag->m_iEpisode, progress);
            if (showWatching && inProgress)
              group.episodeKeys.emplace(std::make_pair(tag->m_iSeason, tag->m_iEpisode), title.key);
            std::string added;
            // Collect download badges for every view, but build local cards only in Local Media.
            const bool needCard = needLocal && (!group.localCard || byAdded || byWatched);
            const auto known = m_downloadedSeasons.find(id);
            if (!needCard && known != m_downloadedSeasons.end() && known->second.count(tag->m_iSeason))
              continue;
            if (HasDownloadedCopy(title, needCard && byAdded ? &added : nullptr))
            {
              m_downloadedSeasons[id].insert(tag->m_iSeason);
              if (!needCard)
                continue;
              if (!group.localCard)
              {
                group.localCard = std::make_shared<CFileItem>(*card);
                group.localCard->SetProperty("ApplianceCatalogType", "tv");
                group.localCard->SetProperty("ApplianceLocalShow", true);
                grid.Add(group.localCard);
              }
              if (byAdded)
                updateDate(*group.localCard,
                           added.empty() ? tag->m_dateAdded.GetAsDBDateTime() : added);
              if (byWatched)
                updateDate(*group.localCard, tag->m_lastPlayed.GetAsDBDateTime());
            }
          }
          continue;
        }
        const bool match = search &&
            StringUtils::FindWords(item->GetLabel().c_str(), query.c_str()) != std::string::npos;
        // Share one index read between the download badge and recommendation genres.
        const bool started = collectHistory && (inProgress || progress.watched);
        const auto entry = match || needLocal || (started && excludeFamily)
                               ? LoadIndexEntry(title)
                               : CVariant{};
        if (started)
        {
          // GetTitle has validated the decimal TMDb ID in the anchor filename.
          const auto id = title.key.substr(sizeof("movie:tmdb:") - 1);
          if (id.size() <= 9)
            history.push_back({"movie", std::stoi(id), progress, GenreIds(entry)});
        }
        if (catalogOnly)
          continue;
        if ((showWatching && inProgress) || (showWatched && progress.watched))
        {
          if (byAdded && tag->m_dateAdded.IsValid())
            updateDate(*item, tag->m_dateAdded.GetAsDBDateTime());
          activity.emplace_back(progress.activity, item);
        }
        if (!match && !needLocal)
          continue;
        std::string added;
        const bool downloaded = HasDownloadedCopyInEntry(entry, byAdded ? &added : nullptr);
        if (needLocal && downloaded)
        {
          if (byAdded)
            updateDate(*item, added.empty() ? tag->m_dateAdded.GetAsDBDateTime() : added);
          if (byWatched)
            updateDate(*item, tag->m_lastPlayed.GetAsDBDateTime());
          grid.Add(item);
        }
        if (match || downloaded)
          decorateMovie(*item, downloaded);
        if (match)
        {
          m_gridKeys.insert(title.key);
          grid.Add(item);
        }
      }
    }
  }
  for (const auto& [id, group] : series)
  {
    const bool match = search &&
        StringUtils::FindWords(group.card->GetLabel().c_str(), query.c_str()) != std::string::npos;
    if (match)
    {
      auto card = std::make_shared<CFileItem>(*group.card);
      card->SetProperty("ApplianceCatalogType", "tv");
      m_gridKeys.insert("tv:tmdb:" + std::to_string(id));
      grid.Add(card);
    }
    if (!group.started)
      continue;
    const auto catalog = CachedSeries(id);
    const auto summary = SummarizeWatchProgress(group.progress, catalog);
    if (collectHistory && id > 0)
      history.push_back({"tv", id, summary.show, GenreIds(catalog)});
    auto path = group.card->GetPath();
    URIUtils::RemoveSlashAtEnd(path);
    m_catalogProgress.emplace(path, summary.show);
    for (const auto& [season, progress] : summary.seasons)
      m_catalogProgress.emplace(path + "/season/" + std::to_string(season), progress);

    if (!(summary.show.watched ? showWatched : showWatching))
      continue;
    // Display and act on the whole series, while keeping the shortest route to
    // the most recent unfinished episode or season when OK is pressed.
    auto card = std::make_shared<CFileItem>(*group.card);
    card->SetProperty("ApplianceCatalogType", "tv");
    if (summary.card == SeriesProgress::Card::Episode)
      card->SetProperty("ApplianceContinueEpisode",
                        group.episodeKeys.at({summary.season, summary.episode}));
    else if (summary.card == SeriesProgress::Card::Season)
      card->SetProperty("ApplianceContinueSeason", summary.season);
    activity.emplace_back(summary.show.activity, card);
  }

  if (collectHistory && historyValid)
    m_recommendations.SetHistory(CSpecialProtocol::TranslatePath("special://profile/appliance/"),
                                 std::move(history), std::time(nullptr), excludeFamily);

  // Unmatched files keep their real paths and independent bookmarks. Group
  // recognizable episodes for browsing without assigning a guessed provider ID.
  std::set<std::string> listed;
  std::map<std::string, CFileItemPtr> unmatchedGroups;
  std::map<std::string, CFileItemList> unmatchedByDirectory;
  for (auto folder = folders.begin_map(); folder != folders.end_map(); ++folder)
  {
    const auto& unmatched = folder->second["unmatched"];
    for (auto file = unmatched.begin_map(); file != unmatched.end_map(); ++file)
    {
      const auto& path = file->first;
      if (!listed.insert(path).second)
        continue;
      const auto episode = ParseLocalEpisode(path, folder->first);
      if (episode)
      {
        if (episode->series.empty())
          continue; // Still available through Media folders → Unmatched files.
        const auto key = StringUtils::ToLower(episode->series);
        if (!unmatchedShow)
        {
          if ((!localGrid && !search) ||
              (search && StringUtils::FindWords(key.c_str(), query.c_str()) == std::string::npos))
            continue;
          auto& card = unmatchedGroups[key];
          if (!card)
          {
            card = std::make_shared<CFileItem>("appliance://local-show/" + CURL::Encode(key), true);
            card->SetLabel(episode->series);
            card->SetProperty("ApplianceCatalogType", "tv");
            card->SetProperty("ApplianceDownloaded", true);
            card->SetProperty("ApplianceUnmatchedShow", key);
            grid.Add(card);
          }
          if (byAdded && file->second.isString())
            updateDate(*card, file->second.asString());
          if (byWatched && database.IsOpen())
            updateDate(*card, database.GetLastPlayed(path).GetAsDBDateTime());
          continue;
        }
        if (key != m_catalogShow["unmatched"].asString())
          continue;
      }
      else if (unmatchedShow)
        continue;
      std::string label = URIUtils::GetFileName(path);
      URIUtils::RemoveExtension(label);
      if (search && StringUtils::FindWords(label.c_str(), query.c_str()) == std::string::npos)
        continue;
      auto item = std::make_shared<CFileItem>(path, false);
      item->SetLabel(label);
      item->SetProperty("ApplianceDownloaded", true);
      item->SetProperty("ApplianceMediaFolder", folder->first);
      if (byAdded && file->second.isString())
        updateDate(*item, file->second.asString());
      auto* tag = item->GetVideoInfoTag();
      tag->SetTitle(label);
      tag->m_strFileNameAndPath = path;
      if (episode)
      {
        item->SetProperty("ApplianceEpisodeCard", true);
        tag->m_iSeason = episode->season;
        tag->m_iEpisode = episode->episode;
      }
      unmatchedByDirectory[URIUtils::GetDirectory(path)].Add(item);
      if (search || unmatchedShow || localGrid)
        grid.Add(item);
    }
  }
  if (database.IsOpen())
  {
    for (auto& [directory, files] : unmatchedByDirectory)
    {
      database.GetPlayCounts(directory, files);
      for (const auto& file : files)
      {
        const auto progress = GetWatchProgress(*file->GetVideoInfoTag());
        SetWatchProperties(*file, progress);
        if (localGrid && byWatched)
          updateDate(*file, database.GetLastPlayed(file->GetPath()).GetAsDBDateTime());
        if (showWatched && progress.watched)
          activity.emplace_back(database.GetLastPlayed(file->GetPath()), file);
      }
    }
  }
  if (showWatching || showWatched)
  {
    std::sort(activity.begin(), activity.end(), [](const auto& a, const auto& b)
              {
                if (a.first != b.first)
                  return a.first > b.first;
                return a.second->GetPath() < b.second->GetPath();
              });
    // Defer artwork and index lookups until the newest cards are known.
    for (const auto& [time, card] : activity)
    {
      if (home && grid.Size() > m_shelfCapacity)
        break;
      if (!card->HasProperty("ApplianceDownloaded") && SeriesFavoriteId(card->GetPath()) <= 0)
        decorateMovie(*card, HasDownloadedCopy(GetTitle(*card)));
      grid.Add(card);
    }
  }

  if (savedGrid)
  {
    CFileItemList saved;
    CServiceBroker::GetFavouritesService().GetAll(saved);
    // Kodi appends favourites without timestamps. Visit newest first before grouping shows.
    if (byAdded)
      std::reverse(saved.begin(), saved.end());
    std::map<int, CFileItemPtr> savedShows;
    for (const auto& entry : saved)
    {
      const CFavouritesURL url(entry->GetPath());
      int id = SeriesFavoriteId(url.GetTarget());
      CFileItemPtr card;
      std::string episodeKey;
      if (id > 0)
        card = SeriesFavorite(id, entry->GetLabel(), entry->GetArt("thumb"));
      else if (url.GetAction() == CFavouritesURL::Action::PLAY_MEDIA)
      {
        CFileItem target(url.GetTarget(), false);
        if (target.IsVideoDb())
          target.LoadDetails();
        const auto title = GetTitle(target);
        const auto found = m_libraryTitles.find(title.key);
        if (found == m_libraryTitles.end())
          continue;
        if (title.episode.empty())
        {
          auto movie = std::make_shared<CFileItem>(*found->second);
          if (byWatched && movie->GetVideoInfoTag()->m_lastPlayed.IsValid())
            updateDate(*movie, movie->GetVideoInfoTag()->m_lastPlayed.GetAsDBDateTime());
          movie->SetLabel(entry->GetLabel());
          movie->SetArt("thumb", entry->GetArt("thumb"));
          movie->SetProperty("ApplianceDownloaded", HasDownloadedCopy(title));
          grid.Add(movie);
          continue;
        }
        // Older profiles and remote clients can save individual episodes.
        // Preserve their targets for Unsave and a single episode's shortcut.
        card = seriesCard(*found->second);
        if (card)
        {
          id = SeriesFavoriteId(card->GetPath());
          episodeKey = title.key;
        }
      }
      if (!card)
        continue;
      auto& show = savedShows[id];
      if (!show)
      {
        show = std::make_shared<CFileItem>(*card);
        show->SetProperty("ApplianceCatalogType", "tv");
        if (byWatched)
        {
          auto path = show->GetPath();
          URIUtils::RemoveSlashAtEnd(path);
          const auto progress = m_catalogProgress.find(path);
          if (progress != m_catalogProgress.end() && progress->second.activity.IsValid())
            updateDate(*show, progress->second.activity.GetAsDBDateTime());
        }
        if (!episodeKey.empty())
          show->SetProperty("ApplianceContinueEpisode", episodeKey);
        grid.Add(show);
      }
      else
        show->ClearProperty("ApplianceContinueEpisode");
      auto targets = show->GetProperty("ApplianceSavedTargets");
      targets.push_back(url.GetTarget());
      show->SetProperty("ApplianceSavedTargets", targets);
    }
  }

  const bool episodes = m_catalogSeason.isObject();
  const auto* feed = FindFeed(m_titleView);
  if (unmatchedShow)
    grid.Sort(SortByEpisodeNumber, SortOrderAscending);
  else if (localShow)
  {
    const int showId = m_catalogShow["localShowId"].asInteger();
    const int catalogId = m_catalogShow["id"].asInteger();
    const bool downloadedOnly = m_catalogShow["downloadedOnly"].asBoolean();
    const int season = episodes ? m_catalogSeason["season_number"].asInteger(-1) : -1;
    CFileItemList copies;
    if (database.IsOpen())
      database.GetEpisodesNav("videodb://tvshows/titles/-1/-1/", copies, -1, -1, -1, -1, showId);
    copies.Sort(SortByEpisodeNumber, SortOrderAscending);
    std::map<int, CFileItemPtr> seasonCards;
    for (const auto& copy : copies)
    {
      const auto title = GetTitle(*copy);
      if (title.episode.empty())
        continue;
      const bool downloaded = HasDownloadedCopy(title);
      const auto* tag = copy->GetVideoInfoTag();
      if ((downloadedOnly && !downloaded) || (episodes && season != tag->m_iSeason))
        continue;
      auto& card = seasonCards[tag->m_iSeason];
      if (!card)
      {
        const int seasonId = database.GetSeasonId(showId, tag->m_iSeason);
        const auto poster = seasonId >= 0 ? database.GetArtForItem(seasonId, MediaTypeSeason, "poster")
                                          : std::string{};
        card = SeasonCard(catalogId, tag->m_iSeason, SeasonLabel(tag->m_iSeason),
                          poster.empty() ? database.GetArtForItem(showId, MediaTypeTvShow, "poster")
                                         : poster);
      }
      if (!episodes)
        continue;
      copy->SetLabel(StringUtils::Format("S{:02}E{:02}  {}", tag->m_iSeason, tag->m_iEpisode,
                                        tag->m_strTitle));
      copy->SetProperty("ApplianceDownloaded", downloaded);
      std::map<std::string, std::string> art;
      if (database.GetArtForItem(tag->m_iDbId, tag->m_type, art))
        copy->SetArt(art);
      copy->SetArt("poster", card->GetArt("thumb"));
      copy->SetProperty("ApplianceEpisodeCard", true);
      SetWatchProperties(*copy, GetWatchProgress(*tag));
      grid.Add(copy);
    }
    if (!episodes)
    {
      for (const auto& [number, card] : seasonCards)
        grid.Add(card);
    }
  }
  else if (recommended)
    AddCatalogCards(m_recommendations.Feed()["results"], grid, m_gridKeys, m_titleView, false);
  else if (browsing || m_titleView == SEARCH || feed)
  {
    const CVariant& rows = episodes ? m_catalogSeason["episodes"] :
        browsing ? m_catalogShow["seasons"] : m_catalogGrid["results"];
    AddCatalogCards(rows, grid, m_gridKeys, m_titleView, browsing);
  }
  if (unmatchedShow && !grid.IsEmpty())
  {
    CFileItem target(*grid.Get(0));
    target.SetProperty("ApplianceUnmatchedShow", m_catalogShow["unmatched"]);
    m_trailer.Bind(*this, &target);
  }
  else
  {
    const int season = episodes ? m_catalogSeason["season_number"].asInteger(-1) : -1;
    m_trailer.Bind(*this, episodes && season < 0 ? nullptr : m_browseFavorite.get(), season);
  }
  SetProperty("ApplianceBrowseSort", sortSetting && !grid.IsEmpty());
  if (home)
  {
    SetProperty("ApplianceParent", std::string{});
    SetProperty("ApplianceSection", std::string{});
    BindShelf(CONTINUE_WATCHING, grid);
    BindCatalogShelf(RECOMMENDED_MOVIES);
    BindCatalogShelf(RECOMMENDED_SHOWS);
    for (const auto& entry : FEEDS)
      BindCatalogShelf(entry.control);
    const int focus = GetFocusedControlID();
    if ((m_shelves.count(focus) && m_shelves.at(focus).IsEmpty()) || m_waitingForContent)
      RestoreBrowseFocus();
    return;
  }
  // Saved insertion order and Watched activity order are already newest first.
  if (sortSetting && !(savedGrid && byAdded) && !(showWatched && byWatched))
  {
    grid.Sort(SortByLabel, SortOrderAscending, SortAttributeIgnoreFolders);
    if (byAdded || byWatched)
    {
      // Stable sort keeps equal or unknown dates alphabetical.
      std::stable_sort(grid.begin(), grid.end(),
                       [](const CFileItemPtr& a, const CFileItemPtr& b)
                       {
                         return a->GetProperty("ApplianceSortDate").asString() >
                                b->GetProperty("ApplianceSortDate").asString();
                       });
    }
  }
  const int heading = m_titleView == FAVORITES ? 42110 : feed ? feed->label :
                      m_titleView == CONTINUE_WATCHING ? 42025 :
                      m_titleView == LOCAL_MEDIA ? 42160 : m_titleView == WATCHED ? 16102 :
                      m_titleView == RECOMMENDED_MOVIES ? 42259 :
                      m_titleView == RECOMMENDED_SHOWS ? 42261 : 283;
  const auto& destination = g_localizeStrings.Get(m_titleView ? heading : 10000);
  std::string parent;
  if (episodes)
    parent = m_catalogShow["name"].asString();
  else if (browsing)
    parent = destination;
  else if (expanded)
    parent = g_localizeStrings.Get(10000);
  SetProperty("ApplianceParent", parent);
  auto section = browsing ? m_catalogShow["name"].asString() : destination;
  if (episodes)
    section = SeasonLabel(m_catalogSeason["season_number"].asInteger());
  else if (search)
    section = m_search.empty() ? g_localizeStrings.Get(137) : "“" + m_search + "”";
  if (!grid.IsEmpty() && m_catalogError)
    section += " · " + g_localizeStrings.Get(m_catalogError);
  SetProperty("ApplianceSection", section);
  BindCards(TITLE_LIST, m_titles, grid, m_restoreCard);
  m_restoreCard.clear();
  PrefetchGrid(false);
  const int empty = m_catalogRequest ? 42062 : m_catalogError ? m_catalogError :
                    m_titleView == FAVORITES ? 42111 :
                    m_titleView == CONTINUE_WATCHING ? 42029 : 42028;
  SetProperty("ApplianceEmpty", grid.IsEmpty() ? g_localizeStrings.Get(empty) : std::string{});
  const int focus = GetFocusedControlID();
  if ((m_titles.IsEmpty() && (focus == TITLE_LIST || focus == SORT_COLLECTION)) ||
      (m_waitingForContent && !m_titles.IsEmpty()))
    RestoreBrowseFocus();
}

void CGUIWindowHome::BindShelf(int control, const CFileItemList& cards)
{
  CFileItemList preview;
  const bool overflow = cards.Size() > m_shelfCapacity;
  const int count = std::min(m_shelfCapacity, cards.Size());
  for (int i = 0; i < count; ++i)
    preview.Add(cards.Get(i));
  // The separate grid button leaves the last poster selected for the return trip.
  const auto id = std::to_string(control);
  std::string art;
  if (overflow)
  {
    const auto next = cards.Get(count);
    art = next->HasArt("poster") ? next->GetArt("poster") : next->GetArt("thumb");
  }
  SetProperty("ApplianceMoreArt" + id, art);
  SetProperty("ApplianceMore" + id, overflow);
  BindCards(control, m_shelves[control], preview);
  if (!overflow && GetFocusedControlID() == MORE_BUTTON_BASE + control)
    SET_CONTROL_FOCUS(control, 0);
}

void CGUIWindowHome::BindCatalogShelf(int control)
{
  CFileItemList cards;
  std::set<std::string> keys;
  const auto it = m_feeds.find(control);
  if (IsRecommendation(control) && !GetProperty("ApplianceLocalOnly").asBoolean())
    AddCatalogCards(m_recommendations.Feed()["results"], cards, keys, control, false);
  else if (it != m_feeds.end())
    AddCatalogCards(it->second["results"], cards, keys, control, false);
  BindShelf(control, cards);
  if ((cards.IsEmpty() && GetFocusedControlID() == control) ||
      (m_waitingForContent && (!cards.IsEmpty() || GetProperty("ApplianceRetryFeeds").asBoolean())))
    RestoreBrowseFocus();
  if (control == TRENDING)
    SetProperty("ApplianceTrendingEmpty", g_localizeStrings.Get(
        m_shelfRequest && m_nextShelf < FEEDS.size() && FEEDS[m_nextShelf].control <= TRENDING
            ? 42062 : m_trendingError ? m_trendingError : 42028));
}

void CGUIWindowHome::AddCatalogCards(const CVariant& rows,
                                     CFileItemList& cards,
                                     std::set<std::string>& searchKeys,
                                     int control,
                                     bool browsing)
{
  const bool episodes = m_catalogSeason.isObject() && browsing;
  const bool preview = !browsing && m_titleView == 0;
  const auto* feed = FindFeed(control);
  const bool generated = !browsing && (feed || IsRecommendation(control));
  const auto cutoff = (CDateTime::GetCurrentDateTime() - CDateTimeSpan(7, 0, 0, 0)).GetAsDBDate();
  std::string episodePoster;
  if (episodes)
  {
    episodePoster = KODI::APPLIANCE::CatalogImage(m_catalogSeason["poster_path"]);
    if (episodePoster.empty())
      episodePoster = KODI::APPLIANCE::CatalogImage(m_catalogShow["poster_path"]);
  }
  for (unsigned int i = 0; rows.isArray() && i < rows.size(); ++i)
  {
    const auto& row = rows[i];
    const int id = row["id"].asInteger();
    const std::string type = episodes ? "episode" : browsing ? "season" :
                             feed && *feed->mediaType ? feed->mediaType : row["media_type"].asString();
    if (!browsing && ((control == RECOMMENDED_MOVIES && type != "movie") ||
                      (control == RECOMMENDED_SHOWS && type != "tv")))
      continue;
    if (generated && type == "movie" &&
        !KODI::APPLIANCE::ReleasedBy(row["release_date"].asString(), cutoff))
      continue;
    if (generated && !KODI::APPLIANCE::IsHomeCatalogTitle(row, control == ANIME))
      continue;
    const auto key = type + ":tmdb:" + std::to_string(id);
    if (id <= 0 || (!browsing && type != "movie" && type != "tv") ||
        !searchKeys.insert(key).second)
      continue;
    const auto name = row[type == "movie" ? "title" : "name"].asString();
    if (name.empty() || name.size() > 255)
      continue;
    using namespace KODI::APPLIANCE;
    const auto art = CatalogImage(row[episodes ? "still_path" : "poster_path"]);
    const int number = row["season_number"].asInteger(-1);
    if (type == "season" && number < 0)
      continue;
    auto item = type == "season"
                    ? SeasonCard(m_catalogShow["id"].asInteger(), number, name, art)
                    : std::make_shared<CFileItem>("appliance://catalog/" + key, false);
    item->SetLabel(episodes ? StringUtils::Format("{}. {}", row["episode_number"].asInteger(), name)
                            : name);
    item->SetArt("thumb", art);
    if (episodes)
    {
      item->SetProperty("ApplianceEpisodeCard", true);
      if (!episodePoster.empty())
        item->SetArt("poster", episodePoster);
    }
    item->SetProperty("ApplianceCatalogType", type);
    item->SetProperty("ApplianceCatalogRow", row);
    if (type == "movie" || episodes)
    {
      const auto marker = episodes ? StringUtils::Format("s{:02}e{:02}", row["season_number"].asInteger(),
                                                          row["episode_number"].asInteger()) : "";
      item->SetProperty("ApplianceDownloaded", KODI::APPLIANCE::HasDownloadedCopy({{}, key, marker}));
    }
    cards.Add(item);
    if (preview && cards.Size() > m_shelfCapacity)
      break;
  }
}

void CGUIWindowHome::CancelCatalog()
{
  m_emptyPages = 0;
  if (m_catalogRequest)
  {
    *m_catalogRequest = true;
    m_catalogRequest.reset();
  }
}

void CGUIWindowHome::RequestCatalog(CatalogRequest request,
                                    const std::string& route,
                                    int showId,
                                    int season)
{
  m_recommendations.Cancel();
  auto& active = request == CatalogRequest::Shelf ? m_shelfRequest : m_catalogRequest;
  if (active)
    *active = true;
  if (showId == 0 && KODI::APPLIANCE::IsLocalOnly())
    return;
  active = std::make_shared<std::atomic_bool>(false);
  const int profile =
      CServiceBroker::GetSettingsComponent()->GetProfileManager()->GetCurrentProfileId();
  CServiceBroker::GetJobManager()->Submit(
      [request, route, profile, showId, season, cancelled = active]
      {
        auto result = std::make_shared<CatalogResult>();
        result->showId = showId;
        result->season = season;
        if (showId > 0)
          result->response = KODI::APPLIANCE::QuerySeries(showId, season, *cancelled);
        else
          result->response = KODI::APPLIANCE::QueryCatalog(
              route, *cancelled, result->configured, request == CatalogRequest::Shelf);
        if (*cancelled)
          return;
        result->cancelled = cancelled;
        CGUIMessage message(CATALOG_FINISHED, 0, 0, profile, static_cast<int>(request), result);
        CServiceBroker::GetGUI()->GetWindowManager().SendThreadMessage(message, WINDOW_HOME);
      },
      request == CatalogRequest::Shelf ? CJob::PRIORITY_LOW : CJob::PRIORITY_NORMAL);
}

bool CGUIWindowHome::BrowseLocalShow(int id, int season, bool downloadedOnly)
{
  CVideoDatabase database;
  CFileItemList shows;
  if (database.Open())
    database.GetTvShowsNav("videodb://tvshows/titles/", shows);
  for (const auto& show : shows)
  {
    const auto scope = KODI::APPLIANCE::GetWatchScope(*show);
    if (!scope || scope->showId != id)
      continue;
    m_catalogShow = KODI::APPLIANCE::CachedSeries(id);
    m_catalogShow["id"] = id;
    m_catalogShow["localShowId"] = show->GetVideoInfoTag()->m_iDbId;
    m_catalogShow["name"] = show->GetLabel();
    m_catalogShow["downloadedOnly"] = downloadedOnly;
    if (season >= 0)
    {
      m_seasonCard = StringUtils::Format("appliance://catalog/tv:tmdb:{}/season/{}", id, season);
      m_catalogSeason["season_number"] = season;
    }
    ShowTitles();
    if (!m_titles.IsEmpty())
      SET_CONTROL_FOCUS(TITLE_LIST, 0);
    return true;
  }
  return false;
}

void CGUIWindowHome::BrowseShow(int id, int season, bool downloadedOnly)
{
  CancelCatalog();
  if ((downloadedOnly || KODI::APPLIANCE::IsLocalOnly()) &&
      BrowseLocalShow(id, season, downloadedOnly))
    return;

  m_openSeason = season;
  RequestCatalog(CatalogRequest::Show, {}, id);
}

void CGUIWindowHome::BrowseSeason(int season)
{
  const int id = m_catalogShow["id"].asInteger();
  if (id <= 0 || season < 0)
    return;
  m_seasonCard = StringUtils::Format("appliance://catalog/tv:tmdb:{}/season/{}", id, season);
  if (m_catalogShow.isMember("localShowId"))
  {
    m_catalogSeason["season_number"] = season;
    ShowTitles();
    if (!m_titles.IsEmpty())
      SET_CONTROL_FOCUS(TITLE_LIST, 0);
  }
  else
    RequestCatalog(CatalogRequest::Season, {}, id, season);
}

void CGUIWindowHome::ShowWatchMenu(const CFileItem& item)
{
  using namespace KODI::APPLIANCE;
  const auto scope = GetWatchScope(item);
  const auto title = GetTitle(item);
  const auto favorite = SeriesFavoriteId(item.GetPath()) > 0
                            ? SeriesFavorite(scope->showId, item.GetLabel(), item.GetArt("thumb"))
                            : FavoriteTarget(item);
  const auto& savedTargets = item.GetProperty("ApplianceSavedTargets");
  CContextButtons choices;
  if (favorite)
    choices.Add(1, savedTargets.isArray() ? 42113
                                          : FavoriteActionLabel(*favorite, !title.episode.empty()));
  if (scope)
  {
    choices.Add(2, 16103);
    choices.Add(3, 42180);
  }

  if (choices.empty())
    return;
  const auto choice = CGUIDialogContextMenu::ShowAndGetChoice(choices);
  if (choice == 1 && savedTargets.isArray())
  {
    auto& service = CServiceBroker::GetFavouritesService();
    for (auto it = savedTargets.begin_array(); it != savedTargets.end_array(); ++it)
    {
      CFileItem target(it->asString(), SeriesFavoriteId(it->asString()) > 0);
      if (service.IsFavourited(target, WINDOW_HOME))
        service.AddOrRemove(target, WINDOW_HOME);
    }
  }
  else if (choice == 1)
    CServiceBroker::GetFavouritesService().AddOrRemove(*favorite, WINDOW_HOME);
  else if (choice == 2 || choice == 3)
    ChangeWatched(item, *scope, choice == 2);
}

void CGUIWindowHome::OpenCatalogItem(const CFileItem& item, bool context)
{
  using namespace KODI::APPLIANCE;
  const auto type = item.GetProperty("ApplianceCatalogType").asString();
  const auto& row = item.GetProperty("ApplianceCatalogRow");
  const int seriesId = SeriesFavoriteId(item.GetPath());
  if (item.HasProperty("ApplianceUnmatchedShow"))
  {
    if (context)
      return;
    CancelCatalog();
    m_showCard = item.GetPath();
    m_catalogShow["unmatched"] = item.GetProperty("ApplianceUnmatchedShow");
    m_catalogShow["name"] = item.GetLabel();
    ShowTitles();
    if (!m_titles.IsEmpty())
      SET_CONTROL_FOCUS(TITLE_LIST, 0);
  }
  else if (seriesId > 0)
  {
    if (context)
      ShowWatchMenu(item);
    else if (const auto episode =
                 m_libraryTitles.find(item.GetProperty("ApplianceContinueEpisode").asString());
             episode != m_libraryTitles.end())
    {
      // The dialog pumps GUI messages that can rebuild Home's title map.
      const auto target = episode->second;
      CGUIDialogVideoInfo::ShowFor(*target);
    }
    else
    {
      m_showCard = item.GetPath();
      BrowseShow(seriesId, item.GetProperty("ApplianceContinueSeason").asInteger(-1),
                 item.GetProperty("ApplianceLocalShow").asBoolean());
    }
  }
  else if (type == "season")
  {
    const auto scope = GetWatchScope(item);
    if (context)
      ShowWatchMenu(item);
    else if (m_catalogShow.isObject() && m_catalogShow["id"].asInteger() == scope->showId)
      BrowseSeason(scope->season);
    else
    {
      m_showCard = item.GetPath();
      BrowseShow(scope->showId, scope->season);
    }
  }
  else
  {
    CFileItemPtr target;
    if (type == "episode")
    {
      auto details = row;
      details["season_poster_path"] = m_catalogSeason["poster_path"];
      target = SaveCatalogTitle(details, m_catalogShow);
    }
    else if (type == "movie")
    {
      const auto found = m_libraryTitles.find("movie:tmdb:" + row["id"].asString());
      if (found != m_libraryTitles.end())
      {
        target = std::make_shared<CFileItem>(*found->second);
        if (!target->HasArt("poster"))
          target->SetArt("poster", item.GetArt("thumb"));
      }
      else
        RequestCatalog(context ? CatalogRequest::MovieMenu : CatalogRequest::Movie,
                       StringUtils::Format("/movie/{}", row["id"].asInteger()));
    }
    else if (type.empty())
      target = std::make_shared<CFileItem>(item);
    if (!target)
      return;
    if (context)
      ShowWatchMenu(*target);
    else
      CGUIDialogVideoInfo::ShowFor(*target);
  }
}

void CGUIWindowHome::OpenScreensaverSettings()
{
  const auto settings = CServiceBroker::GetSettingsComponent()->GetSettings();
  const auto durationSetting = std::static_pointer_cast<CSettingInt>(
      settings->GetSetting(KODI::APPLIANCE::Slideshow::DURATION_SETTING));
  if (!durationSetting)
    return;

  const TranslatableIntegerSettingOptions delays{{42231, 1}, {42232, 5}, {42233, 15}, {13170, 0}};
  const auto& durations = durationSetting->GetTranslatableOptions();
  const auto& durationLabel = g_localizeStrings.Get(durationSetting->GetLabel());
  const auto timeItem = [](const std::string& name, int value,
                           const TranslatableIntegerSettingOptions& choices) {
    auto item = std::make_shared<CFileItem>(name);
    const auto choice = std::find_if(choices.begin(), choices.end(),
                                     [value](const auto& option) { return option.value == value; });
    // Existing Kodi profiles can have an idle delay outside the appliance presets.
    const auto label = choice == choices.end() ? StringUtils::Format("{} minutes", value)
                                               : g_localizeStrings.Get(choice->label);
    item->SetProperty("ApplianceValue", label);
    return item;
  };
  int selected = 0;
  auto* dialog = CServiceBroker::GetGUI()->GetWindowManager().GetWindow<CGUIDialogSelect>(
      WINDOW_DIALOG_SELECT);
  while (!g_application.IsStopping())
  {
    dialog->Reset();
    dialog->SetHeading(CVariant{"Screensaver"});
    CFileItemList items;
    m_shareToggle = std::make_shared<CFileItem>("Enable Slideshow Folder");
    UpdateShareToggle(*m_shareToggle);
    items.Add(m_shareToggle);
    const int delay = settings->GetInt(CSettings::SETTING_SCREENSAVER_TIME);
    const int duration = durationSetting->GetValue();
    items.Add(timeItem("On After", delay, delays));
    items.Add(timeItem(durationLabel, duration, durations));
    items.Add(std::make_shared<CFileItem>("Preview"));
    dialog->SetItems(items);
    dialog->SetInitialFocus(selected);
    dialog->Open();
    const bool enabled = m_shareToggle->GetProperty("ApplianceToggle").asString() == "on";
    m_shareToggle.reset();
    if (!dialog->IsConfirmed())
      return;
    selected = dialog->GetSelectedItem();
    if (selected == 1 || selected == 2)
    {
      const auto* id = selected == 1 ? CSettings::SETTING_SCREENSAVER_TIME
                                     : KODI::APPLIANCE::Slideshow::DURATION_SETTING;
      const auto& choices = selected == 1 ? delays : durations;
      const int previous = selected == 1 ? delay : duration;
      dialog->Reset();
      dialog->SetHeading(CVariant{selected == 1 ? "On After" : durationLabel});
      for (const auto& option : choices)
      {
        const int index = dialog->Add(g_localizeStrings.Get(option.label));
        if (option.value == previous)
          dialog->SetSelected(index);
      }
      dialog->Open();
      if (dialog->IsConfirmed() &&
          (!settings->SetInt(id, choices.at(dialog->GetSelectedItem()).value) || !settings->Save()))
      {
        settings->SetInt(id, previous);
        CGUIDialogOK::ShowAndGetInput(CVariant{"Screensaver"}, CVariant{42032});
      }
      continue;
    }
    if (selected == 3)
    {
      CBuiltins::GetInstance().Execute("ActivateScreensaver");
      continue;
    }

    const auto* connection = CServiceBroker::GetNetwork().GetFirstConnectedInterface();
    const auto address = connection ? connection->GetCurrentIPAddress() : std::string{};
    if (!enabled && address.empty())
    {
      CGUIDialogOK::ShowAndGetInput(
          CVariant{"Screensaver"}, CVariant{"Connect to the network before sharing photos."});
      continue;
    }

    // Never interpolate network or user input into these commands.
    if (std::system(enabled ? "/usr/bin/systemctl stop appliance-slideshow.service"
                            : "/usr/bin/systemctl start appliance-slideshow.service") != 0 ||
        SlideshowShared() == enabled)
    {
      CGUIDialogOK::ShowAndGetInput(CVariant{"Screensaver"},
                                    CVariant{"Could not change Slideshow folder sharing."});
      continue;
    }
    if (!enabled)
    {
      std::string heading = "Slideshow Folder";
      std::error_code error;
      const auto space = std::filesystem::space(KODI::APPLIANCE::SLIDESHOW_FOLDER, error);
      if (!error)
        heading += StringUtils::Format("  ·  {} free of {}",
                                       StringUtils::FormatFileSize(space.available),
                                       StringUtils::FormatFileSize(space.capacity));
      CGUIDialogOK::ShowAndGetInput(
          CVariant{heading},
          CVariant{StringUtils::Format(
              "In Files on your iPhone or iPad, tap Browse → … → Connect to Server. "
              "Enter smb://{} and connect as Guest. Copy JPEG or PNG files directly into "
              "Slideshow. Photos in subfolders stay hidden from the slideshow. Anyone on "
              "this network can view, edit or delete files for 15 minutes.",
              address)});
    }
  }
}

bool CGUIWindowHome::OpenBackupSettings()
{
  namespace backup = KODI::APPLIANCE::BACKUP;
  auto* dialog = CServiceBroker::GetGUI()->GetWindowManager().GetWindow<CGUIDialogSelect>(
      WINDOW_DIALOG_SELECT);
  int selected = 0;
  while (IsActive() && !g_application.IsStopping())
  {
    const auto folder = backup::Folder();
    dialog->Reset();
    dialog->SetHeading(CVariant{"Backup"});
    const int browse = dialog->Add(folder.empty() ? "Backup Folder" : "Backup Folder    " + folder);
    const int save = dialog->Add("Backup");
    const int restore = dialog->Add("Restore");
    const int clear = folder.empty() ? -1 : dialog->Add("Remove Backup Folder");
    dialog->SetInitialFocus(selected);
    dialog->Open();
    if (!dialog->IsConfirmed())
      break;
    selected = dialog->GetSelectedItem();
    if (selected == browse)
    {
      const auto path = BrowseApplianceFolder("Designate Backup Folder");
      if (!path || !CGUIDialogYesNo::ShowAndGetInput(
                       CVariant{"Backup Folder"},
                       CVariant{"Use this private folder? Unencrypted backups contain your TorBox "
                                "key, passwords, watch history and Slideshow files. Coldi keeps "
                                "five backups and runs at 2:30 AM if you played media in the past "
                                "24 hours."}))
        continue;
      if (!backup::SetFolder(*path))
        CGUIDialogOK::ShowAndGetInput(CVariant{"Backup Folder"},
                                      CVariant{"Could not save this folder. Choose a private "
                                               "local, SMB or NFS folder separate from media folders."});
    }
    else if (selected == clear)
    {
      if (CGUIDialogYesNo::ShowAndGetInput(
              CVariant{"Remove Backup Folder"},
              CVariant{"Stop automatic backups? Existing backups will stay in the folder."}))
      {
        if (backup::SetFolder({}))
          selected = browse;
        else
          CGUIDialogOK::ShowAndGetInput(CVariant{"Backup Folder"}, CVariant{42032});
      }
    }
    else if (folder.empty())
    {
      CGUIDialogOK::ShowAndGetInput(CVariant{"Backup"}, CVariant{"Choose a backup folder first."});
      selected = browse;
    }
    else if (m_importing || CVideoLibraryQueue::GetInstance().IsScanningLibrary())
      CGUIDialogOK::ShowAndGetInput(CVariant{"Backup"},
                                    CVariant{"Wait for the media scan to finish and try again."});
    else if (selected == save)
    {
      const auto message = backup::BackupNow()
                               ? "Backup complete."
                               : "Backup failed. Check folder access and available space.";
      CGUIDialogOK::ShowAndGetInput(CVariant{"Backup"}, CVariant{message});
    }
    else if (selected == restore && SlideshowShared())
      CGUIDialogOK::ShowAndGetInput(
          CVariant{"Restore"},
          CVariant{"Turn off Slideshow folder sharing before restoring a backup."});
    else if (selected == restore && ChooseBackupToRestore(*dialog))
      return true;
  }
  return false;
}

void CGUIWindowHome::OpenApplianceSettings()
{
  auto& windows = CServiceBroker::GetGUI()->GetWindowManager();
  auto* dialog = windows.GetWindow<CGUIDialogSelect>(WINDOW_DIALOG_SELECT);
  int selected = 0;
  while (IsActive() && !g_application.IsStopping())
  {
    dialog->Reset();
    const auto version = KODI::APPLIANCE::UPDATE::InstalledVersion();
    dialog->SetHeading(version.empty() ? CVariant{5} : CVariant{"Settings · " + version});
    const int playback = dialog->Add(g_localizeStrings.Get(42000));
    const int recommendations = dialog->Add("Recommendations");
    const int folders = dialog->Add(g_localizeStrings.Get(42026));
    const int account = dialog->Add(g_localizeStrings.Get(42033));
    const int remote = dialog->Add(g_localizeStrings.Get(42073));
    const int screensaver = dialog->Add("Screensaver");
    const auto guiLimit = CServiceBroker::GetSettingsComponent()->GetSettings()->GetSetting(GUI_LIMIT);
    const int resolution = guiLimit && guiLimit->IsVisible() ? dialog->Add("GUI Resolution") : -1;
    const int network =
        KODI::APPLIANCE::NETWORK::Available() ? dialog->Add(g_localizeStrings.Get(42039)) : -1;
    const int backup = dialog->Add("Backup");
    const int updates = KODI::APPLIANCE::UPDATE::Enabled() ? dialog->Add("System Updates") : -1;
    const int power = dialog->Add(g_localizeStrings.Get(33060));
    dialog->SetInitialFocus(selected);
    SetProperty("ApplianceSettingsRoot", true);
    dialog->Open();
    SetProperty("ApplianceSettingsRoot", false);
    if (!dialog->IsConfirmed())
      return;

    selected = dialog->GetSelectedItem();
    if (selected == playback)
      EditPlaybackPreferences(*dialog);
    else if (selected == recommendations)
    {
      const auto settings = CServiceBroker::GetSettingsComponent()->GetSettings();
      while (!g_application.IsStopping())
      {
        dialog->Reset();
        dialog->SetHeading(CVariant{"Recommendations"});
        const bool enabled = settings->GetBool(EXCLUDE_FAMILY);
        CFileItem toggle(g_localizeStrings.Get(42266));
        toggle.SetProperty("ApplianceToggle", enabled ? "on" : "off");
        dialog->Add(toggle);
        dialog->Open();
        if (!dialog->IsConfirmed())
          break;
        if (!settings->SetBool(EXCLUDE_FAMILY, !enabled) || !settings->Save())
        {
          settings->SetBool(EXCLUDE_FAMILY, enabled);
          CGUIDialogOK::ShowAndGetInput(CVariant{42266}, CVariant{42032});
          continue;
        }
        m_recommendations.Cancel();
        ShowTitles();
      }
    }
    else if (selected == folders)
    {
      if (OpenMediaFolders())
        return;
    }
    else if (selected == account)
    {
      if (KODI::APPLIANCE::ConfigureTorBox(true))
      {
        ShowHomeFeed();
        return;
      }
    }
    else if (selected == remote)
      OpenRemoteSettings();
    else if (selected == screensaver)
      OpenScreensaverSettings();
    else if (selected == resolution)
    {
      if (ChooseGuiResolution(*dialog))
        return;
    }
    else if (selected == network)
      KODI::APPLIANCE::NETWORK::Open();
    else if (selected == backup)
    {
      if (OpenBackupSettings())
        return;
    }
    else if (selected == updates)
    {
      if (auto* update = windows.GetWindow<CGUIDialogApplianceUpdate>(WINDOW_DIALOG_APPLIANCE_UPDATE))
        update->Open();
    }
    else if (selected == power)
      windows.ActivateWindow(WINDOW_DIALOG_BUTTON_MENU);
  }
}

// A completed file action returns to Home. Cancel goes up just one level.
bool CGUIWindowHome::OpenMediaFolders()
{
  if (m_importing || CVideoLibraryQueue::GetInstance().IsScanningLibrary())
    return false;

  auto* dialog = CServiceBroker::GetGUI()->GetWindowManager().GetWindow<CGUIDialogSelect>(
      WINDOW_DIALOG_SELECT);
  const auto folders = KODI::APPLIANCE::MediaFolders();
  std::vector<std::string> paths;
  for (auto it = folders.begin_map(); it != folders.end_map(); ++it)
    paths.push_back(it->first);

  int index = 0;
  while (IsActive() && !g_application.IsStopping())
  {
    dialog->Reset();
    dialog->SetHeading(CVariant{42026});
    dialog->Add(g_localizeStrings.Get(42027));
    for (const auto& path : paths)
      dialog->Add(path);
    dialog->SetInitialFocus(index);
    dialog->Open();
    if (!dialog->IsConfirmed())
      return false;

    index = dialog->GetSelectedItem();
    if (index == 0)
    {
      const auto folder = BrowseApplianceFolder("Designate Media Folder");
      if (!folder)
        continue;
      const auto backup = KODI::APPLIANCE::BACKUP::Folder();
      if (XFILE::READ_ONLY_MEDIA::Overlap(*folder, "special://masterprofile/") ||
          XFILE::READ_ONLY_MEDIA::Overlap(*folder, KODI::APPLIANCE::SLIDESHOW_FOLDER) ||
          (!backup.empty() && XFILE::READ_ONLY_MEDIA::Overlap(*folder, backup)))
      {
        CGUIDialogOK::ShowAndGetInput(
            CVariant{42026}, CVariant{"Choose a read-only media folder separate from the "
                                      "profile, slideshow and backup folders."});
        continue;
      }
      ScanMediaFolder(*folder);
      return true;
    }

    const auto& folder = paths.at(index - 1);
    const auto& unmatched = folders[folder]["unmatched"];
    int action = 0;
    while (IsActive() && !g_application.IsStopping())
    {
      dialog->Reset();
      dialog->SetHeading(CVariant{folder});
      dialog->Add(g_localizeStrings.Get(42064));
      dialog->Add(g_localizeStrings.Get(42065));
      if (!unmatched.empty())
        dialog->Add(g_localizeStrings.Get(42066));
      dialog->SetInitialFocus(action);
      dialog->Open();
      if (!dialog->IsConfirmed())
        break;
      action = dialog->GetSelectedItem();
      if (action == 0)
      {
        ScanMediaFolder(folder);
        return true;
      }
      if (action == 1)
      {
        if (!CGUIDialogYesNo::ShowAndGetInput(CVariant{42065}, CVariant{folder}))
          continue;
        if (KODI::APPLIANCE::RemoveMediaFolder(folder))
          ShowTitles();
        else
          CGUIDialogOK::ShowAndGetInput(CVariant{42026}, CVariant{42032});
        return true;
      }
      if (BrowseUnmatched(folder, unmatched))
        return true;
    }
  }
  return false;
}

bool CGUIWindowHome::BrowseUnmatched(const std::string& folder, const CVariant& unmatched)
{
  auto* dialog = CServiceBroker::GetGUI()->GetWindowManager().GetWindow<CGUIDialogSelect>(
      WINDOW_DIALOG_SELECT);
  std::vector<std::string> paths;
  for (auto it = unmatched.begin_map(); it != unmatched.end_map(); ++it)
    paths.push_back(it->first);
  int index = 0;
  while (IsActive() && !g_application.IsStopping())
  {
    dialog->Reset();
    dialog->SetHeading(CVariant{42066});
    for (const auto& path : paths)
      dialog->Add(URIUtils::GetFileName(path));
    dialog->SetInitialFocus(index);
    dialog->Open();
    if (!dialog->IsConfirmed())
      return false;

    index = dialog->GetSelectedItem();
    const auto& path = paths.at(index);
    int action = 0;
    while (IsActive() && !g_application.IsStopping())
    {
      dialog->Reset();
      dialog->SetHeading(CVariant{URIUtils::GetFileName(path)});
      dialog->Add(g_localizeStrings.Get(208));
      dialog->Add(g_localizeStrings.Get(42067));
      dialog->SetInitialFocus(action);
      dialog->Open();
      if (!dialog->IsConfirmed())
        break;
      action = dialog->GetSelectedItem();
      if (action == 0)
      {
        VIDEO_UTILS::PlayItem(std::make_shared<CFileItem>(path, false), "");
        return true;
      }
      if (MatchFile(folder, path))
        return true;
    }
  }
  return false;
}

namespace
{
class MatchRequest : public IRunnable
{
public:
  explicit MatchRequest(std::string route) : m_route(std::move(route)) {}
  void Run() override
  {
    bool configured;
    response = KODI::APPLIANCE::QueryCatalog(m_route, m_cancelled, configured);
  }
  void Cancel() override { m_cancelled = true; }

  CVariant response;

private:
  std::string m_route;
  std::atomic_bool m_cancelled{false};
};

KODI::APPLIANCE::Title ChooseLibraryTitle(CGUIDialogSelect* dialog)
{
  CVideoDatabase database;
  if (!database.Open())
    return {};
  CFileItemList movies;
  CFileItemList episodes;
  database.GetMoviesNav("videodb://movies/titles/", movies);
  database.GetEpisodesNav("videodb://tvshows/titles/-1/-1/", episodes);
  std::vector<KODI::APPLIANCE::Title> titles;
  dialog->Reset();
  dialog->SetHeading(CVariant{42067});
  for (const auto* items : {&movies, &episodes})
  {
    for (const auto& item : *items)
    {
      const auto title = KODI::APPLIANCE::GetTitle(*item);
      if (title.key.empty())
        continue;
      const auto* tag = item->GetVideoInfoTag();
      dialog->Add(title.episode.empty() ? item->GetLabel()
                                        : StringUtils::Format("{} · {} · {}", tag->m_strShowTitle,
                                                              title.episode, item->GetLabel()));
      titles.push_back(title);
    }
  }
  if (titles.empty())
  {
    CGUIDialogOK::ShowAndGetInput(CVariant{42067}, CVariant{42068});
    return {};
  }
  dialog->Open();
  if (!dialog->IsConfirmed())
    return {};
  return titles.at(dialog->GetSelectedItem());
}

KODI::APPLIANCE::Title ChooseMatch(CGUIDialogSelect* dialog,
                                   const std::string& folder,
                                   const std::string& path)
{
  using namespace KODI::APPLIANCE;
  const auto episode = ParseLocalEpisode(path, folder);
  if (IsLocalOnly() || (episode && episode->episode <= 0))
    return ChooseLibraryTitle(dialog);

  auto stem = URIUtils::GetFileName(path);
  URIUtils::RemoveExtension(stem);
  auto [query, year] = ParseLocalTitle(episode ? episode->series : stem);
  while (!g_application.IsStopping())
  {
    // A release year is useful for ordering suggestions, but a festival or
    // regional release may have a different year. Let the viewer decide.
    MatchRequest search(std::string(episode ? "/search/tv" : "/search/movie") +
                        "?query=" + CURL::Encode(query));
    if (!query.empty() && !CGUIDialogBusy::Wait(&search, 150, true))
      return {};
    const auto& rows = search.response["results"];
    struct Candidate
    {
      int id;
      std::string label;
      bool sameYear;
      int64_t votes;
    };
    std::vector<Candidate> candidates;
    for (auto it = rows.begin_array(); it != rows.end_array(); ++it)
    {
      const auto id = (*it)["id"].asInteger();
      auto label = (*it)[episode ? "name" : "title"].asString();
      if (id <= 0 || id > 999999999 || label.empty() || label.size() > 255)
        continue;
      const auto date = (*it)[episode ? "first_air_date" : "release_date"].asString();
      const auto released = date.substr(0, 4);
      if (!released.empty())
        label += " (" + released + ")";
      candidates.push_back({static_cast<int>(id), label, !year.empty() && year == released,
                            (*it)["vote_count"].asInteger()});
    }

    dialog->Reset();
    dialog->SetHeading(CVariant{URIUtils::GetFileName(path)});
    std::stable_partition(candidates.begin(), candidates.end(),
                          [](const Candidate& item) { return item.sameYear; });
    for (size_t i = 0; i < std::min<size_t>(8, candidates.size()); ++i)
    {
      const auto& match = candidates[i];
      const bool duplicate = std::any_of(candidates.begin(), candidates.end(),
                                         [&](const Candidate& other)
                                         { return match.id != other.id && match.label == other.label; });
      // Identical titles can have the same release year, including shorts.
      dialog->Add(duplicate ? StringUtils::Format("{} · {} votes · TMDb {}", match.label,
                                                  match.votes, match.id)
                            : match.label);
    }
    const int edit = dialog->Add(g_localizeStrings.Get(42250));
    const int library = dialog->Add(g_localizeStrings.Get(42251));
    if (!query.empty() && !rows.isArray())
      CGUIDialogKaiToast::QueueNotification(g_localizeStrings.Get(42067), g_localizeStrings.Get(42189));
    dialog->Open();
    if (!dialog->IsConfirmed())
      return {};
    const int selected = dialog->GetSelectedItem();
    if (selected == library)
      return ChooseLibraryTitle(dialog);
    if (selected == edit)
    {
      if (!CGUIKeyboardFactory::ShowAndGetInput(query, CVariant{42250}, false))
        return {};
      year.clear();
      continue;
    }

    const int id = candidates.at(selected).id;
    const auto route = episode ? StringUtils::Format("/tv/{}/season/{}/episode/{}", id,
                                                    episode->season, episode->episode)
                               : StringUtils::Format("/movie/{}", id);
    MatchRequest details(route);
    if (!CGUIDialogBusy::Wait(&details, 150, true))
      return {};
    const auto& row = details.response;
    CVariant series;
    if (episode)
    {
      for (auto it = rows.begin_array(); it != rows.end_array(); ++it)
        if ((*it)["id"].asInteger() == id)
          series = *it;
    }
    const bool valid = episode ? series.isObject() &&
                                     row["season_number"].asInteger(-1) == episode->season &&
                                     row["episode_number"].asInteger(-1) == episode->episode
                               : row["id"].asInteger() == id;
    if (valid)
    {
      if (const auto item = SaveCatalogTitle(row, series))
        return GetTitle(*item);
    }
    CGUIDialogOK::ShowAndGetInput(CVariant{42067}, CVariant{42063});
  }
  return {};
}
} // namespace

bool CGUIWindowHome::MatchFile(const std::string& folder,
                               const std::string& path,
                               const CFileItem* previous)
{
  using namespace KODI::APPLIANCE;
  auto* dialog = CServiceBroker::GetGUI()->GetWindowManager().GetWindow<CGUIDialogSelect>(
      WINDOW_DIALOG_SELECT);
  const auto title = ChooseMatch(dialog, folder, path);
  if (title.key.empty())
    return false;
  if (!MatchMediaFile(folder, path, title, previous ? GetTitle(*previous) : Title{}))
  {
    CGUIDialogOK::ShowAndGetInput(CVariant{42067}, CVariant{42032});
    return false;
  }
  ShowTitles();
  if (m_catalogShow.isMember("unmatched") && m_titles.IsEmpty())
  {
    m_catalogShow = {};
    m_restoreCard = m_showCard;
    ShowTitles();
    RestoreBrowseFocus();
  }
  return true;
}

void CGUIWindowHome::ScanMediaFolder(std::string folder)
{
  URIUtils::AddSlashAtEnd(folder);
  folder = CSpecialProtocol::TranslatePath(folder);
  // Protect a newly designated source before enumeration or metadata requests.
  auto folders = KODI::APPLIANCE::MediaFolders();
  folders[folder] = true;
  XFILE::READ_ONLY_MEDIA::SetFolders("special://profile/appliance/", folders);
  StartImport(folder, 0, {});
}

void CGUIWindowHome::RefreshData(int showId, const CFileItem* item)
{
  if (m_importing || CVideoLibraryQueue::GetInstance().IsScanningLibrary())
  {
    CGUIDialogKaiToast::QueueNotification(g_localizeStrings.Get(42184), g_localizeStrings.Get(42030));
    return;
  }

  if (!item)
  {
    if (showId > 0)
      StartImport({}, showId, {});
    return;
  }
  if (item->HasProperty("ApplianceMediaFolder"))
  {
    MatchFile(item->GetProperty("ApplianceMediaFolder").asString(), item->GetPath());
    return;
  }

  const auto title = KODI::APPLIANCE::GetTitle(*item);
  if (title.key.empty() || !title.episode.empty())
    return;
  const auto entry = KODI::APPLIANCE::LoadIndexEntry(title);
  const auto& copies = entry["local"];
  std::vector<std::pair<std::string, std::string>> paths;
  for (auto it = copies.begin_array(); it != copies.end_array(); ++it)
  {
    const auto& owners = (*it)["folders"];
    if (owners.isArray() && !owners.empty() && !(*it)["path"].asString().empty())
      paths.emplace_back(owners[0].asString(), (*it)["path"].asString());
  }
  if (!paths.empty())
  {
    auto* dialog = CServiceBroker::GetGUI()->GetWindowManager().GetWindow<CGUIDialogSelect>(
        WINDOW_DIALOG_SELECT);
    dialog->Reset();
    dialog->SetHeading(CVariant{item->GetLabel()});
    const int firstCopy = KODI::APPLIANCE::IsLocalOnly() ? 0 : 1;
    if (firstCopy)
      dialog->Add(g_localizeStrings.Get(42252));
    for (const auto& copy : paths)
      dialog->Add(g_localizeStrings.Get(42067) + " · " + URIUtils::GetFileName(copy.second));
    dialog->Open();
    if (!dialog->IsConfirmed())
      return;
    if (const int index = dialog->GetSelectedItem(); index >= firstCopy)
    {
      const auto& [folder, path] = paths.at(index - firstCopy);
      MatchFile(folder, path, item);
      return;
    }
  }
  StartImport({}, 0, title.key);
}

void CGUIWindowHome::StartImport(const std::string& folder,
                                 int showId,
                                 const std::string& movieKey)
{
  const bool refresh = folder.empty();
  m_importing = true;
  SetProperty("ApplianceImport", g_localizeStrings.Get(refresh ? 42187 : 42030));
  const int profile =
      CServiceBroker::GetSettingsComponent()->GetProfileManager()->GetCurrentProfileId();
  CServiceBroker::GetJobManager()->Submit(
      [folder, profile, refresh, showId, movieKey,
       root = CSpecialProtocol::TranslatePath("special://profile/appliance/")]()
      {
        using namespace KODI::APPLIANCE;
        auto result = std::make_shared<FolderImport>();
        result->root = root;
        result->refresh = refresh;
        if (refresh && !IsLocalOnly())
        {
          if (showId > 0)
          {
            bool refreshed = false;
            result->show = QuerySeries(showId, -1, std::atomic_bool{false}, &refreshed);
            result->failed = !refreshed;
          }
          else if (!movieKey.empty())
            result->failed = !RefreshCatalogMovie(movieKey, root);
        }
        if (!refresh)
        {
          auto nextUpdate = std::chrono::steady_clock::time_point{};
          const auto progress = [&](int current, int total)
          {
            const auto now = std::chrono::steady_clock::now();
            if (current != 1 && current != total && now < nextUpdate)
              return;
            nextUpdate = now + std::chrono::milliseconds(100);
            CGUIMessage update(IMPORT_PROGRESS, 0, 0, profile, total);
            update.SetStringParam(std::to_string(current));
            CServiceBroker::GetGUI()->GetWindowManager().SendThreadMessage(update, WINDOW_HOME);
          };
          if (auto paths = ImportMediaFolder(folder, root, progress))
            result->paths = std::move(*paths);
          else
          {
            XFILE::READ_ONLY_MEDIA::SetFolders(root, ReadJson(root + "folders.json"));
            result->failed = true;
          }
        }
        CGUIMessage message(IMPORT_FINISHED, 0, 0, profile, 0, result);
        CServiceBroker::GetGUI()->GetWindowManager().SendThreadMessage(message, WINDOW_HOME);
      });
}

void CGUIWindowHome::Announce(ANNOUNCEMENT::AnnouncementFlag flag,
                              const std::string& /*sender*/,
                              const std::string& message,
                              const CVariant& data)
{
  if (!(flag & ANNOUNCEMENT::VideoLibrary) || message == "OnScanStarted" ||
      message == "OnCleanStarted" || (data.isMember("transaction") && data["transaction"].asBoolean()))
    return;

  // Rebind the appliance shelves on the GUI thread after library changes.
  CGUIMessage reload(GUI_MSG_NOTIFY_ALL, GetID(), 0, GUI_MSG_REFRESH_THUMBS);
  CServiceBroker::GetGUI()->GetWindowManager().SendThreadMessage(reload, GetID());
}

bool CGUIWindowHome::OnMessage(CGUIMessage& message)
{
  if (m_trailer.OnMessage(*this, message))
    return true;
  switch ( message.GetMessage() )
  {
  case GUI_MSG_SETFOCUS:
    if (IsRailButton(message.GetControlId()) && !IsRailButton(GetFocusedControlID()) &&
        !m_waitingForContent)
      m_railReturn = GetFocusedControlID();
    break;
  case GUI_MSG_WINDOW_INIT:
    if (const int series = KODI::APPLIANCE::SeriesFavoriteId(message.GetStringParam()); series > 0)
    {
      CGUIWindow::OnMessage(message);
      m_originShelf = 0;
      m_titleView = FAVORITES;
      m_catalogShow = {};
      m_catalogSeason = {};
      BrowseShow(series);
      return true;
    }
    break;
  case FAVORITES_CHANGED:
    if (IsActive() && KODI::APPLIANCE::IsSetupComplete())
      ShowTitles();
    return true;
  case GUI_MSG_CLICKED:
    switch (message.GetSenderId())
    {
      case USE_LOCAL_MEDIA:
      {
        auto settings = CServiceBroker::GetSettingsComponent()->GetSettings();
        if (!settings->SetBool(LOCAL_ONLY, true) || !settings->Save())
        {
          settings->SetBool(LOCAL_ONLY, false);
          CGUIDialogOK::ShowAndGetInput(CVariant{42024}, CVariant{42032});
          return true;
        }
        SetProperty("ApplianceSetupComplete", true);
        OfferRemoteSetup();
        ShowHomeFeed();
        RestoreBrowseFocus();
        return true;
      }
      case TORBOX_ACCOUNT:
        if (KODI::APPLIANCE::ConfigureTorBox())
        {
          SetProperty("ApplianceSetupComplete", true);
          OfferRemoteSetup();
          ShowHomeFeed();
          RestoreBrowseFocus();
        }
        return true;
      case NETWORK_SETTINGS:
        KODI::APPLIANCE::NETWORK::Open();
        return true;
      case RETRY_FEEDS:
        if (!m_shelfRequest && !m_failedFeeds.empty())
        {
          m_nextShelf = 0;
          RequestNextShelf();
        }
        return true;
      case HOME_FEED:
        m_originShelf = 0;
        ShowHomeFeed();
        RestoreBrowseFocus();
        return true;
      case FAVORITES:
      case LOCAL_MEDIA:
      case WATCHED:
        OpenTitleGrid(message.GetSenderId());
        return true;
      case SEARCH:
      {
        std::string query;
        if (!CGUIKeyboardFactory::ShowAndGetInput(query, CVariant{137}, true))
          return true;
        StringUtils::Trim(query);
        m_search = std::move(query);
        OpenTitleGrid(SEARCH);
        return true;
      }
      case PLAY_TRAILER:
        if (!m_trailer.Candidates().empty())
          KODI::APPLIANCE::PlayTrailer(m_trailer.Candidates());
        return true;
      case SAVE_SHOW:
        if (m_browseFavorite)
          CServiceBroker::GetFavouritesService().AddOrRemove(*m_browseFavorite, WINDOW_HOME);
        return true;
      case MARK_WATCHED:
      case RESET_WATCHED:
      {
        const int id = m_catalogShow["id"].asInteger();
        const int season = m_catalogSeason.isObject()
                               ? m_catalogSeason["season_number"].asInteger(-1)
                               : -1;
        if (id > 0 && (!m_catalogSeason.isObject() || season >= 0))
        {
          KODI::APPLIANCE::ChangeWatched(CFileItem{}, {id, season},
                                         message.GetSenderId() == MARK_WATCHED);
        }
        return true;
      }
      case REFRESH_DATA:
        if (GetProperty("ApplianceBrowseRefresh").asBoolean())
          RefreshData(m_catalogShow["id"].asInteger());
        return true;
      case SORT_COLLECTION:
      {
        auto* dialog = CServiceBroker::GetGUI()->GetWindowManager().GetWindow<CGUIDialogSelect>(
            WINDOW_DIALOG_SELECT);
        const auto* id = CollectionSortSetting(m_titleView);
        if (!id || !GetProperty("ApplianceBrowseSort").asBoolean())
          return true;
        const auto setting = CServiceBroker::GetSettingsComponent()->GetSettings()->GetSetting(id);
        if (setting &&
            EditChoice(*dialog, std::static_pointer_cast<CSettingString>(setting)))
        {
          m_titles.Clear();
          ShowTitles();
        }
        return true;
      }
      case APPLIANCE_SETTINGS:
        m_settingsOpen = true;
        UpdateActivePage();
        OpenApplianceSettings();
        m_settingsOpen = false;
        UpdateActivePage();
        return true;
      default:
      {
        const int sender = message.GetSenderId();
        const int shelf = sender - MORE_BUTTON_BASE;
        if (m_shelves.count(shelf) && GetProperty("ApplianceMore" + std::to_string(shelf)).asBoolean())
        {
          OpenTitleGrid(shelf);
          return true;
        }
        if (sender != TITLE_LIST && !m_shelves.count(sender))
          break;
        const int action = message.GetParam1();
        const bool context = action == ACTION_CONTEXT_MENU;
        if (!context && action != ACTION_SELECT_ITEM && action != ACTION_MOUSE_LEFT_CLICK)
          break;
        CGUIMessage selected(GUI_MSG_ITEM_SELECTED, GetID(), sender);
        OnMessage(selected);
        const int index = selected.GetParam1();
        const auto& cards = sender == TITLE_LIST ? m_titles : m_shelves.at(sender);
        if (index >= 0 && index < cards.Size())
        {
          const auto item = cards.Get(index);
          if (sender != TITLE_LIST)
            m_originShelf = sender;
          OpenCatalogItem(*item, context);
        }
        return true;
      }
    }
    break;
  case GUI_MSG_APPLIANCE_REFRESH:
  {
    const auto item = std::static_pointer_cast<CFileItem>(message.GetItem());
    if (item && IsActive())
      RefreshData(0, item.get());
    return true;
  }
  case IMPORT_PROGRESS:
  {
    if (!m_importing || message.GetParam1() !=
                            CServiceBroker::GetSettingsComponent()->GetProfileManager()->GetCurrentProfileId())
      return true;

    const auto& label = g_localizeStrings.Get(42030);
    const int total = message.GetParam2();
    SetProperty("ApplianceImport",
                total ? StringUtils::Format("{}  {} / {}", label, message.GetStringParam(), total)
                      : StringUtils::Format("{}  {} {}", label, g_localizeStrings.Get(20334),
                                            message.GetStringParam()));
    return true;
  }
  case IMPORT_FINISHED:
  {
    m_importing = false;
    SetProperty("ApplianceImport", std::string{});
    if (message.GetParam1() !=
        CServiceBroker::GetSettingsComponent()->GetProfileManager()->GetCurrentProfileId())
      return true;
    const auto result = std::static_pointer_cast<FolderImport>(message.GetItem());
    if (result->failed && !result->refresh)
    {
      SetProperty("ApplianceImport", g_localizeStrings.Get(42031));
      return true;
    }

    if (result->refresh)
    {
      if (result->show["id"].asInteger() > 0 && m_catalogShow.isObject() &&
          result->show["id"] == m_catalogShow["id"] && !m_catalogShow.isMember("localShowId"))
        m_catalogShow = result->show;
      CGUIDialogKaiToast::QueueNotification(
          result->failed ? CGUIDialogKaiToast::Warning : CGUIDialogKaiToast::Info,
          g_localizeStrings.Get(42184), g_localizeStrings.Get(result->failed ? 42189 : 42188));
    }
    // A queued NFO scan will announce the library change. Binding unmatched
    // files first would move selection away from the first indexed title.
    if (result->refresh || result->paths.empty())
      ShowTitles();
    if (result->paths.empty())
      return true;

    CVideoDatabase database;
    ADDON::AddonPtr addon;
    if (!database.Open() ||
        !CServiceBroker::GetAddonMgr().GetAddon("metadata.local", addon, ADDON::OnlyEnabled::CHOICE_YES))
    {
      SetProperty("ApplianceImport", g_localizeStrings.Get(42032));
      return true;
    }
    auto scraper = std::static_pointer_cast<ADDON::CScraper>(addon);
    const std::string movies = result->root + "library/movies/";
    const std::string shows = result->root + "library/shows/";
    if (XFILE::CDirectory::Exists(shows) || XFILE::CDirectory::Create(shows))
    {
      scraper->SetPathSettings(CONTENT_TVSHOWS, "");
      database.SetScraperForPath(shows, scraper, VIDEO::SScanSettings{});
    }
    scraper->SetPathSettings(CONTENT_MOVIES, "");
    database.SetScraperForPath(movies, scraper, VIDEO::SScanSettings{});
    for (const auto& path : result->paths)
    {
      if (!database.GetScraperForPath(path))
        database.SetScraperForPath(path, scraper, VIDEO::SScanSettings{});
      CVideoLibraryQueue::GetInstance().ScanLibrary(path, false, false);
    }
    return true;
  }
  case CATALOG_FINISHED:
  {
    const auto result = std::static_pointer_cast<CatalogResult>(message.GetItem());
    const auto request = static_cast<CatalogRequest>(message.GetParam2());
    auto& active = request == CatalogRequest::Shelf ? m_shelfRequest : m_catalogRequest;
    if (!IsActive() || result->cancelled != active ||
        message.GetParam1() != CServiceBroker::GetSettingsComponent()->GetProfileManager()->GetCurrentProfileId())
      return true;
    active.reset();
    switch (request)
    {
      case CatalogRequest::Shelf:
      {
        const auto& feed = FEEDS[m_nextShelf];
        const int control = feed.control;
        // All shelves use the same credentials. If setup is incomplete,
        // retry the whole set on return to Home or at the next timed retry.
        if (!result->configured)
        {
          m_pendingShelf = {};
          m_failedFeeds.clear();
          m_trendingError = 42086;
          m_feedExpiry = std::chrono::steady_clock::now() + std::chrono::minutes(15);
          if (!m_titleView && !m_catalogShow.isObject())
            BindCatalogShelf(TRENDING);
          return true;
        }
        bool received = true;
        if (m_pendingShelf.isNull())
          m_pendingShelf = std::move(result->response);
        else
          received = AppendPage(m_pendingShelf, result->response);

        const bool valid = received && m_pendingShelf["results"].isArray();
        // Language filtering can leave a sparse first page. Look ahead for
        // real overflow without exhausting an entire filtered feed on Home.
        if (valid && HasNextPage(m_pendingShelf) &&
            m_pendingShelf["page"].asInteger() < 3)
        {
          CFileItemList preview;
          std::set<std::string> keys;
          AddCatalogCards(m_pendingShelf["results"], preview, keys, control, false);
          if (preview.Size() <= m_shelfCapacity)
          {
            RequestCatalog(CatalogRequest::Shelf, NextPage(feed.route, m_pendingShelf));
            return true;
          }
        }
        // A failed lookahead must not discard a useful first page.
        if (valid || (!m_feeds.count(control) && m_pendingShelf["results"].isArray()))
          m_feeds[control] = std::move(m_pendingShelf);
        if (valid)
          m_failedFeeds.erase(control);
        else
          m_failedFeeds.insert(control);
        m_pendingShelf = {};
        ++m_nextShelf;
        if (control == TRENDING)
        {
          m_trendingError = valid ? 0 : 42062;
          // Three consecutive failures at startup usually mean no network.
          // Defer the rest instead of waiting for every request to time out.
          if (!m_retryingFeeds && m_failedFeeds.size() == m_nextShelf)
          {
            while (m_nextShelf < FEEDS.size())
              m_failedFeeds.insert(FEEDS[m_nextShelf++].control);
          }
        }
        if (!m_titleView && !m_catalogShow.isObject())
          BindCatalogShelf(control);
        RequestNextShelf();
        return true;
      }
      case CatalogRequest::MovieMenu:
      case CatalogRequest::Movie:
      {
        if (const auto item = KODI::APPLIANCE::SaveCatalogTitle(result->response, {}))
        {
          if (request == CatalogRequest::MovieMenu)
            ShowWatchMenu(*item);
          else
            CGUIDialogVideoInfo::ShowFor(*item);
        }
        else
          CGUIDialogOK::ShowAndGetInput(CVariant{137}, CVariant{42063});
        break;
      }
      case CatalogRequest::Show:
      {
        const int season = std::exchange(m_openSeason, -1);
        if (result->response["seasons"].isArray())
        {
          m_catalogShow = result->response;
          if (season >= 0)
            BrowseSeason(season);
        }
        else if (!BrowseLocalShow(result->showId, season, false))
          CGUIDialogOK::ShowAndGetInput(CVariant{137}, CVariant{42063});
        break;
      }
      case CatalogRequest::Season:
        if (result->response["episodes"].isArray())
        {
          m_catalogSeason = result->response;
          if (m_catalogSeason["poster_path"].asString().empty())
          {
            const auto& seasons = m_catalogShow["seasons"];
            for (auto it = seasons.begin_array(); it != seasons.end_array(); ++it)
              if ((*it)["season_number"] == m_catalogSeason["season_number"])
                m_catalogSeason["poster_path"] = (*it)["poster_path"];
          }
        }
        else if (!BrowseLocalShow(result->showId, result->season, false))
          CGUIDialogOK::ShowAndGetInput(CVariant{137}, CVariant{42063});
        break;
      case CatalogRequest::More:
      {
        if (!AppendPage(m_catalogGrid, result->response))
        {
          // A failed speculative request must not interrupt browsing. Keep
          // the existing cards and retry only after another Down action.
          m_catalogError = result->configured ? 42087 : 42086;
          break;
        }
        CFileItemList added;
        AddCatalogCards(result->response["results"], added, m_gridKeys, m_titleView, false);
        // Bound automatic requests when a provider keeps returning duplicates
        // or pages with no eligible titles. Down resumes the search.
        m_emptyPages = added.IsEmpty() ? m_emptyPages + 1 : 0;
        if (std::exchange(m_catalogError, 0) || m_titles.IsEmpty())
          break;
        if (!added.IsEmpty())
        {
          DecorateCards(added);
          m_titles.Append(added);
          CGUIMessage append(GUI_MSG_LABEL_ADD, GetID(), TITLE_LIST);
          append.SetPointer(&added);
          OnMessage(append);
        }
        PrefetchGrid(false);
        return true;
      }
      case CatalogRequest::Search:
        m_catalogGrid = result->response;
        m_catalogError = 0;
        if (!m_catalogGrid["results"].isArray())
          m_catalogError = result->configured ? 42087 : 42086;
        break;
    }
    ShowTitles();
    if (request == CatalogRequest::Show || request == CatalogRequest::Season)
      RestoreBrowseFocus();
    return true;
  }
  case GUI_MSG_NOTIFY_ALL:
    if ((message.GetParam1() == GUI_MSG_UPDATE || message.GetParam1() == GUI_MSG_UPDATE_ITEM) &&
        IsActive() && GetProperty("ApplianceSetupComplete").asBoolean())
      ShowTitles();
    if (message.GetParam1() == GUI_MSG_WINDOW_RESET || message.GetParam1() == GUI_MSG_REFRESH_THUMBS)
    {
      if (message.GetParam1() == GUI_MSG_WINDOW_RESET)
      {
        CancelCatalog();
        CancelShelves();
        m_cacheLoaded = false;
        m_recommendations.SetHistory({}, {});
        m_trailer.Bind(*this, nullptr);
        m_feedExpiry = {};
        m_feeds.clear();
        m_catalogProgress.clear();
        m_libraryTitles.clear();
        m_downloadedSeasons.clear();
        m_shelves.clear();
        m_failedFeeds.clear();
        m_feedRetries = 0;
        SetProperty("ApplianceRetryFeeds", false);
        m_trendingError = 0;
        SetProperty("ApplianceQuery", std::string{});
        m_catalogGrid = {};
        m_catalogShow = {};
        m_catalogSeason = {};
        m_titleView = 0;
        m_originShelf = 0;
        m_railReturn = 0;
        m_waitingForContent = false;
        m_catalogError = 0;
        m_search.clear();
        m_titles.Clear();
        SetProperty("ApplianceSection", std::string{});
        SetProperty("ApplianceEmpty", std::string{});
        SetProperty("ApplianceImport", std::string{});
      }
      // A large import announces hundreds of individual library writes. Rebind
      // once on completion so the GUI can keep processing input and progress.
      else if (!(m_importing && message.GetSenderId() == GetID()) && IsActive() &&
               KODI::APPLIANCE::IsSetupComplete())
        ShowTitles();
    }
    break;

  default:
    break;
  }

  return CGUIWindow::OnMessage(message);
}
