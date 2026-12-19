# Disposable injection target and payload DLL. Built for x64 by the main project, and for
# x86 as a separate build (ExternalProject), since one Visual Studio build tree has one
# platform.
cmake_minimum_required(VERSION 3.20)
project(DllInjectorFixtures LANGUAGES CXX)

set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
set(FIXTURE_SUFFIX "" CACHE STRING "Suffix for the fixture file names")

add_executable(test-target${FIXTURE_SUFFIX} target.cpp)
add_library(test-payload${FIXTURE_SUFFIX} SHARED payload.cpp)
