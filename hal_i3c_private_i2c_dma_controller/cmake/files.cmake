# file-format: 1.0.0
if(CMAKE_BUILD_TYPE STREQUAL "release_GCC_NUCLEO-C5A3ZG")
  target_sources(${CMAKE_PROJECT_NAME} PRIVATE ${CMAKE_SOURCE_DIR}/./app_init.c ${CMAKE_SOURCE_DIR}/./main.c ${CMAKE_SOURCE_DIR}/./example.h ${CMAKE_SOURCE_DIR}/./main.h)
elseif(CMAKE_BUILD_TYPE STREQUAL "debug_GCC_NUCLEO-C5A3ZG")
  target_sources(${CMAKE_PROJECT_NAME} PRIVATE ${CMAKE_SOURCE_DIR}/./app_init.c ${CMAKE_SOURCE_DIR}/./main.c ${CMAKE_SOURCE_DIR}/./example.h ${CMAKE_SOURCE_DIR}/./main.h)
endif()
