/*
 *  Copyright (C) 2005-2018 Team Kodi
 *  This file is part of Kodi - https://kodi.tv
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSES/README.md for more information.
 */

#include "GUIWindowScreensaverDim.h"

#include "ServiceBroker.h"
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
  const auto settings = CServiceBroker::GetSettingsComponent()->GetSettings();
  const int minutes = settings->GetInt(KODI::APPLIANCE::Slideshow::DURATION_SETTING);
  m_slides.Start(KODI::APPLIANCE::SLIDESHOW_FOLDER, std::chrono::steady_clock::now(),
                 std::chrono::minutes(minutes > 0 ? minutes : 5));
  ShowSlide();
}

void CGUIWindowScreensaverDim::ShowSlide()
{
  auto* image = dynamic_cast<CGUIImage*>(GetControl(2));
  if (image)
  {
    image->SetVisible(!m_slides.Current().empty());
    image->SetFileName(m_slides.Current(), false, false);
  }
  const bool gradient = !image || m_slides.Current().empty();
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
  if (appPower->IsInScreenSaver() && !m_visible)
  {
    m_visible = true;
    Open();
  }
  else if (!appPower->IsInScreenSaver() && m_visible)
  {
    m_visible = false;
    Close();
  }
}

void CGUIWindowScreensaverDim::Process(unsigned int currentTime, CDirtyRegionList &dirtyregions)
{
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
  const auto& context = CServiceBroker::GetWinSystem()->GetGfxContext();
  m_renderRegion.SetRect(0, 0, context.GetWidth(), context.GetHeight());
}

void CGUIWindowScreensaverDim::Render()
{
  const auto color = CServiceBroker::GetWinSystem()->GetGfxContext().MergeAlpha(0xff000000);
  // DrawQuad takes display pixels directly, bypassing the skin's 1920x1080 transform.
  CGUITexture::DrawQuad(m_renderRegion, color);
  CGUIDialog::Render();
}
