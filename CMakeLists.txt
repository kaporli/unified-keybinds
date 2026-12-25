cmake_minimum_required(VERSION 3.21)

project(ModKeybindsMenu VERSION 2.2.6 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_subdirectory(deps/RED4ext.SDK)

add_library(ModKeybindsMenu SHARED
  src/Main.cpp
  src/Keybinds.cpp
  src/Keybinds.hpp
  src/UserSettings.cpp
  src/UserSettings.hpp
  src/InputOverrides.cpp
  src/InputOverrides.hpp
  src/ModSettingsKeys.cpp
  src/ModSettingsKeys.hpp
  src/NativeSettings.cpp
  src/NativeSettings.hpp
  src/AcceptedEvents.cpp
  src/AcceptedEvents.hpp
  src/KeyIcons.cpp
  src/KeyIcons.hpp
  src/Rcf.cpp
  src/Rcf.hpp
  src/InputKeyNames.hpp
  deps/pugixml/src/pugixml.cpp
)

# The opt-in entry exceptions are compiled in from data/hold-toggle-exceptions.json: a missing or broken file
# fails the build instead of bringing blacklisted entries back at run time.
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(GEN "${CMAKE_BINARY_DIR}/generated")
add_custom_command(
  OUTPUT "${GEN}/HoldToggleExceptions.hpp"
  COMMAND ${CMAKE_COMMAND} -E make_directory "${GEN}"
  COMMAND Python3::Interpreter "${CMAKE_SOURCE_DIR}/tools/hold_toggle_exceptions.py"
          "${CMAKE_SOURCE_DIR}/data/hold-toggle-exceptions.json" "${GEN}/HoldToggleExceptions.hpp"
  DEPENDS "${CMAKE_SOURCE_DIR}/data/hold-toggle-exceptions.json" "${CMAKE_SOURCE_DIR}/tools/hold_toggle_exceptions.py"
  VERBATIM)
target_sources(ModKeybindsMenu PRIVATE "${GEN}/HoldToggleExceptions.hpp")

target_include_directories(ModKeybindsMenu PRIVATE deps/pugixml/src deps/json "${GEN}")
target_compile_definitions(ModKeybindsMenu PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE
    MKM_VERSION_MAJOR=${PROJECT_VERSION_MAJOR} MKM_VERSION_MINOR=${PROJECT_VERSION_MINOR}
    MKM_VERSION_PATCH=${PROJECT_VERSION_PATCH})

# Test builds read back live input mappings (natives ModKeybindsMenu_TestMapping, ModKeybindsMenu_TestHash).
option(MKM_TEST "Build test natives" OFF)
if(MKM_TEST)
  target_compile_definitions(ModKeybindsMenu PRIVATE MKM_TEST)
endif()
# Diagnostic builds log the event filter's decisions and the events it makes to a file of their own, flushed
# per line, and package into package-diag/.
option(MKM_DIAG "Build with the event filter log" OFF)
set(PKG_ROOT "${CMAKE_SOURCE_DIR}/package")
if(MKM_DIAG)
  target_compile_definitions(ModKeybindsMenu PRIVATE MKM_DIAG)
  set(PKG_ROOT "${CMAKE_SOURCE_DIR}/package-diag")
endif()
# Lock statistics builds log the event delivery lock's wait and hold times every 10 s and package into
# package-stats/.
option(MKM_LOCKSTATS "Build with event delivery lock statistics" OFF)
if(MKM_LOCKSTATS)
  target_compile_definitions(ModKeybindsMenu PRIVATE MKM_LOCKSTATS)
  set(PKG_ROOT "${CMAKE_SOURCE_DIR}/package-stats")
endif()
target_compile_options(ModKeybindsMenu PRIVATE /W3 /utf-8)
target_link_libraries(ModKeybindsMenu PRIVATE RED4ext::SDK shell32 ole32)

# Package layout: red4ext/plugins/ModKeybindsMenu/{ModKeybindsMenu.dll, scripts/} and the CET companion
set(PKG "${PKG_ROOT}/red4ext/plugins/ModKeybindsMenu")
# Companion for Native Settings UI key bindings, run by CET when installed
set(CET "${PKG_ROOT}/bin/x64/plugins/cyber_engine_tweaks/mods/ModKeybindsMenu")
add_custom_command(TARGET ModKeybindsMenu POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E remove_directory "${PKG}/scripts"
  COMMAND ${CMAKE_COMMAND} -E make_directory "${PKG}/scripts"
  COMMAND ${CMAKE_COMMAND} -E copy "$<TARGET_FILE:ModKeybindsMenu>" "${PKG}/"
  COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/scripts" "${PKG}/scripts"
  COMMAND ${CMAKE_COMMAND} -E make_directory "${CET}"
  COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_SOURCE_DIR}/cet/init.lua" "${CET}/"
)
