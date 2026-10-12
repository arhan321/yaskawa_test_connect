cmake_minimum_required(VERSION 3.16)
project(RMS_Yaskawa_Collector LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Use the SDK binary supplied by Yaskawa in this source directory.
# Do not distribute the proprietary SDK library in the collector package.
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/libYMConnect.so")
    set(YMCONNECT_LIBRARY "${CMAKE_CURRENT_SOURCE_DIR}/libYMConnect.so")
elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/libYMConnect_D.so")
    set(YMCONNECT_LIBRARY "${CMAKE_CURRENT_SOURCE_DIR}/libYMConnect_D.so")
else()
    message(FATAL_ERROR "Copy libYMConnect.so (or libYMConnect_D.so) into this directory")
endif()
if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/YMConnect.h")
    message(FATAL_ERROR "Copy YMConnect.h into this directory")
endif()

add_library(YMConnect SHARED IMPORTED GLOBAL)
set_target_properties(YMConnect PROPERTIES IMPORTED_LOCATION "${YMCONNECT_LIBRARY}")
add_executable(RMSCollector HelloYMConnect.cpp)
target_include_directories(RMSCollector PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_options(RMSCollector PRIVATE -Wall -Wextra -Wpedantic)
target_link_libraries(RMSCollector PRIVATE YMConnect)
set_target_properties(RMSCollector PROPERTIES BUILD_RPATH "${CMAKE_CURRENT_SOURCE_DIR}")
