/*
 *  Copyright (C) 2005-2018 Team Kodi
 *  This file is part of Kodi - https://kodi.tv
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSES/README.md for more information.
 */

#pragma once

#include <memory>
#include <vector>

namespace ADDON
{
class CAddonInfo;

// Keep Kodi's resource identities for saved library paths and input mappings.
// Only these compiled descriptions can be used to construct UI and scanner objects.
class CAddonInfoBuilder
{
public:
  static std::vector<std::shared_ptr<CAddonInfo>> Builtins();
};
} // namespace ADDON
