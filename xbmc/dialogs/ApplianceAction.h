/*
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSES/README.md for more information.
 */

#pragma once

#include "guilib/GUIButtonControl.h"
#include "guilib/GUITextLayout.h"

#include <cmath>

namespace KODI::APPLIANCE
{
// Radio button descriptions append a selection indicator that is never drawn.
inline void FitAction(CGUIControl* control, float padding)
{
  if (auto* button = dynamic_cast<CGUIButtonControl*>(control))
  {
    const auto& label = button->GetLabelInfo();
    CGUITextLayout text(label.font, false);
    text.Update(button->CGUIButtonControl::GetDescription());
    button->SetWidth(label.offsetX + std::ceil(text.GetTextWidth()) + padding);
  }
}
} // namespace KODI::APPLIANCE
