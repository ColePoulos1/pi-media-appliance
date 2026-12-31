// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "utils/Variant.h"

#include <chrono>
#include <map>
#include <random>
#include <string>

namespace KODI::APPLIANCE
{
// Persist wall time, but use a steady timer while Kodi is running.
class CatalogCache
{
public:
  using Seconds = std::chrono::seconds;
  using Rows = std::map<int, CVariant>;
  using Routes = std::map<int, std::string>;

  explicit CatalogCache(unsigned seed = std::random_device{}()) : m_random(seed) {}
  Seconds Restore(const std::string& path, const Routes& routes, Rows& rows, int64_t now);
  Seconds Save(const std::string& path, const Routes& routes, const Rows& rows,
               int64_t now, Seconds retry);

private:
  std::mt19937 m_random;
};
} // namespace KODI::APPLIANCE
