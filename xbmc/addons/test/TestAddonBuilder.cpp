/*
 *  Copyright (C) 2016-2018 Team Kodi
 *  This file is part of Kodi - https://kodi.tv
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSES/README.md for more information.
 */

#include "addons/AddonBuilder.h"
#include "addons/LanguageResource.h"
#include "addons/addoninfo/AddonInfo.h"
#include "addons/AddonManager.h"
#include "addons/Scraper.h"
#include "addons/addoninfo/AddonType.h"

#include <gtest/gtest.h>

using namespace ADDON;


class TestAddonBuilder : public ::testing::Test
{
protected:
  TestAddonBuilder() = default;
};

TEST_F(TestAddonBuilder, ShouldFailWhenEmpty)
{
  EXPECT_EQ(nullptr, CAddonBuilder::Generate(nullptr, AddonType::UNKNOWN));
}

TEST_F(TestAddonBuilder, ApplianceResourcesAreFixed)
{
  CAddonMgr resources;
  ASSERT_TRUE(resources.Init());
  VECADDONS all;
  ASSERT_TRUE(resources.GetAddons(all, AddonType::UNKNOWN));
  EXPECT_EQ(6u, all.size());
  for (const auto& resource : all)
  {
    ASSERT_NE(nullptr, resource);
    EXPECT_FALSE(resource->IsBinary());
    EXPECT_EQ(0u, resource->Path().find("special://xbmc/media/"));
  }

  AddonPtr resource;
  ASSERT_TRUE(resources.GetAddon("resource.language.en_gb", resource, OnlyEnabled::CHOICE_YES));
  const auto language = std::dynamic_pointer_cast<CLanguageResource>(resource);
  ASSERT_NE(nullptr, language);
  EXPECT_EQ("special://xbmc/media/english/strings.po", language->GetFullPath("strings.po"));
  EXPECT_TRUE(resources.HasType("skin.estuary", AddonType::SKIN));
  EXPECT_FALSE(resources.HasType("skin.estuary", AddonType::PLUGIN));
  EXPECT_FALSE(resources.IsAddonInstalled("service.libreelec.settings"));
  EXPECT_FALSE(resources.IsAddonInstalled("xbmc.python"));
  EXPECT_FALSE(resources.HasAddons(AddonType::REPOSITORY));
  EXPECT_FALSE(resources.HasAddons(AddonType::SERVICE));
  EXPECT_FALSE(resources.HasAddons(AddonType::INPUTSTREAM));
}

TEST_F(TestAddonBuilder, LocalMetadataSupportsMoviesAndEpisodes)
{
  CAddonMgr resources;
  ASSERT_TRUE(resources.Init());
  for (auto type : {AddonType::SCRAPER_MOVIES, AddonType::SCRAPER_TVSHOWS})
  {
    AddonPtr scraper;
    ASSERT_TRUE(resources.GetAddon("metadata.local", scraper, type, OnlyEnabled::CHOICE_YES));
    ASSERT_NE(nullptr, std::dynamic_pointer_cast<CScraper>(scraper));
    EXPECT_EQ(type, scraper->Type());
    EXPECT_EQ("special://xbmc/media/metadata/local.xml", scraper->LibPath());
  }
}
