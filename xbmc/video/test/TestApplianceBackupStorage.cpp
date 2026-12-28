/*
 *  Copyright (C) 2026 Team Kodi
 *  This file is part of Kodi - https://kodi.tv
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSES/README.md for more information.
 */

#include "URL.h"
#include "filesystem/Directory.h"
#include "filesystem/File.h"
#include "filesystem/ReadOnlyMedia.h"
#include "filesystem/SpecialProtocol.h"
#include "utils/Variant.h"
#include "utils/Digest.h"
#include "video/ApplianceBackupStorage.h"

#include <filesystem>
#include <fstream>
#include <memory>

#include <gtest/gtest.h>
#include <sqlite3.h>

namespace
{
namespace fs = std::filesystem;
using namespace KODI::APPLIANCE::BACKUP;
using KODI::UTILITY::CDigest;

std::string Read(const fs::path& path)
{
  std::ifstream input(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

class TestApplianceBackupStorage : public ::testing::Test
{
protected:
  const std::string original = CSpecialProtocol::TranslatePath("special://masterprofile/");
  const fs::path root = CSpecialProtocol::TranslatePath("special://temp/backup-test/");
  const fs::path profile = root / "profile";
  const fs::path slides = root / "Slideshow";
  const std::string folder = (root / "backups").u8string();
  const fs::path db = profile / "Database/MyVideos131.db";
  std::unique_ptr<sqlite3, decltype(&sqlite3_close)> connection{nullptr, sqlite3_close};

  void SetUp() override
  {
    fs::remove_all(root);
    fs::create_directories(folder);
    fs::create_directories(profile / "appliance/library/movies");
    fs::create_directories(profile / "Database");
    CSpecialProtocol::SetMasterProfilePath(profile.u8string());
    std::ofstream(profile / "guisettings.xml") << "<settings/>";
    std::ofstream(profile / "favourites.xml") << "<favourites><favourite/></favourites>";
    std::ofstream(profile / "passwords.xml") << "<passwords/>";
    std::ofstream(profile / "appliance/providers.json") << R"({"torboxKey":"synthetic"})";
    std::ofstream(profile / "appliance/library/movies/movie-tmdb-1.mkv");
    sqlite3* handle = nullptr;
    ASSERT_EQ(SQLITE_OK, sqlite3_open(db.u8string().c_str(), &handle));
    connection.reset(handle);
    ASSERT_EQ(SQLITE_OK, sqlite3_exec(handle,
                                     "PRAGMA journal_mode=WAL; CREATE TABLE files(idFile INTEGER);"
                                     "INSERT INTO files VALUES (42);",
                                     nullptr, nullptr, nullptr));
  }

  void TearDown() override
  {
    XFILE::READ_ONLY_MEDIA::SetFolders(profile.u8string(), CVariant{});
    connection.reset();
    CSpecialProtocol::SetMasterProfilePath(original);
    fs::remove_all(root);
  }
};

TEST_F(TestApplianceBackupStorage, MediaFoldersBlockMutationsAndBackupOverlap)
{
  using namespace XFILE;
  const auto media = fs::path(folder) / "movie.mkv";
  const auto target = (root / "elsewhere.mkv").u8string();
  std::ofstream(media) << "unchanged";
  std::ofstream(target) << "other";
  CVariant folders;
  folders[folder] = true;
  folders["smb://nas/Movies/"] = true;
  folders["nfs://nas/export/Shows/"] = true;
  READ_ONLY_MEDIA::SetFolders(profile.u8string(), folders);

  CFile file;
  EXPECT_TRUE(file.Open(media.u8string()));
  file.Close();
  EXPECT_FALSE(file.OpenForWrite(media.u8string(), true));
  EXPECT_FALSE(CFile::Copy(target, media.u8string()));
  EXPECT_FALSE(CFile::Delete(media.u8string()));
  EXPECT_FALSE(CFile::Rename(media.u8string(), target));
  EXPECT_FALSE(CFile::Rename(target, media.u8string()));
  EXPECT_FALSE(CDirectory::Create(folder + "/subdir"));
  EXPECT_FALSE(CDirectory::RemoveRecursive(root.u8string()));
  EXPECT_FALSE(ValidFolder(folder));
  EXPECT_FALSE(Create(folder, slides));
  EXPECT_FALSE(ValidFolder(folder + "/nested/"));
  EXPECT_TRUE(ValidFolder(folder + "-other"));
  EXPECT_EQ("unchanged", Read(media));
  EXPECT_EQ("other", Read(target));
#ifndef TARGET_WINDOWS
  fs::create_symlink(target, fs::path(folder) / "link-out");
  EXPECT_FALSE(CFile::Delete(folder + "/link-out"));
  fs::create_directory_symlink(folder, root / "link");
  EXPECT_FALSE(file.OpenForWrite((root / "link/new").u8string(), true));
#endif
  EXPECT_FALSE(ValidFolder("smb://NAS/MOVIES/Backups/"));
  EXPECT_TRUE(READ_ONLY_MEDIA::Protected(CURL("smb://viewer@NAS:445/movies/clip.mkv")));
  EXPECT_TRUE(READ_ONLY_MEDIA::Protected(CURL("smb://nas/other/%2e%2e/Movies/new")));
  EXPECT_TRUE(READ_ONLY_MEDIA::Protected(CURL("nfs://NAS/export/Shows/clip.mkv")));
  EXPECT_FALSE(READ_ONLY_MEDIA::Protected(CURL("nfs://nas/export/shows/clip.mkv")));
  EXPECT_TRUE(ValidFolder("smb://nas/Movies-old/"));
  READ_ONLY_MEDIA::SetFolders(profile.u8string(), CVariant{});
  EXPECT_TRUE(ValidFolder(folder));
}

TEST_F(TestApplianceBackupStorage, RestoresCommittedWALAndReplacesOnlyManagedDataOnRestart)
{
  ASSERT_TRUE(Create(folder, slides));
  const auto files = List(folder);
  ASSERT_EQ(1u, files.size());
#ifndef TARGET_WINDOWS
  EXPECT_EQ(fs::perms::owner_read | fs::perms::owner_write,
            fs::status(fs::path(folder) / files.front()).permissions());
#endif
  connection.reset();
  fs::remove(db);
  std::ofstream(db.u8string() + "-wal") << "obsolete";
  std::ofstream(profile / "appliance/folders.json") << "{}";
  std::ofstream(profile / "Database/Textures13.db") << "keep";
  std::ofstream(profile / "appliance/providers.json") << "{}";
  fs::remove(profile / "favourites.xml");
  fs::remove(profile / "passwords.xml");
  fs::remove_all(profile / "appliance/library");

  ASSERT_TRUE(StageRestore(folder, files.front()));
  EXPECT_EQ("{}", Read(profile / "appliance/providers.json"));
  ASSERT_TRUE(ApplyPendingRestore(slides));
  EXPECT_TRUE(ApplyPendingRestore(slides));
  EXPECT_FALSE(fs::exists(profile / "appliance/folders.json"));
  EXPECT_EQ("keep", Read(profile / "Database/Textures13.db"));
  EXPECT_EQ(R"({"torboxKey":"synthetic"})", Read(profile / "appliance/providers.json"));
  EXPECT_EQ("<favourites><favourite/></favourites>", Read(profile / "favourites.xml"));
  EXPECT_EQ("<passwords/>", Read(profile / "passwords.xml"));
  EXPECT_TRUE(fs::exists(profile / "appliance/library/movies/movie-tmdb-1.mkv"));
  sqlite3* handle = nullptr;
  ASSERT_EQ(SQLITE_OK, sqlite3_open(db.u8string().c_str(), &handle));
  connection.reset(handle);
  sqlite3_stmt* statement = nullptr;
  ASSERT_EQ(SQLITE_OK,
            sqlite3_prepare_v2(handle, "SELECT idFile FROM files", -1, &statement, nullptr));
  EXPECT_EQ(SQLITE_ROW, sqlite3_step(statement));
  EXPECT_EQ(42, sqlite3_column_int(statement, 0));
  sqlite3_finalize(statement);
}

TEST_F(TestApplianceBackupStorage, RestoresTheWholeSlideshowOnlyOnRestart)
{
  fs::create_directories(slides / "Holiday/Empty");
  std::ofstream(slides / "One photo.jpg") << "first";
  std::ofstream(slides / "Holiday/冬.png") << "second";
#ifndef TARGET_WINDOWS
  fs::create_symlink(profile / "passwords.xml", slides / "link.jpg");
  fs::create_directory_symlink(profile, slides / "link");
#endif
  ASSERT_TRUE(Create(folder, slides));
  const auto files = List(folder);
  ASSERT_EQ(1u, files.size());
  connection.reset();
  fs::remove_all(slides);
  fs::create_directory(slides);
  std::ofstream(slides / "new.jpg") << "new";
  ASSERT_TRUE(StageRestore(folder, files.front()));
  EXPECT_EQ("new", Read(slides / "new.jpg"));
  ASSERT_TRUE(ApplyPendingRestore(slides));
  ASSERT_TRUE(ApplyPendingRestore(slides));
  EXPECT_FALSE(fs::exists(slides / "new.jpg"));
  EXPECT_FALSE(fs::exists(slides / "link.jpg"));
  EXPECT_FALSE(fs::exists(slides / "link"));
  EXPECT_EQ("first", Read(slides / "One photo.jpg"));
  EXPECT_EQ("second", Read(slides / "Holiday/冬.png"));
  EXPECT_TRUE(fs::is_directory(slides / "Holiday/Empty"));
#ifndef TARGET_WINDOWS
  EXPECT_EQ(fs::perms::owner_all, fs::status(slides / "Holiday").permissions());
  EXPECT_EQ(fs::perms::owner_read | fs::perms::owner_write,
            fs::status(slides / "One photo.jpg").permissions());
#endif
}

TEST_F(TestApplianceBackupStorage, RejectsSlideshowPathsOutsideTheShare)
{
  ASSERT_TRUE(Create(folder, slides));
  const auto files = List(folder);
  ASSERT_EQ(1u, files.size());
  auto data = Read(fs::path(folder) / files.front());
  data.resize(data.size() - 4); // Remove END and inject paths into an otherwise valid archive.
  for (const auto* path : {"../outside", "/escape", "bad/../../outside", "..\\outside"})
  {
    const auto modified = data + "1 Slideshow/" + path + "\nxEND\n";
    const auto name = files.front().substr(0, 29) +
                      CDigest::Calculate(CDigest::Type::SHA256, modified) + ".coldi";
    std::ofstream(fs::path(folder) / name, std::ios::binary) << modified;
    EXPECT_FALSE(StageRestore(folder, name)) << path;
    EXPECT_FALSE(fs::exists(profile / ".coldi-pending"));
  }
}

TEST_F(TestApplianceBackupStorage, KeepsFiveAndRejectsDamagedOrUnsafeBackups)
{
  const auto unrelated = fs::path(folder) / "other.coldi";
  std::ofstream(unrelated) << "keep";
  for (int n = 0; n < 6; ++n)
    ASSERT_TRUE(Create(folder, slides));
  const auto files = List(folder);
  ASSERT_EQ(5u, files.size());
  EXPECT_EQ("keep", Read(unrelated));
  EXPECT_FALSE(StageRestore(folder, "../" + files.front()));

  const auto file = fs::path(folder) / files.front();
  std::ofstream(file, std::ios::app) << "damaged";
  EXPECT_FALSE(StageRestore(folder, files.front()));
  for (const std::string& invalid :
       {std::string("1 ../escape\nx"), std::string("1 Database/MyVideos131.db\nx")})
  {
    const auto data = "Coldi 1\n" + invalid + "END\n";
    const auto name = files.front().substr(0, 29) +
                      CDigest::Calculate(CDigest::Type::SHA256, data) + ".coldi";
    std::ofstream(fs::path(folder) / name, std::ios::binary) << data;
    EXPECT_FALSE(StageRestore(folder, name));
  }
  EXPECT_TRUE(ApplyPendingRestore(slides));
  EXPECT_FALSE(fs::exists(profile / ".coldi-pending"));
  EXPECT_EQ(R"({"torboxKey":"synthetic"})", Read(profile / "appliance/providers.json"));
}

TEST_F(TestApplianceBackupStorage, RestoresLegacyLocalOnlyWithoutAnAccountFile)
{
  fs::remove(profile / "appliance/providers.json");
  std::ofstream(profile / "guisettings.xml")
      << R"(<settings><setting id="appliance.localonly">true</setting></settings>)";
  ASSERT_TRUE(Create(folder, slides));
  const auto files = List(folder);
  ASSERT_EQ(1u, files.size());
  connection.reset();
  std::ofstream(profile / "appliance/providers.json") << "{}";
  ASSERT_TRUE(StageRestore(folder, files.front()));
  fs::create_directory(slides);
  std::ofstream(slides / "keep.jpg") << "original";
  ASSERT_TRUE(ApplyPendingRestore(slides));
  EXPECT_EQ("original", Read(slides / "keep.jpg"));
  EXPECT_FALSE(fs::exists(profile / "appliance/providers.json"));
}

TEST_F(TestApplianceBackupStorage, BadSettingsDoNotDisplaceExistingBackups)
{
  ASSERT_TRUE(Create(folder, slides));
  const auto files = List(folder);
  std::ofstream(profile / "guisettings.xml") << "<broken>";
  EXPECT_FALSE(Create(folder, slides));
  EXPECT_EQ(files, List(folder));
}

TEST_F(TestApplianceBackupStorage, RequiresPrivateFolder)
{
  EXPECT_TRUE(ValidFolder(folder));
  EXPECT_TRUE(ValidFolder("smb://example.invalid/backups/"));
  EXPECT_TRUE(ValidFolder("nfs://example.invalid/backups/"));
  EXPECT_FALSE(ValidFolder("smb://viewer:secret@example.invalid/backups/"));
  EXPECT_FALSE(ValidFolder("https://example.invalid/backups/"));
  EXPECT_FALSE(ValidFolder("relative/"));
  EXPECT_FALSE(ValidFolder("/storage/Slideshow/backups/"));
  EXPECT_FALSE(ValidFolder(profile.u8string()));
  EXPECT_FALSE(ValidFolder((profile / "appliance").u8string()));
}
} // namespace
