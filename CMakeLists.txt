cmake_minimum_required(VERSION 3.20)
project(DllInjector VERSION 1.2.0 LANGUAGES CXX RC)

# The version above is the only place to change it: the resource script and manifest are
# generated from it.

if(NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
  message(FATAL_ERROR "Build for 64-bit Windows (-A x64). The x64 build injects into both 32-bit and 64-bit processes.")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

configure_file(resources/app.rc.in ${CMAKE_CURRENT_BINARY_DIR}/app.rc @ONLY)
configure_file(resources/app.manifest.in ${CMAKE_CURRENT_BINARY_DIR}/app.manifest @ONLY)

add_library(core STATIC src/engine.cpp src/process.cpp src/config.cpp)
target_include_directories(core PUBLIC src)
target_compile_definitions(core PUBLIC UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00)
target_link_libraries(core PUBLIC shell32 ole32)

add_executable(dll-injector WIN32 src/main.cpp src/cli.cpp src/gui.cpp ${CMAKE_CURRENT_BINARY_DIR}/app.rc)
target_link_libraries(dll-injector PRIVATE core comctl32 comdlg32 uxtheme dwmapi gdiplus)
target_compile_definitions(dll-injector PRIVATE APP_VERSION="${PROJECT_VERSION}")

if(MSVC)
  target_compile_options(core PRIVATE /W4 /WX /EHsc)
  target_compile_options(dll-injector PRIVATE /W4 /WX /EHsc)
  target_link_options(dll-injector PRIVATE /MANIFEST:NO)
endif()

include(CTest)
if(BUILD_TESTING)
  add_subdirectory(tests/fixtures)

  include(ExternalProject)
  ExternalProject_Add(fixtures-x86
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures
    BINARY_DIR ${CMAKE_CURRENT_BINARY_DIR}/fixtures-x86
    CMAKE_GENERATOR ${CMAKE_GENERATOR}
    CMAKE_GENERATOR_PLATFORM Win32
    CMAKE_ARGS -DFIXTURE_SUFFIX=-x86
    BUILD_COMMAND ${CMAKE_COMMAND} --build <BINARY_DIR> --config $<CONFIG>
    INSTALL_COMMAND "")
  add_dependencies(dll-injector fixtures-x86)

  add_executable(config-test tests/config.cpp)
  target_link_libraries(config-test PRIVATE core)

  set(SMOKE powershell -NoProfile -ExecutionPolicy Bypass -File ${CMAKE_CURRENT_SOURCE_DIR}/tests/smoke.ps1
      -Injector $<TARGET_FILE:dll-injector>)
  set(X86_DIR ${CMAKE_CURRENT_BINARY_DIR}/fixtures-x86/$<CONFIG>)

  add_test(NAME config-roundtrip COMMAND config-test)
  add_test(NAME cli-help COMMAND dll-injector --help)
  set_tests_properties(cli-help PROPERTIES PASS_REGULAR_EXPRESSION "Usage: dll-injector.exe")
  add_test(NAME cli-unknown-option COMMAND dll-injector --unknown)
  set_tests_properties(cli-unknown-option PROPERTIES WILL_FAIL TRUE)
  add_test(NAME cli-missing-dll COMMAND dll-injector --no-wait test-target.exe missing.dll)
  set_tests_properties(cli-missing-dll PROPERTIES WILL_FAIL TRUE)
  add_test(NAME cli-not-running COMMAND dll-injector --no-wait not-running.exe $<TARGET_FILE:test-payload>)
  set_tests_properties(cli-not-running PROPERTIES WILL_FAIL TRUE)
  add_test(NAME inject-x64 COMMAND ${SMOKE} -Arch x64
    -Target $<TARGET_FILE:test-target> -Payload $<TARGET_FILE:test-payload>)
  add_test(NAME inject-x86 COMMAND ${SMOKE} -Arch x86
    -Target ${X86_DIR}/test-target-x86.exe -Payload ${X86_DIR}/test-payload-x86.dll)
  add_test(NAME inject-wrong-architecture COMMAND ${SMOKE} -Arch x64 -ExpectFailure
    -Target $<TARGET_FILE:test-target> -Payload ${X86_DIR}/test-payload-x86.dll)
  set_tests_properties(inject-x64 inject-x86 inject-wrong-architecture PROPERTIES TIMEOUT 60)
endif()
