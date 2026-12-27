set(SOURCES PeripheralBusApplication.cpp)

set(HEADERS PeripheralBusApplication.h)

if(TARGET CEC::CEC)
  list(APPEND SOURCES PeripheralBusCEC.cpp)
  list(APPEND HEADERS PeripheralBusCEC.h)
endif()

core_add_library(peripheral_bus_virtual)
