cmake_minimum_required(VERSION 3.14)
project(mix_piece_sim_piece LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(ZLIB REQUIRED)
find_path(ZSTD_INCLUDE_DIR zstd.h)
find_library(ZSTD_LIBRARY NAMES zstd)
if(NOT ZSTD_INCLUDE_DIR OR NOT ZSTD_LIBRARY)
  message(FATAL_ERROR "libzstd not found (Debian/Ubuntu: apt install libzstd-dev)")
endif()

add_library(mixpiece STATIC src/sim_piece.cpp src/mix_piece.cpp)
target_include_directories(mixpiece PUBLIC include PRIVATE src ${ZSTD_INCLUDE_DIR})
target_link_libraries(mixpiece PUBLIC ${ZSTD_LIBRARY})
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  # no fused multiply-add: keep results identical to Java's strict IEEE-754 arithmetic
  target_compile_options(mixpiece PRIVATE -ffp-contract=off -Wall -Wextra)
endif()

add_executable(test_pla test/test_pla.cpp)
target_include_directories(test_pla PRIVATE test)
target_link_libraries(test_pla PRIVATE mixpiece ZLIB::ZLIB)

enable_testing()
add_test(NAME bundled_data COMMAND test_pla ${CMAKE_CURRENT_SOURCE_DIR}/data --reps 1)
