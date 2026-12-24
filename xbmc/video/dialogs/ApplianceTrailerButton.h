/*
 *  Copyright (C) 2026 Team Kodi
 *  This file is part of Kodi - https://kodi.tv
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSES/README.md for more information.
 */

#pragma once

#include <atomic>
#include <memory>
#include <string>
#include <vector>

class CFileItem;
class CGUIMessage;
class CGUIWindow;

namespace KODI::APPLIANCE
{
// Owned by the window. Workers only hold a snapshot of the target and a cancellation flag.
class TrailerButton
{
public:
  void Bind(CGUIWindow& window, const CFileItem* item, int season = -1);
  bool OnMessage(CGUIWindow& window, const CGUIMessage& message);
  const std::vector<std::string>& Candidates() const { return m_candidates; }

private:
  std::shared_ptr<std::atomic_bool> m_cancelled;
  std::string m_path;
  int m_season{-1};
  std::vector<std::string> m_candidates;
};
} // namespace KODI::APPLIANCE
