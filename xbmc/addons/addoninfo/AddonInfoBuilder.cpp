/*
 *  Copyright (C) 2005-2018 Team Kodi
 *  This file is part of Kodi - https://kodi.tv
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSES/README.md for more information.
 */

#include "AddonInfoBuilder.h"

#include "AddonInfo.h"
#include "AddonType.h"

#include <initializer_list>

namespace ADDON
{
std::vector<std::shared_ptr<CAddonInfo>> CAddonInfoBuilder::Builtins()
{
  std::vector<std::shared_ptr<CAddonInfo>> resources;
  auto add = [&resources](const char* id, const char* name, const char* directory,
                          std::initializer_list<AddonType> types, const char* file = "") {
    auto info = std::make_shared<CAddonInfo>();
    info->m_id = id;
    info->m_name = name;
    info->m_path = std::string("special://xbmc/media/") + directory;
    info->m_profilePath = std::string("special://profile/appliance/resources/") + id + "/";
    info->m_mainType = *types.begin();
    info->m_libname = file;
    for (auto type : types)
    {
      auto& entry = info->m_types.emplace_back(type);
      entry.m_path = info->m_path;
      entry.m_libname = file;
    }
    resources.emplace_back(std::move(info));
  };

  add("skin.estuary", "Coldi", "ui", {AddonType::SKIN});
  add("resource.language.en_gb", "English", "english", {AddonType::RESOURCE_LANGUAGE});
  add("game.controller.default", "Default Controller", "controllers/default",
      {AddonType::GAME_CONTROLLER}, "resources/layout.xml");
  add("game.controller.keyboard", "Keyboard", "controllers/keyboard",
      {AddonType::GAME_CONTROLLER}, "resources/layout.xml");
  add("game.controller.mouse", "Mouse", "controllers/mouse", {AddonType::GAME_CONTROLLER},
      "resources/layout.xml");
  add("metadata.local", "Local information only", "metadata",
      {AddonType::SCRAPER_MOVIES, AddonType::SCRAPER_TVSHOWS}, "local.xml");
  return resources;
}
} // namespace ADDON
