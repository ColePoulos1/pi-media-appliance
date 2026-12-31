set(SOURCES ApplicationBuiltins.cpp
            Builtins.cpp
            CECBuiltins.cpp
            GUIBuiltins.cpp
            GUIControlBuiltins.cpp
            GUIContainerBuiltins.cpp
            LibraryBuiltins.cpp
            OpticalBuiltins.cpp
            PictureBuiltins.cpp
            PlayerBuiltins.cpp
            ProfileBuiltins.cpp
            SkinBuiltins.cpp
            SystemBuiltins.cpp)

set(HEADERS ApplicationBuiltins.h
            Builtins.h
            CECBuiltins.h
            GUIBuiltins.h
            GUIContainerBuiltins.h
            GUIControlBuiltins.h
            LibraryBuiltins.h
            OpticalBuiltins.h
            PictureBuiltins.h
            PlayerBuiltins.h
            ProfileBuiltins.h
            SkinBuiltins.h
            SystemBuiltins.h)

core_add_library(interfaces_builtins)
