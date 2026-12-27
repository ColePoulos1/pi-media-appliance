/*
 *  Copyright (C) 2012-2018 Team Kodi
 *  This file is part of Kodi - https://kodi.tv
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSES/README.md for more information.
 */

#pragma once

#include <memory>
#include <string>

class CAdvancedSettings;

class CFileExtensionProvider
{
public:
  CFileExtensionProvider();

  /*!
   * @brief Returns a list of picture extensions
   */
  const std::string& GetPictureExtensions() const;

  /*!
   * @brief Returns a list of music extensions
   */
  const std::string& GetMusicExtensions() const;

  /*!
   * @brief Returns a list of video extensions
   */
  const std::string& GetVideoExtensions() const;

  /*!
   * @brief Returns a list of subtitle extensions
   */
  const std::string& GetSubtitleExtensions() const;

  /*!
   * @brief Returns a list of disc stub extensions
   */
  const std::string& GetDiscStubExtensions() const;

private:
  std::shared_ptr<CAdvancedSettings> m_advancedSettings;
};
