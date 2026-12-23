// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "guilib/GUIDialog.h"

#include <chrono>

inline constexpr int WINDOW_DIALOG_APPLIANCE_UPDATE = 12019;

class CGUIDialogApplianceUpdate final : public CGUIDialog
{
public:
  CGUIDialogApplianceUpdate();
  bool OnMessage(CGUIMessage& message) override;
  void FrameMove() override;

private:
  void OnInitWindow() override;
  void Refresh();
  bool m_available{false};
  std::chrono::steady_clock::time_point m_nextRefresh{};
};
