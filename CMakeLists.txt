cmake_minimum_required(VERSION 3.28)
project(MetaFlow CXX)

set(CMAKE_CXX_STANDARD 26)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_executable(MetaFlow-example
    example/main.cpp
)

target_include_directories(MetaFlow-example PRIVATE
    include
    example
)

target_compile_options(MetaFlow-example PRIVATE
    -freflection
    -std=c++26
)
