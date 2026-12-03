cmake_minimum_required(VERSION 3.14)
project(gibbon LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()

# Header-only library
add_library(gibbon INTERFACE)
target_include_directories(gibbon INTERFACE
  ${CMAKE_CURRENT_SOURCE_DIR}/include
)

find_package(ZLIB REQUIRED)

add_executable(test-fcbench src/test-fcbench.cpp)

target_link_libraries(test-fcbench
  PRIVATE
    gibbon
    ZLIB::ZLIB
)

add_executable(test-fcbench-write src/test-fcbench-write.cpp)
target_link_libraries(test-fcbench-write PRIVATE gibbon ZLIB::ZLIB)


if(NOT MSVC)
  target_compile_options(test-fcbench PRIVATE -Wall -Wextra)
endif()
