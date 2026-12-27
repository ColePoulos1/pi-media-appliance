/*
 *  Copyright (C) 2015-2018 Team Kodi
 *  This file is part of Kodi - https://kodi.tv
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSES/README.md for more information.
 */

#include "AddonSystemSettings.h"

#include "ServiceBroker.h"
#include "addons/AddonManager.h"
#include "addons/addoninfo/AddonType.h"

namespace ADDON
{
CAddonSystemSettings& CAddonSystemSettings::GetInstance()
{
  static CAddonSystemSettings settings;
  return settings;
}

bool CAddonSystemSettings::GetActive(AddonType type, AddonPtr& addon)
{
  if (type != AddonType::SCRAPER_MOVIES && type != AddonType::SCRAPER_TVSHOWS)
    return false;

  return CServiceBroker::GetAddonMgr().GetAddon("metadata.local", addon, type,
                                              OnlyEnabled::CHOICE_YES);
}
} // namespace ADDON
