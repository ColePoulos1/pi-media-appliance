/*
 *  Copyright (C) 2016-2018 Team Kodi
 *  This file is part of Kodi - https://kodi.tv
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSES/README.md for more information.
 */

#include "AddonBuilder.h"

#include "LanguageResource.h"
#include "Scraper.h"
#include "Skin.h"
#include "addoninfo/AddonInfo.h"
#include "addoninfo/AddonType.h"
#include "games/controllers/Controller.h"

namespace ADDON
{
AddonPtr CAddonBuilder::Generate(const AddonInfoPtr& info, AddonType type)
{
  if (!info)
    return {};

  if (type == AddonType::UNKNOWN)
    type = info->MainType();
  if (!info->HasType(type))
    return {};

  switch (type)
  {
    case AddonType::SCRAPER_MOVIES:
    case AddonType::SCRAPER_TVSHOWS:
      return std::make_shared<CScraper>(info, type);
    case AddonType::SKIN:
      return std::make_shared<CSkinInfo>(info);
    case AddonType::RESOURCE_LANGUAGE:
      return std::make_shared<CLanguageResource>(info);
    case AddonType::GAME_CONTROLLER:
      return std::make_shared<KODI::GAME::CController>(info);
    default:
      return {};
  }
}
} // namespace ADDON
