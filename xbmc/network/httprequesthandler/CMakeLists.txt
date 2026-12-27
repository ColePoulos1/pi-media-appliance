if(MICROHTTPD_FOUND)
  set(SOURCES HTTPFileHandler.cpp
              HTTPImageHandler.cpp
              HTTPImageTransformationHandler.cpp
              HTTPJsonRpcHandler.cpp
              HTTPRequestHandlerUtils.cpp
              HTTPVfsHandler.cpp
              IHTTPRequestHandler.cpp)

  set(HEADERS HTTPFileHandler.h
              HTTPImageHandler.h
              HTTPImageTransformationHandler.h
              HTTPJsonRpcHandler.h
              HTTPRequestHandlerUtils.h
              HTTPVfsHandler.h
              IHTTPRequestHandler.h)

  core_add_library(network_httprequesthandlers)
endif()
