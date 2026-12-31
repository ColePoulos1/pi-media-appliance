/*
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

#include "ServiceBroker.h"
#include "windowing/WinSystem.h"

#include <algorithm>

// Child controls cache the current transform during Process. Tint only the
// clipped row, leaving the background and the opacity of artwork unchanged.
class CGUIRowBrightness
{
public:
  CGUIRowBrightness(float brightness, float top, float height, float bottom)
  {
    if (brightness >= 1.0f || top >= bottom || top + height <= bottom)
      return;

    // Bring the row back to full brightness as its final fifth scrolls in.
    const float clipped = std::min(1.0f, (top + height - bottom) * 5.0f / height);
    const float value = 1.0f - (1.0f - brightness) * clipped;
    m_context = &CServiceBroker::GetWinSystem()->GetGfxContext();
    m_context->AddTransform(TransformMatrix::CreateFader(1.0f, value, value, value));
  }

  ~CGUIRowBrightness()
  {
    if (m_context)
      m_context->RemoveTransform();
  }

  CGUIRowBrightness(const CGUIRowBrightness&) = delete;
  CGUIRowBrightness& operator=(const CGUIRowBrightness&) = delete;

private:
  CGraphicContext* m_context{nullptr};
};
