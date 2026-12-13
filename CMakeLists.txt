cmake_minimum_required(VERSION 3.20)
project(AINavDungeonSRO LANGUAGES CXX)

if(NOT WIN32 OR NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(FATAL_ERROR "Configure with the Microsoft C++ toolchain for Win32 (x86).")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_executable(AINavDataGenerator WIN32 src/generator.cpp src/windows.cpp)
add_executable(PatchGameServerMobRecovery WIN32 src/patcher.cpp src/windows.cpp)

foreach(tool IN ITEMS AINavDataGenerator PatchGameServerMobRecovery)
    target_compile_definitions(${tool} PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_compile_options(${tool} PRIVATE /W4 /permissive- /utf-8 /Brepro)
    target_link_options(${tool} PRIVATE /Brepro)
    target_link_libraries(${tool} PRIVATE ole32 shell32 uuid)
endforeach()
