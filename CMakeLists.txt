cmake_minimum_required(VERSION 3.24)
project(wood_puzzle_solver LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(FetchContent)
set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(BUILD_GAMES OFF CACHE BOOL "" FORCE)

FetchContent_Declare(
  raylib
  GIT_REPOSITORY https://github.com/raysan5/raylib.git
  GIT_TAG 5.5
)
FetchContent_MakeAvailable(raylib)

add_executable(wood_puzzle_solver main.cpp)
target_include_directories(wood_puzzle_solver PRIVATE ${raylib_SOURCE_DIR}/src)
target_link_libraries(wood_puzzle_solver PRIVATE raylib)

if(WIN32)
  target_link_libraries(wood_puzzle_solver PRIVATE winmm)
endif()
