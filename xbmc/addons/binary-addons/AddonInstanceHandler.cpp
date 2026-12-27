/*
 *  Copyright (C) 2005-2018 Team Kodi
 *  This file is part of Kodi - https://kodi.tv
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSES/README.md for more information.
 */

#include "AddonInstanceHandler.h"

#include "addons/Addon.h"
#include "addons/addoninfo/AddonInfo.h"

namespace ADDON
{
IAddonInstanceHandler::IAddonInstanceHandler(ADDON_TYPE type,
                                             const AddonInfoPtr& addonInfo,
                                             AddonInstanceId instanceId,
                                             KODI_HANDLE,
                                             const std::string& uniqueWorkID)
  : m_type(type),
    m_instanceId(instanceId),
    m_uniqueWorkID(uniqueWorkID),
    m_addonInfo(addonInfo),
    m_addon(addonInfo ? std::make_shared<CAddon>(addonInfo, addonInfo->MainType()) : nullptr)
{
}

IAddonInstanceHandler::~IAddonInstanceHandler() = default;

std::string IAddonInstanceHandler::ID() const
{
  return m_addon ? m_addon->ID() : "";
}

AddonInstanceId IAddonInstanceHandler::InstanceID() const
{
  return m_instanceId;
}

std::string IAddonInstanceHandler::Name() const
{
  return m_addon ? m_addon->Name() : "";
}

std::string IAddonInstanceHandler::Author() const
{
  return m_addon ? m_addon->Author() : "";
}

std::string IAddonInstanceHandler::Icon() const
{
  return m_addon ? m_addon->Icon() : "";
}

std::string IAddonInstanceHandler::Path() const
{
  return m_addon ? m_addon->Path() : "";
}

std::string IAddonInstanceHandler::Profile() const
{
  return m_addon ? m_addon->Profile() : "";
}

CAddonVersion IAddonInstanceHandler::Version() const
{
  return m_addon ? m_addon->Version() : CAddonVersion();
}

} // namespace ADDON
