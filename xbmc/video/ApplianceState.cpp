/*
 *  Copyright (C) 2026 Team Kodi
 *  This file is part of Kodi - https://kodi.tv
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSES/README.md for more information.
 */

#include "ApplianceState.h"

#include "filesystem/Directory.h"
#include "filesystem/DirectoryCache.h"
#include "filesystem/File.h"
#include "filesystem/SpecialProtocol.h"
#include "utils/JSONVariantParser.h"
#include "utils/URIUtils.h"

#include <filesystem>
#ifndef TARGET_WINDOWS
#include <unistd.h>
#endif

namespace KODI::APPLIANCE
{
bool WriteState(const std::string& path, const std::string& value, bool privateFile)
{
  XFILE::CDirectory::Create(URIUtils::GetDirectory(path));
  const auto target = CSpecialProtocol::TranslatePath(path);
  std::string pending = path + ".tmp";
#ifndef TARGET_WINDOWS
  if (privateFile)
  {
    pending = CSpecialProtocol::TranslatePath(path) + ".XXXXXX";
    const int descriptor = mkstemp(pending.data());
    if (descriptor == -1)
      return false;
    close(descriptor);
  }
#else
  (void)privateFile;
#endif
  XFILE::CFile file;
  if (!file.OpenForWrite(pending, true))
  {
    if (privateFile)
      XFILE::CFile::Delete(pending);
    return false;
  }
  const bool written = file.Write(value.data(), value.size()) == static_cast<ssize_t>(value.size());
  file.Flush();
  file.Close();
  std::error_code error;
  if (written)
    std::filesystem::rename(std::filesystem::u8path(CSpecialProtocol::TranslatePath(pending)),
                            std::filesystem::u8path(target), error);
  if (!written || error)
  {
    XFILE::CFile::Delete(pending);
    return false;
  }
  // The native atomic rename bypasses Kodi's directory cache. A listing from
  // before the write would make CFile::Open reject the newly published file.
  g_directoryCache.ClearFile(target);
  if (path != target)
    g_directoryCache.ClearFile(path);
  return true;
}

std::string ReadState(const std::string& path)
{
  XFILE::CFile file;
  if (!file.Open(path))
    return {};

  const int64_t length = file.GetLength();
  if (length <= 0 || length > static_cast<int64_t>(2 * 1024 * 1024))
    return {};
  std::string data(static_cast<size_t>(length), '\0');
  if (file.Read(data.data(), data.size()) != static_cast<ssize_t>(data.size()))
    return {};
  return data;
}

CVariant ReadJson(const std::string& path)
{
  const std::string data = ReadState(path);
  CVariant json;
  if (data.empty() || !CJSONVariantParser::Parse(data, json))
    return {};
  return json;
}

} // namespace KODI::APPLIANCE
