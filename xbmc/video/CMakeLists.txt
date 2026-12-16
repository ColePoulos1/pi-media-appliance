set(SOURCES AppliancePlayback.cpp
            ApplianceTorrent.cpp
            ApplianceWatch.cpp
            Bookmark.cpp
            ContextMenus.cpp
            GUIViewStateVideo.cpp
            PlayerController.cpp
            Teletext.cpp
            VideoChapterImageFileLoader.cpp
            VideoDatabase.cpp
            VideoDbUrl.cpp
            VideoEmbeddedImageFileLoader.cpp
            VideoGeneratedImageFileLoader.cpp
            VideoInfoDownloader.cpp
            VideoInfoScanner.cpp
            VideoInfoTag.cpp
            VideoItemArtworkHandler.cpp
            VideoLibraryQueue.cpp
            VideoThumbLoader.cpp
            VideoUtils.cpp
            ViewModeSettings.cpp)

set(HEADERS AppliancePlayback.h
            ApplianceTorrent.h
            ApplianceWatch.h
            Bookmark.h
            ContextMenus.h
            Episode.h
            GUIViewStateVideo.h
            PlayerController.h
            Teletext.h
            TeletextDefines.h
            VideoChapterImageFileLoader.h
            VideoDatabase.h
            VideoDbUrl.h
            VideoEmbeddedImageFileLoader.h
            VideoGeneratedImageFileLoader.h
            VideoInfoDownloader.h
            VideoInfoScanner.h
            VideoInfoTag.h
            VideoItemArtworkHandler.h
            VideoLibraryQueue.h
            VideoThumbLoader.h
            VideoUtils.h
            VideoManagerTypes.h
            ViewModeSettings.h)

core_add_library(video)
