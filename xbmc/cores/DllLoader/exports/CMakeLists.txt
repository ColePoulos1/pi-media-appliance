set(SOURCES emu_dummy.cpp
            emu_msvcrt.cpp)

set(HEADERS emu_dummy.h
            emu_msvcrt.h)

core_add_library(dllexports)

add_options(C ALL_BUILDS "-fPIC")
add_library(wrapper OBJECT wrapper.c)

if(USE_LTO)
  add_custom_target(wrapper.def ALL ${CMAKE_NM} ${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/wrapper.dir/wrapper.c.o | grep __wrap | awk '{ printf(\"%s \", \$\$3) }' | sed \"s/^/${CMAKE_C_COMPILE_OPTIONS_IPO} /\" | sed \"s/___wrap_/__wrap_/g\" | sed \"s/__wrap_/-Wl,-wrap,/g\" > wrapper.def && test -s wrapper.def)
else()
  add_custom_target(wrapper.def ALL ${CMAKE_NM} ${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/wrapper.dir/wrapper.c.o | grep __wrap | awk '{ printf(\"%s \", \$\$3) }' | sed \"s/___wrap_/__wrap_/g\" | sed \"s/__wrap_/-Wl,-wrap,/g\" > wrapper.def && test -s wrapper.def)
endif()

set_target_properties(wrapper PROPERTIES FOLDER "Build Utilities")
set_target_properties(wrapper.def PROPERTIES FOLDER "Build Utilities")
add_dependencies(wrapper.def wrapper)
