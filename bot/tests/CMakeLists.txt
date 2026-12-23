cmake_minimum_required(VERSION 3.21)
project(gmode_tests CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Only src/core is tested here: it does not need the game or Geode.
file(GLOB SOURCES CONFIGURE_DEPENDS *.cpp)
add_executable(gmode_tests ${SOURCES})
target_compile_options(gmode_tests PRIVATE /W4)

# Compares search strategies on toy levels; run it by hand (see bench/search_bench.cpp).
add_executable(search_bench bench/search_bench.cpp)
target_compile_options(search_bench PRIVATE /W4 /O2)
