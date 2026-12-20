/*
 *  Copyright (C) 2005-2018 Team Kodi
 *  This file is part of Kodi - https://kodi.tv
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSES/README.md for more information.
 */

#include "GUIWindowScreensaverDim.h"

#include "ServiceBroker.h"
#include "addons/AddonManager.h"
#include "addons/IAddon.h"
#include "addons/addoninfo/AddonType.h"
#include "application/ApplicationComponents.h"
#include "application/ApplicationPowerHandling.h"
#include "guilib/GUIImage.h"
#include "guilib/GUITexture.h"
#include "settings/Settings.h"
#include "settings/SettingsComponent.h"
#include "utils/ColorUtils.h"
#include "windowing/GraphicContext.h"

CGUIWindowScreensaverDim::CGUIWindowScreensaverDim(void)
  : CGUIDialog(WINDOW_SCREENSAVER_DIM, "ScreensaverDim.xml", DialogModalityType::MODELESS)
{
  m_renderOrder = RENDER_ORDER_WINDOW_SCREENSAVER;
}

void CGUIWindowScreensaverDim::OnInitWindow()
{
  CGUIDialog::OnInitWindow();
  // Keep the ordinary dim mode transparent over the current window.
  const auto power = CServiceBroker::GetAppComponents().GetComponent<CApplicationPowerHandling>();
  m_slides = {};
  if (power->ScreensaverIdInUse() == "screensaver.xbmc.builtin.black")
  {
    const auto settings = CServiceBroker::GetSettingsComponent()->GetSettings();
    const int minutes = settings->GetInt(KODI::APPLIANCE::Slideshow::DURATION_SETTING);
    m_slides.Start("/storage/Slideshow", std::chrono::steady_clock::now(),
                   std::chrono::minutes(minutes > 0 ? minutes : 5));
  }
  ShowSlide();
}

void CGUIWindowScreensaverDim::ShowSlide()
{
  const auto power = CServiceBroker::GetAppComponents().GetComponent<CApplicationPowerHandling>();
  auto* image = dynamic_cast<CGUIImage*>(GetControl(2));
  if (image)
  {
    image->SetVisible(!m_slides.Current().empty());
    image->SetFileName(m_slides.Current(), false, false);
  }
  const bool gradient = power->ScreensaverIdInUse() == "screensaver.xbmc.builtin.black" &&
                        (!image || m_slides.Current().empty());
  if (auto* background = GetControl(1))
    background->SetVisible(gradient);
  m_logo.reset();
  if (auto* logo = GetControl(3))
  {
    logo->SetVisible(gradient);
    if (gradient)
      m_logo.emplace(std::chrono::steady_clock::now());
  }
}

void CGUIWindowScreensaverDim::UpdateVisibility()
{
  auto& components = CServiceBroker::GetAppComponents();
  const auto appPower = components.GetComponent<CApplicationPowerHandling>();
  if (appPower->IsInScreenSaver())
  {
    if (m_visible)
      return;

    std::string usedId = appPower->ScreensaverIdInUse();
    if  (usedId == "screensaver.xbmc.builtin.dim" ||
         usedId == "screensaver.xbmc.builtin.black")
    {
      m_visible = true;
      ADDON::AddonPtr info;
      bool success = CServiceBroker::GetAddonMgr().GetAddon(
          usedId, info, ADDON::AddonType::SCREENSAVER, ADDON::OnlyEnabled::CHOICE_YES);
      if (success && info && !info->GetSetting("level").empty())
        m_newDimLevel = 100.0f - (float)atof(info->GetSetting("level").c_str());
      else
        m_newDimLevel = 100.0f;
      Open();
    }
  }
  else if (m_visible)
  {
    m_visible = false;
    Close();
  }
}

void CGUIWindowScreensaverDim::Process(unsigned int currentTime, CDirtyRegionList &dirtyregions)
{
  if (m_newDimLevel != m_dimLevel && !IsAnimating(ANIM_TYPE_WINDOW_CLOSE))
    m_dimLevel = m_newDimLevel;
  if (auto* logo = GetControl(3); logo && m_logo && !IsAnimating(ANIM_TYPE_WINDOW_CLOSE))
  {
    const float opacity = m_logo->Opacity(std::chrono::steady_clock::now());
    logo->SetPosition(m_logo->Left(logo->GetWidth()), m_logo->Top());
    logo->SetColorDiffuse(UTILS::COLOR::ChangeOpacity(0xA6FFFFFF, opacity));
  }
  CGUIDialog::Process(currentTime, dirtyregions);
  if (!m_slides.Current().empty() && !IsAnimating(ANIM_TYPE_WINDOW_CLOSE))
  {
    // GUIImage clears its texture when the large image loader fails.
    auto* image = dynamic_cast<CGUIImage*>(GetControl(2));
    if (image && m_slides.Advance(std::chrono::steady_clock::now(), image->GetFileName().empty()))
      ShowSlide();
  }
  m_renderRegion.SetRect(0, 0, (float)CServiceBroker::GetWinSystem()->GetGfxContext().GetWidth(), (float)CServiceBroker::GetWinSystem()->GetGfxContext().GetHeight());
}

void CGUIWindowScreensaverDim::Render()
{
  // draw a translucent black quad - fading is handled by the window animation
  UTILS::COLOR::Color color = (static_cast<UTILS::COLOR::Color>(m_dimLevel * 2.55f) & 0xff) << 24;
  color = CServiceBroker::GetWinSystem()->GetGfxContext().MergeAlpha(color);
  const CRect rect(0, 0, m_coordsRes.iWidth, m_coordsRes.iHeight);
  CGUITexture::DrawQuad(rect, color);
  CGUIDialog::Render();
}
