/*
 *  Copyright (C) 2005-2018 Team Kodi
 *  This file is part of Kodi - https://kodi.tv
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSES/README.md for more information.
 */

#pragma once

#include "ApplianceSlideshow.h"
#include "guilib/GUIDialog.h"

#include <optional>

class CGUIWindowScreensaverDim : public CGUIDialog
{
public:
  CGUIWindowScreensaverDim();

  void Process(unsigned int currentTime, CDirtyRegionList &dirtyregions) override;
  void Render() override;

protected:
  void OnInitWindow() override;
  void UpdateVisibility() override;

private:
  void ShowSlide();
  KODI::APPLIANCE::Slideshow m_slides;
  std::optional<KODI::APPLIANCE::ScreensaverLogo> m_logo;
  float m_dimLevel = 100.0f;
  float m_newDimLevel = 100.0f;
  bool m_visible = false;
};
