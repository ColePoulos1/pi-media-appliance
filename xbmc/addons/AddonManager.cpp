/*
 *  Copyright (C) 2005-2018 Team Kodi
 *  This file is part of Kodi - https://kodi.tv
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSES/README.md for more information.
 */

#include "AddonManager.h"

#include "AddonBuilder.h"
#include "AddonEvents.h"
#include "addoninfo/AddonInfo.h"
#include "addoninfo/AddonInfoBuilder.h"
#include "addoninfo/AddonType.h"

#include <algorithm>
#include <mutex>

namespace ADDON
{
bool CAddonMgr::Init()
{
  for (const auto& info : CAddonInfoBuilder::Builtins())
    m_resources.emplace(info->ID(), info);
  return true;
}

AddonInfoPtr CAddonMgr::GetAddonInfo(const std::string& id, AddonType type) const
{
  const auto it = m_resources.find(id);
  if (it == m_resources.end() || (type != AddonType::UNKNOWN && !it->second->HasType(type)))
    return {};
  return it->second;
}

bool CAddonMgr::GetAddon(const std::string& id, AddonPtr& addon, AddonType type, OnlyEnabled) const
{
  addon = CAddonBuilder::Generate(GetAddonInfo(id, type), type);
  return addon != nullptr;
}

bool CAddonMgr::GetAddon(const std::string& id, AddonPtr& addon, OnlyEnabled onlyEnabled) const
{
  return GetAddon(id, addon, AddonType::UNKNOWN, onlyEnabled);
}

bool CAddonMgr::HasType(const std::string& id, AddonType type) const
{
  return GetAddonInfo(id, type) != nullptr;
}

bool CAddonMgr::HasAddons(AddonType type) const
{
  return std::any_of(m_resources.begin(), m_resources.end(),
                     [type](const auto& item) { return item.second->HasType(type); });
}

bool CAddonMgr::GetAddons(VECADDONS& addons, AddonType type) const
{
  for (const auto& [id, info] : m_resources)
    if (type == AddonType::UNKNOWN || info->HasType(type))
      addons.emplace_back(CAddonBuilder::Generate(info, type));
  return !addons.empty();
}

bool CAddonMgr::GetAddonInfos(std::vector<AddonInfoPtr>& infos, bool, AddonType type) const
{
  for (const auto& [id, info] : m_resources)
    if (type == AddonType::UNKNOWN || info->HasType(type))
      infos.emplace_back(info);
  return !infos.empty();
}

std::vector<AddonInfoPtr> CAddonMgr::GetAddonInfos(bool, const std::vector<AddonType>& types) const
{
  std::vector<AddonInfoPtr> infos;
  for (const auto& item : m_resources)
    if (std::any_of(types.begin(), types.end(),
                    [&item](AddonType type) { return item.second->HasType(type); }))
      infos.emplace_back(item.second);
  return infos;
}

IAddonMgrCallback* CAddonMgr::GetCallbackForType(AddonType type)
{
  if (m_managers.find(type) == m_managers.end())
    return nullptr;
  else
    return m_managers[type];
}

bool CAddonMgr::RegisterAddonMgrCallback(AddonType type, IAddonMgrCallback* cb)
{
  if (cb == nullptr)
    return false;

  m_managers.erase(type);
  m_managers[type] = cb;

  return true;
}

void CAddonMgr::UnregisterAddonMgrCallback(AddonType type)
{
  m_managers.erase(type);
}

void CAddonMgr::PublishInstanceAdded(const std::string& addonId, AddonInstanceId instanceId)
{
  m_events.Publish(AddonEvents::InstanceAdded(addonId, instanceId));
}

void CAddonMgr::PublishInstanceRemoved(const std::string& addonId, AddonInstanceId instanceId)
{
  m_events.Publish(AddonEvents::InstanceRemoved(addonId, instanceId));
}

} // namespace ADDON
