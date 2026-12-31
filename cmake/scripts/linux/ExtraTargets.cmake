add_executable(kodi-send ${CMAKE_SOURCE_DIR}/tools/EventClients/Clients/KodiSend/kodi-send.cpp)

# xrandr
if(TARGET X::X AND TARGET XRandR::XRandR)
  find_package(X QUIET)
  find_package(XRandR QUIET)
  add_executable(${APP_NAME_LC}-xrandr ${CMAKE_SOURCE_DIR}/xbmc-xrandr.c)
  target_link_libraries(${APP_NAME_LC}-xrandr ${SYSTEM_LDFLAGS} X::X m XRandR::XRandR)
endif()
