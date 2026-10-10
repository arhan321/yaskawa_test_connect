cmake_minimum_required(VERSION 3.10)

project(HelloYMConnect)

set(CMAKE_CXX_STANDARD 17)

add_library(YMConnect SHARED IMPORTED)

set_property(
    TARGET YMConnect
    PROPERTY IMPORTED_LOCATION
    "${CMAKE_SOURCE_DIR}/libYMConnect_D.so"
)

add_executable(
    HelloYMConnect
    HelloYMConnect.cpp
)

target_link_libraries(
    HelloYMConnect
    YMConnect
)