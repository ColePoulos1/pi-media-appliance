set(SOURCES dll.cpp
            DllLoaderContainer.cpp
            LibraryLoader.cpp)

set(HEADERS dll.h
            DllLoaderContainer.h
            LibraryLoader.h)

list(APPEND SOURCES SoLoader.cpp)
list(APPEND HEADERS SoLoader.h)

add_definitions(-DAPI_DEBUG)

core_add_library(dllloader)
