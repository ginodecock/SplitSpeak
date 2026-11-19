# file-format: 1.0.0
if(CMAKE_BUILD_TYPE STREQUAL "release_GCC_NUCLEO-C5A3ZG")
  target_sources(${CMAKE_PROJECT_NAME} PRIVATE ${CMAKE_SOURCE_DIR}/./app_init.c ${CMAKE_SOURCE_DIR}/./main.c ${CMAKE_SOURCE_DIR}/./app_init.h ${CMAKE_SOURCE_DIR}/./main.h ${CMAKE_SOURCE_DIR}/./app_config.h ${CMAKE_SOURCE_DIR}/./app_logger.h ${CMAKE_SOURCE_DIR}/./app_lwip.h ${CMAKE_SOURCE_DIR}/./app_sntp_client.h ${CMAKE_SOURCE_DIR}/./app_splitspeak.h ${CMAKE_SOURCE_DIR}/./app_logger.c ${CMAKE_SOURCE_DIR}/./app_lwip.c ${CMAKE_SOURCE_DIR}/./app_sntp_client.c ${CMAKE_SOURCE_DIR}/./app_splitspeak.c)
elseif(CMAKE_BUILD_TYPE STREQUAL "debug_GCC_NUCLEO-C5A3ZG")
  target_sources(${CMAKE_PROJECT_NAME} PRIVATE ${CMAKE_SOURCE_DIR}/./app_init.c ${CMAKE_SOURCE_DIR}/./main.c ${CMAKE_SOURCE_DIR}/./app_init.h ${CMAKE_SOURCE_DIR}/./main.h ${CMAKE_SOURCE_DIR}/./app_config.h ${CMAKE_SOURCE_DIR}/./app_logger.h ${CMAKE_SOURCE_DIR}/./app_lwip.h ${CMAKE_SOURCE_DIR}/./app_sntp_client.h ${CMAKE_SOURCE_DIR}/./app_splitspeak.h ${CMAKE_SOURCE_DIR}/./app_logger.c ${CMAKE_SOURCE_DIR}/./app_lwip.c ${CMAKE_SOURCE_DIR}/./app_sntp_client.c ${CMAKE_SOURCE_DIR}/./app_splitspeak.c)
endif()
