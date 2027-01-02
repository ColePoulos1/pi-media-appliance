/*
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

#include "GUIControl.h"

// The header is a sibling following its vertical container in skin order.
// Move it before it processes this frame, using the same interpolated offset
// as the rows. Keep it out of the list's item count and focus calculations.
inline void UpdateScrollHeader(CGUIControl& container, int headerId, float offset)
{
  if (!headerId || !container.GetParentControl())
    return;

  if (auto* header = container.GetParentControl()->GetControl(headerId))
  {
    const bool visible = offset < header->GetHeight();
    if (visible)
      header->SetPosition(header->GetXPosition(), -offset);
    header->SetVisible(visible);
  }
}
