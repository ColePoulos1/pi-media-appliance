// SPDX-License-Identifier: GPL-2.0-or-later
#include "ApplianceCatalogCache.h"

#include "ApplianceState.h"
#include "utils/JSONVariantWriter.h"

namespace KODI::APPLIANCE
{
namespace
{
constexpr int MIN_INTERVAL = 690 * 60;
constexpr int MAX_INTERVAL = 750 * 60;

void Persist(const std::string& path, const CVariant& cache)
{
  std::string data;
  if (CJSONVariantWriter::Write(cache, data, true))
    WriteState(path, data, true);
}
} // namespace

CatalogCache::Seconds CatalogCache::Restore(const std::string& path, const Routes& routes,
                                           Rows& rows, int64_t now)
{
  rows.clear();
  const auto cache = ReadJson(path);
  for (const auto& [control, route] : routes)
  {
    const auto& page = cache["feeds"][route];
    if (page["results"].isArray())
      rows.emplace(control, page);
  }
  if (rows.empty())
    return Seconds::zero();

  const auto deadline = cache["deadline"].asInteger();
  if (deadline > now && deadline <= now + MAX_INTERVAL && rows.size() == routes.size())
    return Seconds(deadline - now);

  // A second restart during the startup delay must keep the chosen deadline.
  const auto stagger = cache["startup"].asInteger();
  if (stagger > now && stagger <= now + 600)
    return Seconds(stagger - now);
  const Seconds delay(std::uniform_int_distribution<int>(60, 600)(m_random));
  auto pending = cache;
  pending["startup"] = now + delay.count();
  Persist(path, pending);
  return delay;
}

CatalogCache::Seconds CatalogCache::Save(const std::string& path, const Routes& routes,
                                        const Rows& rows, int64_t now, Seconds retry)
{
  const Seconds delay = retry.count() > 0 ? retry :
      Seconds(std::uniform_int_distribution<int>(MIN_INTERVAL, MAX_INTERVAL)(m_random));
  if (!rows.empty())
  {
    CVariant cache;
    cache["deadline"] = now + delay.count();
    for (const auto& [control, route] : routes)
      if (const auto it = rows.find(control); it != rows.end())
        cache["feeds"][route] = it->second;
    Persist(path, cache);
  }
  return delay;
}
} // namespace KODI::APPLIANCE
