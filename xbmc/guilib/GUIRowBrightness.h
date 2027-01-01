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
  CGUIRowBrightness(float brightness, float top, float height, float bottom, float topPreview)
  {
    if (brightness >= 1.0f || top >= bottom || top + height <= -topPreview)
      return;

    // Fade over one fifth of a row as it crosses either edge of the focusable area.
    const float overflow = std::max(topPreview > 0.0f ? -top : 0.0f, top + height - bottom);
    if (overflow <= 0.0f)
      return;
    const float clipped = std::min(1.0f, overflow * 5.0f / height);
    const float value = 1.0f - (1.0f - brightness) * clipped;
    auto& context = CServiceBroker::GetWinSystem()->GetGfxContext();
    // Nested horizontal and vertical clips share the darker tint, even mid-scroll.
    const auto& matrix = context.GetGUIMatrix();
    const float inherited = std::max({matrix.red, matrix.green, matrix.blue});
    if (inherited <= value)
      return;

    const float factor = value / inherited;
    m_context = &context;
    m_context->AddTransform(TransformMatrix::CreateFader(1.0f, factor, factor, factor));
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
