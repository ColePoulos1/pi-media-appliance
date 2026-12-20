// SPDX-License-Identifier: GPL-2.0-or-later
#include "ReadOnlyMedia.h"

#include "SpecialProtocol.h"
#include "URL.h"
#include "utils/StringUtils.h"
#include "utils/URIUtils.h"
#include "utils/Variant.h"

#include <filesystem>
#include <map>
#include <mutex>
#include <vector>

namespace XFILE::READ_ONLY_MEDIA
{
namespace
{
std::mutex rootsMutex;
std::map<std::string, std::vector<std::string>> roots;

// Compare whole components. Never contact a NAS to decide whether a write is allowed.
std::string Key(const CURL& url, std::string* lexical = nullptr)
{
  std::string key;
  if (url.IsProtocol("smb") || url.IsProtocol("nfs"))
  {
    std::string host = url.GetHostName();
    StringUtils::ToLower(host);
    std::string path = CURL::Decode(url.GetFileName());
    if (url.IsProtocol("smb"))
    {
      StringUtils::Replace(path, '\\', '/');
      StringUtils::ToLower(path);
    }
    StringUtils::TrimLeft(path, "/");
    // Normalize within the host, ignoring credentials, port and URL options.
    key = url.GetProtocol() + "://" + host + URIUtils::GetRealPath("/" + path);
  }
  else
  {
    const auto path = CSpecialProtocol::TranslatePath(url.Get());
    if (path.empty() || !CURL(path).GetProtocol().empty())
      return {};
    namespace fs = std::filesystem;
    std::error_code ec;
    const auto absolute = fs::absolute(fs::u8path(path), ec);
    if (ec)
      return {};
    if (lexical)
    {
      *lexical = absolute.lexically_normal().generic_u8string();
      if (!lexical->empty() && lexical->back() != '/')
        *lexical += '/';
    }
    const auto resolved = fs::weakly_canonical(absolute, ec);
    key = (ec ? absolute.lexically_normal() : resolved).generic_u8string();
  }
  if (!key.empty() && key.back() != '/')
    key += '/';
  return key;
}

bool Within(const std::string& path, const std::string& root)
{
  return !root.empty() && StringUtils::StartsWith(path, root);
}
} // namespace

void SetFolders(const std::string& profileRoot, const CVariant& folders)
{
  std::vector<std::string> paths;
  for (auto it = folders.begin_map(); it != folders.end_map(); ++it)
  {
    std::string lexical;
    const auto path = Key(URIUtils::SubstitutePath(CURL(it->first)), &lexical);
    if (!lexical.empty() && lexical != path)
      paths.push_back(lexical);
    if (!path.empty())
      paths.push_back(path);
  }

  const auto profile = Key(CURL(profileRoot));
  std::lock_guard lock(rootsMutex);
  if (paths.empty())
    roots.erase(profile);
  else
    roots[profile] = std::move(paths);
}

bool Protected(const CURL& url, bool includeAncestors)
{
  {
    std::lock_guard lock(rootsMutex);
    if (roots.empty())
      return false;
  }
  // Resolve special paths and local symlinks outside the lock.
  // Keep the spelling too. Deleting a symlink inside a source mutates the
  // source even if its target lives elsewhere.
  std::string lexical;
  const auto path = Key(url, &lexical);
  if (path.empty())
    return false;
  std::lock_guard lock(rootsMutex);
  for (const auto& profile : roots)
    for (const auto& root : profile.second)
      if (Within(path, root) || Within(lexical, root) ||
          (includeAncestors && (Within(root, path) || Within(root, lexical))))
        return true;
  return false;
}

bool Overlap(const std::string& first, const std::string& second)
{
  const auto a = Key(URIUtils::SubstitutePath(CURL(first)));
  const auto b = Key(URIUtils::SubstitutePath(CURL(second)));
  return Within(a, b) || Within(b, a);
}
} // namespace XFILE::READ_ONLY_MEDIA
