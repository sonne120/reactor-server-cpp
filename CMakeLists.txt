cmake_minimum_required(VERSION 3.21)
project(reactor_server_cpp VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(RS_BUILD_TESTS        "Build the GoogleTest suites"                        ON)
option(RS_ENABLE_SANITIZERS  "ASan + UBSan"                                       OFF)
option(RS_ENABLE_TSAN        "ThreadSanitizer (not together with ASan)"           OFF)
option(RS_WITH_LIBKQUEUE     "Linux only: build the kqueue poller via libkqueue"  OFF)

include(cmake/Warnings.cmake)
include(cmake/Dependencies.cmake)

add_subdirectory(src)
add_subdirectory(apps)

if(RS_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
