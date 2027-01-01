/*
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSES/README.md for more information.
 */

#pragma once

#include "guilib/GUIBaseContainer.h"
#include "guilib/GUIControlGroup.h"

#include <algorithm>

namespace KODI::APPLIANCE
{
// Estuary opts in with group 22000. Keep the list viewport large enough for a full
// page and fit the panel and click shield to the visible rows and optional footer.
inline void FitMenu(CGUIControlGroup& window, int listId, float rowHeight, int footerId = 0)
{
  auto* panel = window.GetControl(22000);
  if (!panel)
    return;

  auto* surface = panel->GetControl(22001);
  auto* shield = panel->GetControl(22002);
  const auto* list = panel->GetControl(listId);
  if (!surface || !shield || !list)
    return;

  // Auto-height group lists already measure their visible controls, including separators.
  float rows = list->GetHeight();
  if (const auto* items = dynamic_cast<const CGUIBaseContainer*>(list))
    rows = std::min(rows, items->GetRows() * rowHeight);

  float height = list->GetYPosition() + rows;
  auto* footer = footerId ? panel->GetControl(footerId) : nullptr;
  if (footer && footer->CanFocus())
  {
    footer->SetPosition(footer->GetXPosition(), height + 8);
    height += footer->GetHeight() + 8;
  }
  height += 24;
  if (height == panel->GetHeight())
    return;

  const float offset = (panel->GetHeight() - height) / 2;
  panel->SetPosition(panel->GetXPosition(), panel->GetYPosition() + offset);
  panel->SetHeight(height);
  if (auto* shadow = panel->GetControl(22003))
    shadow->SetHeight(height + 120); // Match the skin's 60-unit padding on both sides.
  surface->SetHeight(height);
  shield->SetHeight(height);
}
} // namespace KODI::APPLIANCE
