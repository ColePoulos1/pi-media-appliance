/*
 *  Copyright (C) 2005-2018 Team Kodi
 *  This file is part of Kodi - https://kodi.tv
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSES/README.md for more information.
 */

#pragma once

#include "threads/CriticalSection.h"
#include "utils/EventStream.h"

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace ADDON
{
enum class AddonDisabledReason;
enum class AddonType;
class IAddonMgrCallback;
class CAddonInfo;
class IAddon;
struct AddonEvent;
using AddonInfoPtr = std::shared_ptr<CAddonInfo>;
using AddonPtr = std::shared_ptr<IAddon>;
using VECADDONS = std::vector<AddonPtr>;
using AddonInstanceId = uint32_t;

enum class OnlyEnabled : bool
{
  CHOICE_YES = true,
  CHOICE_NO = false,
};

// Read-only compatibility interface for Kodi consumers. No scanning, installation,
// database, per-profile overrides or executable extensions.
class CAddonMgr
{
public:
  bool Init();
  bool GetAddon(const std::string& id, AddonPtr& addon, AddonType type, OnlyEnabled) const;
  bool GetAddon(const std::string& id, AddonPtr& addon, OnlyEnabled onlyEnabled) const;
  bool GetAddons(VECADDONS& addons, AddonType type) const;
  bool GetInstalledAddons(VECADDONS& addons, AddonType type) const { return GetAddons(addons, type); }
  bool GetAddonInfos(std::vector<AddonInfoPtr>& infos, bool onlyEnabled, AddonType type) const;
  std::vector<AddonInfoPtr> GetAddonInfos(bool onlyEnabled, const std::vector<AddonType>& types) const;
  AddonInfoPtr GetAddonInfo(const std::string& id, AddonType type) const;
  bool HasType(const std::string& id, AddonType type) const;
  bool HasAddons(AddonType type) const;
  bool HasInstalledAddons(AddonType type) const { return HasAddons(type); }
  bool IsAddonInstalled(const std::string& id) const { return m_resources.count(id) != 0; }

  // Legacy callers that distinguish disabled or downloadable extensions.
  bool IsAddonDisabled(const std::string&) const { return false; }
  bool EnableAddon(const std::string& id) const { return IsAddonInstalled(id); }
  bool DisableAddon(const std::string&, AddonDisabledReason) const { return false; }
  bool GetDisabledAddonInfos(std::vector<AddonInfoPtr>&, AddonType) const { return false; }

  CEventStream<AddonEvent>& Events() { return m_events; }
  CEventStream<AddonEvent>& UnloadEvents() { return m_unloadEvents; }
  IAddonMgrCallback* GetCallbackForType(AddonType type);
  bool RegisterAddonMgrCallback(AddonType type, IAddonMgrCallback* cb);
  void UnregisterAddonMgrCallback(AddonType type);
  void PublishInstanceAdded(const std::string& id, AddonInstanceId instanceId);
  void PublishInstanceRemoved(const std::string& id, AddonInstanceId instanceId);

private:
  std::map<std::string, AddonInfoPtr> m_resources;
  std::map<AddonType, IAddonMgrCallback*> m_managers;
  CEventSource<AddonEvent> m_events;
  CBlockingEventSource<AddonEvent> m_unloadEvents;
};
} // namespace ADDON
