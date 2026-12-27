set(SOURCES Addon.cpp
            AddonBuilder.cpp
            AddonManager.cpp
            AddonSystemSettings.cpp
            AddonVersion.cpp
            GameResource.cpp
            ImageResource.cpp
            LanguageResource.cpp
            PluginSource.cpp
            Scraper.cpp
            Skin.cpp
            Visualization.cpp)

set(HEADERS Addon.h
            AddonBuilder.h
            AddonEvents.h
            AddonRepoInfo.h
            AddonManager.h
            AddonProvider.h
            AddonSystemSettings.h
            AddonVersion.h
            GameResource.h
            IAddon.h
            IAddonManagerCallback.h
            ImageResource.h
            LanguageResource.h
            PluginSource.h
            Resource.h
            Scraper.h
            Skin.h
            Visualization.h)

core_add_library(addons)
