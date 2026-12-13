cmake_minimum_required(VERSION 3.10)
project(dexor_cpp CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

# The bit stream must match the Java implementation exactly: no fast-math, no FMA contraction.
add_compile_options(-ffp-contract=off -Wall -Wextra)

find_package(ZLIB REQUIRED)

add_library(dexor INTERFACE)
target_include_directories(dexor INTERFACE include)

add_executable(dexor_dir_test tests/dexor_dir_test.cpp)
target_link_libraries(dexor_dir_test PRIVATE dexor ZLIB::ZLIB)

add_executable(roundtrip_test tests/roundtrip_test.cpp)
target_link_libraries(roundtrip_test PRIVATE dexor)

enable_testing()
add_test(NAME roundtrip COMMAND roundtrip_test)
