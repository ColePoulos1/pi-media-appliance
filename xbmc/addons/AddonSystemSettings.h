/*
 *  Copyright (C) 2015-2018 Team Kodi
 *  This file is part of Kodi - https://kodi.tv
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSES/README.md for more information.
 */

#pragma once

#include <memory>

namespace ADDON
{
enum class AddonType;
class IAddon;
using AddonPtr = std::shared_ptr<IAddon>;

class CAddonSystemSettings
{
public:
  static CAddonSystemSettings& GetInstance();
  bool GetActive(AddonType type, AddonPtr& addon);
};
} // namespace ADDON
