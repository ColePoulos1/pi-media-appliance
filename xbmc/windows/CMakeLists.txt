set(SOURCES GUIMediaWindow.cpp
            GUIWindowDebugInfo.cpp
            GUIWindowHome.cpp
            GUIWindowLoginScreen.cpp
            GUIWindowPointer.cpp
            GUIWindowScreensaverDim.cpp
            GUIWindowSplash.cpp
            GUIWindowStartup.cpp)

set(HEADERS AppliancePosterLayout.h
            ApplianceSlideshow.h
            GUIMediaWindow.h
            GUIWindowDebugInfo.h
            GUIWindowHome.h
            GUIWindowLoginScreen.h
            GUIWindowPointer.h
            GUIWindowScreensaverDim.h
            GUIWindowSplash.h
            GUIWindowStartup.h)

if(TARGET DBus::DBus)
  list(APPEND SOURCES ApplianceNetworkSettings.cpp)
  list(APPEND HEADERS ApplianceNetworkSettings.h)
endif()

core_add_library(windows)
