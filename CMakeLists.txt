cmake_minimum_required(VERSION 3.21)
project(ExitGame CXX)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
  message(FATAL_ERROR "The game's plugins are x64 only")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")  # no VC++ redist needed
add_compile_options(/W4 /WX /utf-8)
add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN)

# Headers only (ViceHook's main.h and VISE's vise.h). ViceHook.lib is not linked on purpose: the same file must load
# under VISE without ViceHook.
set(VICEHOOK_SDK "${CMAKE_SOURCE_DIR}/sdk/vicehook-0.29.2" CACHE PATH "ViceHook SDK folder (inc/ and compat/)")
set(VISE_SDK "${CMAKE_SOURCE_DIR}/sdk/vise-0.9.10" CACHE PATH "VISE SDK folder (vise.h)")
include_directories("${VICEHOOK_SDK}/inc" "${VISE_SDK}" src third_party)

add_library(ExitGame SHARED src/plugin.cpp)
set_target_properties(ExitGame PROPERTIES SUFFIX ".asi")
target_link_libraries(ExitGame PRIVATE user32)

# ---- Tests: the real ExitGame.asi with a fake VISE host (in the test program) and fake ViceHook DLLs ----
add_executable(exitgame_test test/test.cpp)
target_link_libraries(exitgame_test PRIVATE user32)
add_dependencies(exitgame_test ExitGame)

function(fake_dll target name folder)
  add_library(${target} SHARED ${ARGN})
  set_target_properties(${target} PROPERTIES OUTPUT_NAME ${name}
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/fake/${folder}/$<0:>"
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/fake-lib/${folder}")
  add_dependencies(exitgame_test ${target})
endfunction()
fake_dll(fake_vicehook ViceHook new test/fake_vicehook.cpp)
fake_dll(fake_vicehook_old ViceHook old test/fake_vicehook.cpp)  # like VISE's own copy: no pause rows
target_compile_definitions(fake_vicehook_old PRIVATE FAKE_OLD)
fake_dll(fake_vise_core vise_core vise test/fake_vise_core.cpp)
