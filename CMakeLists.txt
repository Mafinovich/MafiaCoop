cmake_minimum_required(VERSION 3.24)
project(MafiaCoop LANGUAGES C CXX)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(FATAL_ERROR "Mafia is a 32-bit game: configure with -A Win32 (see CMakePresets.json)")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# Where the dev copy of the game lives; if the game is there, the client is copied into its scripts/ folder after build
set(MAFIA_DEV_DIR "${CMAKE_SOURCE_DIR}/MafiaDev" CACHE PATH "Game folder used for testing")

add_subdirectory(third_party/minhook EXCLUDE_FROM_ALL)
add_subdirectory(third_party/enet EXCLUDE_FROM_ALL)

add_subdirectory(src/client)
