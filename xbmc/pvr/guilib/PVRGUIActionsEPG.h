/*
 *  Copyright (C) 2016-2018 Team Kodi
 *  This file is part of Kodi - https://kodi.tv
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSES/README.md for more information.
 */

#pragma once

#include "pvr/IPVRComponent.h"

class CFileItem;

namespace PVR
{
class CPVRGUIActionsEPG : public IPVRComponent
{
public:
  CPVRGUIActionsEPG() = default;
  ~CPVRGUIActionsEPG() override = default;

  /*!
   * @brief Open a dialog with epg information for a given item.
   * @param item containing epg data to show. item must be an epg tag, a channel or a timer.
   * @return true on success, false otherwise.
   */
  bool ShowEPGInfo(const CFileItem& item) const;

private:
  CPVRGUIActionsEPG(const CPVRGUIActionsEPG&) = delete;
  CPVRGUIActionsEPG const& operator=(CPVRGUIActionsEPG const&) = delete;
};

namespace GUI
{
// pretty scope and name
using EPG = CPVRGUIActionsEPG;
} // namespace GUI

} // namespace PVR
