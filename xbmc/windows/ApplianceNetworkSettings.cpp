/*
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSES/README.md for more information.
 */

#include "ApplianceNetworkSettings.h"

#include "FileItem.h"
#include "ServiceBroker.h"
#include "application/Application.h"
#include "dialogs/GUIDialogBusy.h"
#include "dialogs/GUIDialogOK.h"
#include "dialogs/GUIDialogSelect.h"
#include "dialogs/GUIDialogYesNo.h"
#include "guilib/GUIComponent.h"
#include "guilib/GUIKeyboardFactory.h"
#include "guilib/GUIWindowManager.h"
#include "guilib/WindowIDs.h"
#include "messaging/ApplicationMessenger.h"
#include "network/ApplianceNetwork.h"
#include "utils/StringUtils.h"

#include <filesystem>

namespace KODI::APPLIANCE::NETWORK
{
namespace
{
bool PromptForInput(const std::string& field, std::string& value)
{
  // The busy dialog pumps application messages while the D-Bus worker waits.
  // Run the entire keyboard interaction on the GUI thread.
  struct Input
  {
    const std::string& field;
    std::string& value;
    bool confirmed{false};
  } input{field, value};
  MESSAGING::ThreadMessageCallback callback{
      [](void* data)
      {
        auto& input = *static_cast<Input*>(data);
        const bool secret = input.field == "Passphrase" || input.field == "Password";
        const auto heading = secret ? "Password" : input.field == "Name" ? "Network name" : "Username";
        input.confirmed = CGUIKeyboardFactory::ShowAndGetInput(
            input.value, CVariant{heading}, false, secret, 115000);
      },
      &input};
  CServiceBroker::GetAppMessenger()->SendMsg(TMSG_CALLBACK, -1, -1, &callback);
  return input.confirmed;
}

std::string DisplayName(const Service& service)
{
  if (!service.wifi)
    return "Ethernet";
  if (service.name.empty())
    return "Hidden Wi-Fi";
  // SSIDs are untrusted text, including Kodi markup such as [CR].
  std::string name = service.name;
  StringUtils::Replace(name, "[", "［");
  for (auto& c : name)
    if (static_cast<unsigned char>(c) < 32)
      c = ' ';
  return name;
}

void ChooseAction(CGUIDialogSelect& dialog, const Service& service)
{
  const auto name = DisplayName(service);
  const bool disconnect = service.Connected() || service.Connecting();
  dialog.Reset();
  dialog.SetHeading(CVariant{name});
  dialog.Add(disconnect ? "Disconnect" : "Connect");
  const int forget = service.CanForget() ? dialog.Add("Forget Network") : -1;
  dialog.Open();
  const int selected = dialog.GetSelectedItem();
  if (!dialog.IsConfirmed() || selected < 0)
    return;

  auto action = disconnect ? Action::DISCONNECT : Action::CONNECT;
  if (selected == forget)
  {
    if (!CGUIDialogYesNo::ShowAndGetInput(
            CVariant{"Forget Network"},
            CVariant{StringUtils::Format("Forget {} and remove its saved password?", name)}))
      return;
    action = Action::FORGET;
  }

  Request change(action, service.path, PromptForInput);
  if (!CGUIDialogBusy::Wait(&change, 150, true) || change.result == Result::CANCELLED)
    return;
  if (change.result == Result::INVALID_KEY)
    CGUIDialogOK::ShowAndGetInput(CVariant{name}, CVariant{"Check the password and try again."});
  else if (change.result != Result::SUCCESS)
    CGUIDialogOK::ShowAndGetInput(CVariant{name}, CVariant{"Network request failed. Try again."});
}
} // namespace

bool Available()
{
  // The image supplies ConnMan. Keep setup available even during daemon startup.
  std::error_code error;
  return std::filesystem::exists("/usr/sbin/connmand", error);
}

void Open()
{
  auto& windows = CServiceBroker::GetGUI()->GetWindowManager();
  auto* dialog = windows.GetWindow<CGUIDialogSelect>(WINDOW_DIALOG_SELECT);
  if (!dialog)
    return;
  std::string focus;
  while (!g_application.IsStopping())
  {
    Request list(focus.empty() ? Action::SCAN : Action::LIST);
    if (!CGUIDialogBusy::Wait(&list, 150, true))
      return;
    if (list.result != Result::SUCCESS || list.services.empty())
    {
      const auto error = list.result == Result::SUCCESS ? "No networks found. Try again."
                                                         : "Network service unavailable. Try again.";
      CGUIDialogOK::ShowAndGetInput(CVariant{"Connections"}, CVariant{error});
      return;
    }

    dialog->Reset();
    dialog->SetHeading(CVariant{"Connections"});
    for (const auto& service : list.services)
    {
      CFileItem item(DisplayName(service));
      if (service.Connected())
        item.SetProperty("ApplianceValue", "Connected");
      else if (service.Connecting())
        item.SetProperty("ApplianceValue", "Connecting…");
      else if (service.wifi && service.saved)
        item.SetProperty("ApplianceValue", "Saved");
      const int index = dialog->Add(item);
      if (service.path == focus)
        dialog->SetInitialFocus(index);
    }
    dialog->Open();
    const int selected = dialog->GetSelectedItem();
    if (!dialog->IsConfirmed() || selected < 0 ||
        static_cast<size_t>(selected) >= list.services.size())
      return;
    const auto& service = list.services[selected];
    focus = service.path;
    ChooseAction(*dialog, service);
  }
}
} // namespace KODI::APPLIANCE::NETWORK
