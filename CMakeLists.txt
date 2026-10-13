
cmake_minimum_required(VERSION 3.16)

# ============================================================
# RMS YASKAWA - YMCONNECT C++ COLLECTOR
# C++17 | Boost.JSON | libcurl | WSL Ubuntu
# ============================================================

project(RMS_Yaskawa_Collector LANGUAGES CXX)

# ============================================================
# 1. C++ CONFIGURATION
# ============================================================

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# ============================================================
# 2. YMCONNECT SDK
# ============================================================

set(YMCONNECT_DIR "${CMAKE_CURRENT_SOURCE_DIR}")

if(EXISTS "${YMCONNECT_DIR}/libYMConnect.so")
    set(YMCONNECT_LIBRARY
        "${YMCONNECT_DIR}/libYMConnect.so"
    )
elseif(EXISTS "${YMCONNECT_DIR}/libYMConnect_D.so")
    set(YMCONNECT_LIBRARY
        "${YMCONNECT_DIR}/libYMConnect_D.so"
    )
else()
    message(FATAL_ERROR
        "YMConnect SDK library not found!"
    )
endif()

if(NOT EXISTS "${YMCONNECT_DIR}/YMConnect.h")
    message(FATAL_ERROR
        "YMConnect.h not found!"
    )
endif()

add_library(YMConnect SHARED IMPORTED GLOBAL)

set_target_properties(YMConnect PROPERTIES
    IMPORTED_LOCATION "${YMCONNECT_LIBRARY}"
)

# ============================================================
# 3. BOOST.JSON
# ============================================================

# HelloYMConnect.cpp uses boost/json/src.hpp.
# This includes the Boost.JSON implementation in the
# single C++ source file.

find_path(BOOST_JSON_INCLUDE_DIR
    NAMES boost/json/src.hpp
)

if(NOT BOOST_JSON_INCLUDE_DIR)
    message(FATAL_ERROR
        "Boost.JSON headers not found! Install libboost-json-dev."
    )
endif()

message(STATUS
    "Boost.JSON found: ${BOOST_JSON_INCLUDE_DIR}"
)

# ============================================================
# 4. LIBCURL
# ============================================================

find_package(PkgConfig REQUIRED)

pkg_check_modules(LIBCURL REQUIRED
    IMPORTED_TARGET libcurl
)

# ============================================================
# 5. THREAD SUPPORT
# ============================================================

find_package(Threads REQUIRED)

# ============================================================
# 6. MAIN EXECUTABLE
# ============================================================

add_executable(RMSCollector
    HelloYMConnect.cpp
)

# Output executable name:
# build/HelloYMConnect

set_target_properties(RMSCollector PROPERTIES
    OUTPUT_NAME "HelloYMConnect"
)

# ============================================================
# 7. INCLUDE DIRECTORIES
# ============================================================

target_include_directories(RMSCollector PRIVATE
    "${YMCONNECT_DIR}"
    "${BOOST_JSON_INCLUDE_DIR}"
)

# ============================================================
# 8. LINK LIBRARIES
# ============================================================

target_link_libraries(RMSCollector PRIVATE
    YMConnect
    PkgConfig::LIBCURL
    Threads::Threads
)

# Boost.JSON is compiled from boost/json/src.hpp
# inside HelloYMConnect.cpp, so no separate
# Boost::json link target is required.

# ============================================================
# 9. COMPILER OPTIONS
# ============================================================

target_compile_options(RMSCollector PRIVATE
    -Wall
    -Wextra
    -Wpedantic
)

# ============================================================
# 10. RUNTIME LIBRARY PATH
# ============================================================

# Executable is inside build/.
# YMConnect .so is in the parent source directory.

set_target_properties(RMSCollector PROPERTIES
    BUILD_RPATH "$ORIGIN/.."
    INSTALL_RPATH "$ORIGIN/.."
)

# ============================================================
# 11. BUILD INFORMATION
# ============================================================

message(STATUS "===================================")
message(STATUS "RMS YASKAWA C++ COLLECTOR")
message(STATUS "===================================")
message(STATUS "C++ Standard : C++17")
message(STATUS "YMConnect    : ${YMCONNECT_LIBRARY}")
message(STATUS "Boost.JSON   : ${BOOST_JSON_INCLUDE_DIR}")
message(STATUS "libcurl      : ${LIBCURL_VERSION}")
message(STATUS "Executable   : HelloYMConnect")
message(STATUS "===================================")
