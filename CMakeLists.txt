cmake_minimum_required(VERSION 3.10)
project(SkipLists LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Threads REQUIRED)

add_library(skiplist STATIC src/mempool.cpp src/skiplist.cpp)
target_include_directories(skiplist PUBLIC src)
target_compile_options(skiplist PRIVATE -O3 -march=native -DNDEBUG)

add_executable(benchmark bench/benchmark.cpp)
target_include_directories(benchmark PRIVATE src bench)
target_link_libraries(benchmark PRIVATE skiplist Threads::Threads)
target_compile_options(benchmark PRIVATE -O3 -march=native -DNDEBUG)