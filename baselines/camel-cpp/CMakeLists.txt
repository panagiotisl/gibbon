cmake_minimum_required(VERSION 3.15)
project(camel_cpp VERSION 1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()

add_library(camel STATIC
  src/camel_compressor.cpp
  src/camel_decompressor.cpp)
target_include_directories(camel PUBLIC include)
target_compile_options(camel PRIVATE
  $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall>
  $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wextra>
  # Keep floating point identical to Java: no fused multiply-add contraction.
  $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-ffp-contract=off>)

add_executable(test_camel test/test_camel.cpp)
target_link_libraries(test_camel PRIVATE camel)

# zlib lets the test read .csv.gz / .gz files directly (optional).
find_package(ZLIB)
if(ZLIB_FOUND)
  target_link_libraries(test_camel PRIVATE ZLIB::ZLIB)
  target_compile_definitions(test_camel PRIVATE CAMEL_HAVE_ZLIB)
else()
  message(STATUS "zlib not found: .gz input files will not be supported")
endif()

# Optional: `cmake -DCAMEL_TEST_LIST=/path/files.txt ..` registers the
# compression-ratio test with ctest (`ctest -V`).
set(CAMEL_TEST_LIST "" CACHE FILEPATH "Text file listing the data files for the ctest test")
enable_testing()
if(CAMEL_TEST_LIST)
  add_test(NAME camel_compression_ratio COMMAND test_camel --list ${CAMEL_TEST_LIST})
endif()
