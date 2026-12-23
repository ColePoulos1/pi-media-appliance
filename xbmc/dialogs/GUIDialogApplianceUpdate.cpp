// SPDX-License-Identifier: GPL-2.0-or-later
#include "GUIDialogApplianceUpdate.h"

#include "application/ApplianceUpdate.h"
#include "guilib/GUIMessage.h"
#include "utils/Variant.h"

namespace
{
namespace update = KODI::APPLIANCE::UPDATE;
constexpr int CHECK_UPDATE = 10;
constexpr int INSTALL_UPDATE = 11;
} // namespace

CGUIDialogApplianceUpdate::CGUIDialogApplianceUpdate()
  : CGUIDialog(WINDOW_DIALOG_APPLIANCE_UPDATE, "DialogApplianceUpdate.xml")
{
}

void CGUIDialogApplianceUpdate::OnInitWindow()
{
  Refresh();
  CGUIDialog::OnInitWindow();
}

bool CGUIDialogApplianceUpdate::OnMessage(CGUIMessage& message)
{
  if (message.GetMessage() == GUI_MSG_CLICKED)
  {
    if (message.GetSenderId() == CHECK_UPDATE)
    {
      if (!update::Busy())
        update::Check();
    }
    else if (message.GetSenderId() == INSTALL_UPDATE)
    {
      if (update::CanInstall())
        update::InstallNow();
    }
    else
      return CGUIDialog::OnMessage(message);

    Refresh();
    return true;
  }
  return CGUIDialog::OnMessage(message);
}

void CGUIDialogApplianceUpdate::FrameMove()
{
  if (m_available != update::CanInstall() || std::chrono::steady_clock::now() >= m_nextRefresh)
    Refresh();
}

void CGUIDialogApplianceUpdate::Refresh()
{
  // Keep focus on Check when a new offer arrives. Never turn a repeated OK into an install.
  m_available = update::CanInstall();
  if (!m_available && GetFocusedControlID() == INSTALL_UPDATE)
    SET_CONTROL_FOCUS(CHECK_UPDATE, 0);
  SetProperty("CanInstall", m_available);
  SetProperty("Status", update::Status());
  m_nextRefresh = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
}
