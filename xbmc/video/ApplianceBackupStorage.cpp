/*
 *  Copyright (C) 2026 Team Kodi
 *  This file is part of Kodi - https://kodi.tv
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSES/README.md for more information.
 */

#include "ApplianceBackupStorage.h"

#include "FileItem.h"
#include "URL.h"
#include "XBDateTime.h"
#include "filesystem/Directory.h"
#include "filesystem/File.h"
#include "filesystem/ReadOnlyMedia.h"
#include "filesystem/SpecialProtocol.h"
#include "utils/Digest.h"
#include "utils/JSONVariantParser.h"
#include "utils/StringUtils.h"
#include "utils/URIUtils.h"
#include "utils/Variant.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <regex>

#include <sqlite3.h>
#include <tinyxml2.h>
#ifndef TARGET_WINDOWS
#include <pwd.h>
#include <unistd.h>
#endif

namespace KODI::APPLIANCE::BACKUP
{
namespace
{
namespace fs = std::filesystem;
using UTILITY::CDigest;
using XFILE::CFile;

constexpr size_t KEEP = 5;
constexpr auto PRIVATE_FILE = fs::perms::owner_read | fs::perms::owner_write;
constexpr const char* SETTINGS[] = {"guisettings.xml", "favourites.xml", "passwords.xml",
                                    "sources.xml", "mediasources.xml"};
std::mutex storageMutex;

fs::path Profile()
{
  return fs::u8path(CSpecialProtocol::TranslatePath("special://masterprofile/"));
}

bool BackupName(const std::string& name)
{
  static const std::regex pattern(R"(Coldi-[0-9]{8}_[0-9]{6}-[0-9]{6}-[a-f0-9]{64}\.coldi)");
  return std::regex_match(name, pattern);
}

bool VideoDatabase(const std::string& name, bool includeSidecars)
{
  static const std::regex database(R"(MyVideos[0-9]{1,6}\.db)");
  static const std::regex sidecar(R"(MyVideos[0-9]{1,6}\.db-(wal|shm|journal))");
  return std::regex_match(name, database) || (includeSidecars && std::regex_match(name, sidecar));
}

// Slideshow is a separate guest-writable tree, never part of the Kodi profile.
// A trailing slash records a directory, including an intentionally empty share.
bool SlidePath(const std::string& name)
{
  if (name.compare(0, 10, "Slideshow/") != 0 || name.size() >= 4096 ||
      name.find_first_of("\r\n\\:") != std::string::npos || name.find("//") != std::string::npos)
    return false;
  for (const auto& part : fs::u8path(name))
    if (part == "." || part == "..")
      return false;
  return true;
}

bool Allowed(const std::string& name)
{
  if (SlidePath(name))
    return true;
  if (std::find(std::begin(SETTINGS), std::end(SETTINGS), name) != std::end(SETTINGS))
    return true;
  if (name.compare(0, 9, "Database/") == 0)
    return VideoDatabase(name.substr(9), false);

  // Keep account and folder state, title anchors, offline metadata and source preferences.
  // Never follow user-supplied paths or accept arbitrary Kodi configuration and executable files.
  static const std::regex state(
      R"(appliance/((providers|folders|index|backup|activity)\.json|)"
      R"((index|catalog)/[a-zA-Z0-9_-]+\.json|(working|downloads)/[a-zA-Z0-9_-]+|)"
      R"(library/([a-zA-Z0-9_-]+/)*[a-zA-Z0-9_.-]+\.(mkv|nfo)))");
  return !name.empty() && name.size() < 512 && name.find("..") == std::string::npos &&
         std::regex_match(name, state);
}

struct Scratch
{
  explicit Scratch(const fs::path& root) : path(root)
  {
    fs::remove_all(path);
    fs::create_directory(path);
    fs::permissions(path, fs::perms::owner_all);
  }

  ~Scratch()
  {
    std::error_code ec;
    fs::remove_all(path, ec);
  }

  const fs::path path;
};

// Use SQLite's online backup API so committed WAL pages are included, even during playback.
bool Snapshot(const fs::path& from, const fs::path& to)
{
  sqlite3* handle = nullptr;
  int status = sqlite3_open_v2(from.u8string().c_str(), &handle, SQLITE_OPEN_READONLY, nullptr);
  std::unique_ptr<sqlite3, decltype(&sqlite3_close)> source(handle, sqlite3_close);
  if (status != SQLITE_OK)
    return false;
  sqlite3_busy_timeout(source.get(), 5000);
  status = sqlite3_open(to.u8string().c_str(), &handle);
  std::unique_ptr<sqlite3, decltype(&sqlite3_close)> destination(handle, sqlite3_close);
  if (status != SQLITE_OK)
    return false;
  auto* backup = sqlite3_backup_init(destination.get(), "main", source.get(), "main");
  if (!backup)
    return false;
  status = sqlite3_backup_step(backup, -1);
  return sqlite3_backup_finish(backup) == SQLITE_OK && status == SQLITE_DONE;
}

// Version 1 is a sequence of "size relative-path\n" headers and exact file bytes.
// A separate end marker distinguishes a complete archive from a truncated transfer.
bool Append(std::ostream& output, const fs::path& source, const std::string& name)
{
  if (!fs::is_regular_file(fs::symlink_status(source)) || !Allowed(name))
    return false;
  std::ifstream input(source, std::ios::binary | std::ios::ate);
  const std::streamoff size = input.tellg();
  if (size < 0 || !input.seekg(0))
    return false;
  output << size << ' ' << name << '\n';
  const auto start = output.tellp();
  if (size > 0)
    output << input.rdbuf();
  return output && output.tellp() - start == size;
}

bool ValidDatabase(const fs::path& path)
{
  sqlite3* handle = nullptr;
  const auto status = sqlite3_open_v2(path.u8string().c_str(), &handle, SQLITE_OPEN_READONLY, nullptr);
  std::unique_ptr<sqlite3, decltype(&sqlite3_close)> database(handle, sqlite3_close);
  if (status != SQLITE_OK)
    return false;
  sqlite3_stmt* statement = nullptr;
  if (sqlite3_prepare_v2(handle, "PRAGMA quick_check(1)", -1, &statement, nullptr) != SQLITE_OK)
    return false;
  std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> check(statement, sqlite3_finalize);
  return sqlite3_step(statement) == SQLITE_ROW &&
         std::string(reinterpret_cast<const char*>(sqlite3_column_text(statement, 0))) == "ok" &&
         sqlite3_exec(handle, "SELECT idFile FROM files LIMIT 0", nullptr, nullptr, nullptr) == SQLITE_OK;
}

bool PackSlides(std::ostream& output, const fs::path& slideshow)
{
  const auto status = fs::symlink_status(slideshow);
  if (!fs::exists(status))
    return true;
  if (!fs::is_directory(status))
    return false;

  output << "0 Slideshow/\n";
  for (const auto& entry : fs::recursive_directory_iterator(slideshow))
  {
    const auto name = "Slideshow/" + entry.path().lexically_relative(slideshow).generic_u8string();
    const auto type = entry.symlink_status();
    if (fs::is_directory(type))
    {
      if (!SlidePath(name + "/"))
        return false;
      output << "0 " << name << "/\n";
    }
    else if (fs::is_regular_file(type) && !Append(output, entry.path(), name))
      return false;
  }
  return output.good();
}

bool Pack(const fs::path& root, const fs::path& scratch, const fs::path& slideshow)
{
  std::ofstream output(scratch / "archive", std::ios::binary);
  output << "Coldi 1\n";
  for (const auto* name : SETTINGS)
    if (fs::exists(root / name) && !Append(output, root / name, name))
      return false;
  if (fs::is_symlink(root / "appliance") || fs::is_symlink(root / "Database"))
    return false;
  for (const auto& file : fs::recursive_directory_iterator(root / "appliance"))
  {
    const auto name = file.path().lexically_relative(root).generic_u8string();
    if (Allowed(name) && !Append(output, file.path(), name))
      return false;
  }
  bool found = false;
  for (const auto& file : fs::directory_iterator(root / "Database"))
  {
    const auto name = file.path().filename().u8string();
    if (!VideoDatabase(name, false))
      continue;
    const auto copy = scratch / name;
    if (file.is_symlink() || !Snapshot(file.path(), copy) || !ValidDatabase(copy) ||
        !Append(output, copy, "Database/" + name))
      return false;
    fs::remove(copy);
    found = true;
  }
  if (!PackSlides(output, slideshow))
    return false;
  output << "END\n";
  output.close();
  return found && output.good();
}

bool ValidState(const fs::path& root)
{
  const auto providers = root / "appliance/providers.json";
  bool hasAccount = false;
  if (fs::exists(providers))
  {
    if (fs::file_size(providers) > 2 * 1024 * 1024)
      return false;
    std::ifstream input(providers, std::ios::binary);
    const std::string data{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    CVariant account;
    if (!CJSONVariantParser::Parse(data, account) || !account.isObject())
      return false;
    hasAccount = true;
  }
  for (const auto* name : SETTINGS)
  {
    const auto path = root / name;
    if (!fs::exists(path) && std::string(name) != "guisettings.xml")
      continue;
    tinyxml2::XMLDocument document;
    if (document.LoadFile(path.u8string().c_str()) != tinyxml2::XML_SUCCESS ||
        !document.RootElement())
      return false;
    const std::string tag = document.RootElement()->Name();
    if (std::string(name) == "guisettings.xml" && !hasAccount)
    {
      // Earlier local-only setups kept the account mode solely in guisettings.xml.
      for (auto* item = document.RootElement()->FirstChildElement("setting"); item;
           item = item->NextSiblingElement("setting"))
        if (item->Attribute("id", "appliance.localonly") && item->BoolText())
          hasAccount = true;
    }
    if ((std::string(name) == "guisettings.xml" && tag != "settings") ||
        (std::string(name) == "favourites.xml" && tag != "favourites"))
      return false;
  }
  return hasAccount;
}

bool Unpack(const fs::path& archive, const fs::path& target)
{
  std::ifstream input(archive, std::ios::binary);
  char header[4096 + 20];
  if (!input.getline(header, sizeof(header)) || std::string(header) != "Coldi 1")
    return false;
  std::array<char, 65536> buffer;
  bool database = false;
  while (input.getline(header, sizeof(header)))
  {
    const std::string line(header);
    if (input.gcount() != static_cast<std::streamsize>(line.size() + 1))
      return false;
    if (line == "END")
      return database && !input.eof() && input.peek() == EOF && ValidState(target);
    const auto space = line.find(' ');
    if (space == 0 || space > 18 || line.find_first_not_of("0123456789") != space)
      return false;
    const auto name = line.substr(space + 1);
    if (name.empty() || !Allowed(name))
      return false;
    const auto path = target / fs::u8path(name);
    if (fs::exists(path))
      return false;
    auto remaining = std::stoull(line.substr(0, space));
    if (name.back() == '/')
    {
      if (remaining || !fs::create_directories(path))
        return false;
      continue;
    }
    fs::create_directories(path.parent_path());
    std::ofstream output(path, std::ios::binary);
    while (remaining)
    {
      const auto count = std::min<unsigned long long>(remaining, buffer.size());
      if (!input.read(buffer.data(), count) || !output.write(buffer.data(), count))
        return false;
      remaining -= count;
    }
    output.close();
    if (!output)
      return false;
    fs::permissions(path, PRIVATE_FILE);
    if (name.compare(0, 9, "Database/") == 0)
    {
      if (!ValidDatabase(path))
        return false;
      database = true;
    }
  }
  return false;
}

// CFile::Copy resets the screensaver for every chunk. Overnight backups must stay silent.
std::string Transfer(const std::string& source, const std::string& destination = {})
{
  CFile input, output;
  if (!input.Open(source, XFILE::READ_REPORT_FAILURE) ||
      (!destination.empty() && !output.OpenForWrite(destination, true)))
    return {};
  if (!destination.empty() && CURL(destination).GetProtocol().empty())
    fs::permissions(fs::u8path(destination), PRIVATE_FILE);
  CDigest digest(CDigest::Type::SHA256);
  std::array<char, 65536> buffer;
  while (true)
  {
    const auto count = input.Read(buffer.data(), buffer.size());
    if (count < 0 || (count && !destination.empty() && output.Write(buffer.data(), count) != count))
      return {};
    if (!count)
      break;
    digest.Update(buffer.data(), count);
  }
  if (!destination.empty())
    output.Flush();
  return digest.Finalize();
}

bool Enumerate(const std::string& folder, std::vector<std::string>& names)
{
  CFileItemList entries;
  if (!XFILE::CDirectory::GetDirectory(
          folder, entries, "", XFILE::DIR_FLAG_BYPASS_CACHE | XFILE::DIR_FLAG_NO_FILE_DIRS))
    return false;
  for (const auto& entry : entries)
  {
    const auto name = URIUtils::GetFileName(entry->GetPath());
    if (!entry->m_bIsFolder && BackupName(name))
      names.push_back(name);
  }
  std::sort(names.rbegin(), names.rend());
  return true;
}
} // namespace

bool ValidFolder(const std::string& folder)
{
  const CURL url(folder);
  if (folder.empty() || XFILE::READ_ONLY_MEDIA::Protected(URIUtils::SubstitutePath(url), true) ||
      !url.GetUserName().empty() || !url.GetPassWord().empty() ||
      !url.GetDomain().empty() || !url.GetOptions().empty() || !url.GetProtocolOptions().empty())
    return false;
  if (url.IsProtocol("smb") || url.IsProtocol("nfs"))
    return !url.GetHostName().empty() && !url.GetFileName().empty();
  if (!url.GetProtocol().empty() || !fs::u8path(folder).is_absolute())
    return false;
  std::error_code ec;
  const auto path = fs::weakly_canonical(fs::u8path(folder), ec);
  if (ec)
    return false;
  for (const auto& excluded : {Profile(), fs::path(SLIDESHOW_FOLDER)})
  {
    const auto parent = fs::weakly_canonical(excluded, ec);
    if (ec || URIUtils::PathEquals(path.u8string(), parent.u8string(), true) ||
        URIUtils::PathHasParent(path.u8string(), parent.u8string()))
      return false;
  }
  return true;
}

std::unique_lock<std::mutex> TryLockStorage()
{
  return std::unique_lock<std::mutex>(storageMutex, std::try_to_lock);
}

std::vector<std::string> List(const std::string& folder)
{
  std::unique_lock lock(storageMutex);
  std::vector<std::string> names;
  if (ValidFolder(folder))
    Enumerate(folder, names);
  return names;
}

bool Create(const std::string& folder, const fs::path& slideshow)
try
{
  std::unique_lock lock(storageMutex);
  if (!ValidFolder(folder) || !XFILE::CDirectory::Exists(folder, false))
    return false;
  const auto root = Profile();
  if (fs::exists(root / ".coldi-pending"))
    return false;
  Scratch scratch(root / ".coldi-backup");
  if (!ValidState(root) || !Pack(root, scratch.path, slideshow))
    return false;

  using namespace std::chrono;
  const auto fraction = duration_cast<microseconds>(system_clock::now().time_since_epoch()).count();
  const auto prefix = StringUtils::Format(
      "Coldi-{}-{:06}-", CDateTime::GetUTCDateTime().GetAsSaveString(), fraction % 1000000);
  auto pending = URIUtils::AddFileToFolder(folder, prefix + "upload");
#ifndef TARGET_WINDOWS
  if (CURL(folder).GetProtocol().empty())
  {
    pending += ".XXXXXX";
    const int fd = mkstemp(pending.data());
    if (fd < 0)
      return false;
    close(fd);
  }
#endif
  const auto archive = (scratch.path / "archive").u8string();
  const auto digest = Transfer(archive, pending);
  const auto name = prefix + digest + ".coldi";
  const auto target = URIUtils::AddFileToFolder(folder, name);
  if (digest.empty() || digest != Transfer(pending) || !CFile::Rename(pending, target))
  {
    CFile::Delete(pending);
    return false;
  }

  // Never prune on a partial write, failed verification or stale directory listing.
  std::vector<std::string> names;
  if (!Enumerate(folder, names) || std::find(names.begin(), names.end(), name) == names.end())
    return false;
  for (size_t index = KEEP; index < names.size(); ++index)
    if (!CFile::Delete(URIUtils::AddFileToFolder(folder, names[index])))
      return false;
  return true;
}
catch (const std::exception&)
{
  return false;
}

namespace
{
// The Pi runs Kodi as root but Samba as nobody. Apply owner-only access while
// still inside private staging, before exposing any restored file to the share.
bool PrepareSlides(const fs::path& slides)
{
  if (!fs::exists(slides))
    return true;
#ifndef TARGET_WINDOWS
  struct passwd guest{};
  if (geteuid() == 0)
  {
    std::array<char, 16384> buffer;
    struct passwd* result = nullptr;
    if (getpwnam_r("nobody", &guest, buffer.data(), buffer.size(), &result) != 0 || !result)
      return false;
  }
#endif
  const auto prepare = [&](const fs::path& path)
  {
    if (fs::is_directory(path))
      fs::permissions(path, fs::perms::owner_all);
#ifndef TARGET_WINDOWS
    if (geteuid() == 0 && chown(path.c_str(), guest.pw_uid, guest.pw_gid) != 0)
      return false;
#endif
    return true;
  };
  for (const auto& entry : fs::recursive_directory_iterator(slides))
    if (!prepare(entry.path()))
      return false;
  return prepare(slides);
}
} // namespace

bool StageRestore(const std::string& folder, const std::string& filename)
try
{
  std::unique_lock lock(storageMutex);
  if (!ValidFolder(folder) || !BackupName(filename))
    return false;
  const auto root = Profile();
  Scratch scratch(root / ".coldi-backup");
  const auto archive = scratch.path / "archive";
  const auto digest = Transfer(URIUtils::AddFileToFolder(folder, filename), archive.u8string());
  if (digest.empty() || !StringUtils::EndsWith(filename, digest + ".coldi") ||
      !Unpack(archive, scratch.path / "new") || !PrepareSlides(scratch.path / "new/Slideshow"))
    return false;

  // Only validated complete data can become a pending restore. Leave running Kodi untouched.
  fs::rename(scratch.path / "new", root / ".coldi-pending");
  return true;
}
catch (const std::exception&)
{
  return false;
}

namespace
{
// Move appliance state as a unit, including any pre-existing transient files. Leave unrelated
// Kodi databases, add-ons, device provisioning, and media on disk.
void MoveState(const fs::path& from, const fs::path& to)
{
  fs::create_directories(to / "Database");
  for (const auto* name : SETTINGS)
    if (fs::exists(from / name))
      fs::rename(from / name, to / name);
  if (fs::exists(from / "appliance"))
    fs::rename(from / "appliance", to / "appliance");
  if (fs::exists(from / "Database"))
  {
    for (const auto& entry : fs::directory_iterator(from / "Database"))
    {
      const auto name = entry.path().filename();
      if (VideoDatabase(name.u8string(), true))
        fs::rename(entry.path(), to / "Database" / name);
    }
  }
}
} // namespace

bool ApplyPendingRestore(const fs::path& slideshow)
try
{
  const auto root = Profile();
  const auto pending = root / ".coldi-pending";
  const auto installing = root / ".coldi-installing";
  const auto previous = root / ".coldi-previous";
  // Two resumable phases. Atomic same-volume renames record progress so a process interruption
  // can never cause newly installed files to be mistaken for the previous profile on restart.
  if (fs::exists(pending))
  {
    if (fs::is_symlink(pending) || fs::is_symlink(root / "Database") || fs::is_symlink(previous) ||
        !ValidState(pending) || !fs::is_directory(pending / "Database"))
      return false;
    bool hasDatabase = false;
    for (const auto& file : fs::directory_iterator(pending / "Database"))
    {
      if (!VideoDatabase(file.path().filename().u8string(), false))
        continue;
      if (file.is_symlink() || !ValidDatabase(file.path()))
        return false;
      hasDatabase = true;
    }
    if (!hasDatabase)
      return false;
    // Old backups without a Slideshow tree must leave current photos alone.
    if (fs::exists(pending / "Slideshow"))
    {
      if (fs::is_symlink(slideshow) || fs::is_symlink(pending / "Slideshow"))
        return false;
      if (fs::exists(slideshow))
      {
        fs::create_directories(previous);
        fs::rename(slideshow, previous / "Slideshow");
      }
    }
    MoveState(root, previous);
    fs::rename(pending, installing);
  }
  if (fs::exists(installing))
  {
    if (fs::is_symlink(installing))
      return false;
    if (fs::exists(installing / "Slideshow"))
      fs::rename(installing / "Slideshow", slideshow);
    MoveState(installing, root);
    fs::remove_all(installing);
  }
  if (fs::exists(previous))
    fs::remove_all(previous);
  return true;
}
catch (const std::exception&)
{
  return false;
}
} // namespace KODI::APPLIANCE::BACKUP
