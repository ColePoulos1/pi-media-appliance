// SPDX-License-Identifier: GPL-2.0-or-later
#include "filesystem/SpecialProtocol.h"
#include "video/ApplianceCatalogCache.h"
#include "video/ApplianceState.h"

#include <filesystem>
#include <set>

#include <gtest/gtest.h>

using namespace KODI::APPLIANCE;
using namespace std::chrono_literals;

TEST(TestApplianceCatalogCache, PopulationAndRestarts)
{
  const auto path = CSpecialProtocol::TranslatePath("special://temp/home-cache-test.json");
  std::filesystem::remove(path);
  const CatalogCache::Routes routes{{24, "/movies"}, {25, "/shows"}};
  CatalogCache::Rows rows, restored;
  rows[24]["results"].push_back(42u);
  rows[25]["results"] = CVariant::VariantTypeArray;
  constexpr int64_t now = 1800000000;
  EXPECT_EQ(0s, CatalogCache(0).Restore(path, routes, restored, now));

  std::set<int64_t> refreshes, restarts;
  int64_t sum = 0;
  for (unsigned i = 0; i < 100; ++i)
  {
    CatalogCache device(i);
    const auto interval = device.Save(path, routes, rows, now, 0s);
    ASSERT_GE(interval, 690min);
    ASSERT_LE(interval, 750min);
    refreshes.insert(interval.count());
    sum += interval.count();
    CatalogCache reboot(i + 100);
    ASSERT_EQ(interval - 10s, reboot.Restore(path, routes, restored, now + 10));
    ASSERT_EQ(rows, restored);
    const auto overdue = now + interval.count() + 1;
    const auto delay = reboot.Restore(path, routes, restored, overdue);
    ASSERT_GE(delay, 1min);
    ASSERT_LE(delay, 10min);
    restarts.insert(delay.count());
    ASSERT_EQ(delay - 1s, device.Restore(path, routes, restored, overdue + 1));
    ASSERT_EQ(rows, restored);
  }
  EXPECT_GT(refreshes.size(), 90u);
  EXPECT_GT(restarts.size(), 75u);
  EXPECT_NEAR(sum / 100.0, 43200, 360);
  CatalogCache cache(1);
  EXPECT_EQ(15s, cache.Save(path, routes, rows, now, 15s));
  EXPECT_EQ(10s, cache.Restore(path, routes, restored, now + 5));
  EXPECT_EQ(rows, restored);
  ASSERT_TRUE(WriteState(path, "invalid json"));
  EXPECT_EQ(0s, cache.Restore(path, routes, restored, now));
  EXPECT_TRUE(restored.empty());
  std::filesystem::remove(path);
}
