/*
 *  Copyright (C) 2012-2018 Team Kodi
 *  This file is part of Kodi - https://kodi.tv
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSES/README.md for more information.
 */

#include "FileExtensionProvider.h"

#include "ServiceBroker.h"
#include "settings/AdvancedSettings.h"
#include "settings/SettingsComponent.h"

CFileExtensionProvider::CFileExtensionProvider()
  : m_advancedSettings(CServiceBroker::GetSettingsComponent()->GetAdvancedSettings())
{
}

const std::string& CFileExtensionProvider::GetDiscStubExtensions() const
{
  return m_advancedSettings->m_discStubExtensions;
}

const std::string& CFileExtensionProvider::GetMusicExtensions() const
{
  return m_advancedSettings->m_musicExtensions;
}

const std::string& CFileExtensionProvider::GetPictureExtensions() const
{
  return m_advancedSettings->m_pictureExtensions;
}

const std::string& CFileExtensionProvider::GetSubtitleExtensions() const
{
  return m_advancedSettings->m_subtitlesExtensions;
}

const std::string& CFileExtensionProvider::GetVideoExtensions() const
{
  return m_advancedSettings->m_videoExtensions;
}
