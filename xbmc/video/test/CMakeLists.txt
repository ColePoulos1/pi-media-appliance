set(SOURCES TestApplianceBackupStorage.cpp
            TestApplianceCatalogCache.cpp
            TestAppliancePlayback.cpp
            TestApplianceTrailerResolver.cpp
            TestRecommendationRanking.cpp
            TestRecommendationService.cpp
            TestStacks.cpp
            TestVideoInfoScanner.cpp)

core_add_test_library(video_test)
