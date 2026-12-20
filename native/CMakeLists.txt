# Copyright (c) 2016 The Chromium Embedded Framework Authors. All rights
# reserved. Use of this source code is governed by a BSD-style license that
# can be found in the LICENSE file.

# See the included README.md file for usage instructions.

# For VS2022 and Xcode 12+ support.
cmake_minimum_required(VERSION 3.21)

# Only generate Debug and Release configuration types.
set(CMAKE_CONFIGURATION_TYPES Debug Release)

# Project name.
project(cef)

# Use folders in the resulting project files.
set_property(GLOBAL PROPERTY OS_FOLDERS ON)

#
# CEF configuration.
#

# Specify the CEF distribution version.
#set(CEF_VERSION "131.2.7+g9a14dc9+chromium-131.0.6778.86")
#set(CEF_VERSION "131.3.1+gcb062df+chromium-131.0.6778.109")
#set(CEF_VERSION "132.3.2+g4997b2f+chromium-132.0.6834.161")
#set(CEF_VERSION "140.1.20+g49f5d09+chromium-140.0.7339.214")
#set(CEF_VERSION "141.0.10+g1d65b0d+chromium-141.0.7390.123")
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/../cef/cef.version" CEF_VERSION LIMIT_COUNT 1)
# Sysroot build
set("CMAKE_VERBOSE_MAKEFILE:BOOL" "ON")

message(STATUS "CMAKE_SYSTEM_PROCESSOR: ${CMAKE_SYSTEM_PROCESSOR}")
message(STATUS "PROJECT_ARCH: ${PROJECT_ARCH}")
message(STATUS "CMAKE_SYSTEM_NAME: ${CMAKE_SYSTEM_NAME}")
message(STATUS "CMAKE_SYSTEM_PROCESSOR: ${CMAKE_SYSTEM_PROCESSOR}")

# Determine the platform.
if("${CMAKE_SYSTEM_NAME}" STREQUAL "Darwin")
  if(NOT PROJECT_ARCH AND CMAKE_OSX_ARCHITECTURES)
    if(NOT CMAKE_OSX_ARCHITECTURES MATCHES "^(arm64|x86_64)$")
      message(FATAL_ERROR "Select a single CEF architecture: arm64 or x86_64.")
    endif()
    set(PROJECT_ARCH "${CMAKE_OSX_ARCHITECTURES}")
  endif()
  if("${PROJECT_ARCH}" STREQUAL "arm64")
    set(CEF_PLATFORM "macosarm64")
  elseif("${PROJECT_ARCH}" STREQUAL "x86_64")
    set(CEF_PLATFORM "macosx64")
  elseif("${CMAKE_HOST_SYSTEM_PROCESSOR}" STREQUAL "arm64")
    set(PROJECT_ARCH "arm64")
    set(CEF_PLATFORM "macosarm64")
  else()
    set(PROJECT_ARCH "x86_64")
    set(CEF_PLATFORM "macosx64")
  endif()
elseif("${CMAKE_SYSTEM_NAME}" STREQUAL "Linux")
  if("${CMAKE_SYSTEM_PROCESSOR}" STREQUAL "arm")
    set(PROJECT_ARCH "arm32")
    set(CEF_PLATFORM "linuxarm")
  elseif("${CMAKE_SYSTEM_PROCESSOR}" STREQUAL "aarch64")
    set(PROJECT_ARCH "arm64")
    set(CEF_PLATFORM "linuxarm64")
  elseif(CMAKE_SIZEOF_VOID_P MATCHES 8)
    set(PROJECT_ARCH "x86_64")
    set(CEF_PLATFORM "linux64")
  else()
    message(FATAL_ERROR "Linux x86 32-bit builds are discontinued.")
  endif()
elseif("${CMAKE_SYSTEM_NAME}" STREQUAL "Windows")
  if("${CMAKE_CXX_COMPILER_ARCHITECTURE_ID}" STREQUAL "ARM64")
    set(PROJECT_ARCH "arm64")
    set(CEF_PLATFORM "windowsarm64")
  elseif(CMAKE_SIZEOF_VOID_P MATCHES 8)
    set(PROJECT_ARCH "x86_64")
    set(CEF_PLATFORM "windows64")
  else()
    set(PROJECT_ARCH "x86")
    set(CEF_PLATFORM "windows32")
  endif()
endif()

# Add this project's cmake/ directory to the module path.
set(CMAKE_MODULE_PATH ${CMAKE_MODULE_PATH} "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

set(JUSTCEF_CEF_ROOT "" CACHE PATH "Path to an extracted JustCef-patched CEF binary distribution")
if(JUSTCEF_CEF_ROOT)
  get_filename_component(CEF_ROOT "${JUSTCEF_CEF_ROOT}" ABSOLUTE)
  set(CEF_ROOT "${CEF_ROOT}" CACHE INTERNAL "CEF_ROOT" FORCE)
else()
  include(UnpackCEF)
  UnpackCEF("${CEF_PLATFORM}" "${CEF_VERSION}" "${CMAKE_SOURCE_DIR}/third_party/cef")
endif()

foreach(header include/internal/cef_types.h include/views/cef_window_delegate.h include/views/cef_window.h)
  if(NOT EXISTS "${CEF_ROOT}/${header}")
    message(FATAL_ERROR "Invalid CEF binary distribution: missing ${CEF_ROOT}/${header}")
  endif()
endforeach()
file(READ "${CEF_ROOT}/include/internal/cef_types.h" JUSTCEF_CEF_TYPES)
file(READ "${CEF_ROOT}/include/views/cef_window_delegate.h" JUSTCEF_CEF_WINDOW_DELEGATE)
file(READ "${CEF_ROOT}/include/views/cef_window.h" JUSTCEF_CEF_WINDOW)
string(FIND "${JUSTCEF_CEF_TYPES}" "windowed_transparency_enabled" JUSTCEF_HAS_TRANSPARENT_BROWSER)
string(FIND "${JUSTCEF_CEF_WINDOW_DELEGATE}" "IsTranslucent(" JUSTCEF_HAS_TRANSLUCENT_WINDOW)
string(FIND "${JUSTCEF_CEF_WINDOW}" "SetMouseInputPassthrough(" JUSTCEF_HAS_INPUT_PASSTHROUGH)
if(JUSTCEF_HAS_TRANSPARENT_BROWSER EQUAL -1 OR JUSTCEF_HAS_TRANSLUCENT_WINDOW EQUAL -1 OR JUSTCEF_HAS_INPUT_PASSTHROUGH EQUAL -1)
  message(FATAL_ERROR
    "This checkout requires CEF ${CEF_VERSION} rebuilt with the patches in cef/patches/cef, including "
    "0006-native-transparency.patch and 0008-input-passthrough.patch. "
    "Set JUSTCEF_CEF_ROOT to the extracted patched binary distribution, or publish one for this version.")
endif()

# Add the CEF binary distribution's cmake/ directory to the module path.
set(CMAKE_MODULE_PATH ${CMAKE_MODULE_PATH} "${CEF_ROOT}/cmake")

# Load the CEF configuration (executes FindCEF.cmake).
find_package(CEF REQUIRED)

list(FILTER CEF_COMPILER_DEFINES EXCLUDE REGEX "^CEF_API_VERSION=")
list(APPEND CEF_COMPILER_DEFINES CEF_API_VERSION=CEF_API_VERSION_EXPERIMENTAL)


#
# Python configuration.
#

message(STATUS "PYTHON_EXECUTABLE: ${PYTHON_EXECUTABLE}")

# Support specification of the Python executable path via the command-line.
if(DEFINED ENV{PYTHON_EXECUTABLE})
  file(TO_CMAKE_PATH "$ENV{PYTHON_EXECUTABLE}" PYTHON_EXECUTABLE)
endif()

if(NOT PYTHON_EXECUTABLE)
  unset(PYTHON_EXECUTABLE)

  # Find the python interpreter.
  find_package(PythonInterp)

  if(NOT ${PYTHONINTERP_FOUND})
    message(FATAL_ERROR "A Python installation is required. Set the "
                        "PYTHON_EXECUTABLE environment variable to explicitly "
                        "specify the Python executable path.")
  endif()
endif()

message(STATUS "Using Python: ${PYTHON_EXECUTABLE}")


#
# Clang-format configuration.
#

if(OS_WINDOWS)
  set(GS_PLATFORM "win32")
  set(GS_HASHPATH "win/clang-format.exe.sha1")
  set(GS_OUTPATH "win/clang-format.exe")
elseif(OS_MACOSX)
  set(GS_PLATFORM "darwin")
  if("${CMAKE_HOST_SYSTEM_PROCESSOR}" STREQUAL "arm64")
    set(GS_HASHPATH "mac/clang-format.arm64.sha1")
  else()
    set(GS_HASHPATH "mac/clang-format.x64.sha1")
  endif()
  set(GS_OUTPATH "mac/clang-format")
elseif(OS_LINUX)
  set(GS_PLATFORM "linux*")
  set(GS_HASHPATH "linux64/clang-format.sha1")
  set(GS_OUTPATH "linux64/clang-format")
endif()

message(STATUS "Downloading clang-format from Google Storage...")
message(STATUS "Working directory ${CMAKE_CURRENT_SOURCE_DIR}")
message(STATUS "${PYTHON_EXECUTABLE} tools/buildtools/download_from_google_storage.py --no_resume --platform=${GS_PLATFORM} --no_auth --bucket chromium-clang-format -s tools/buildtools/${GS_HASHPATH} -o tools/buildtools/${GS_OUTPATH}")
execute_process(
  COMMAND "${PYTHON_EXECUTABLE}"
          "tools/buildtools/download_from_google_storage.py"
          "--no_resume"
          "--platform=${GS_PLATFORM}"
          "--no_auth"
          "--bucket" "chromium-clang-format"
          "-s" "tools/buildtools/${GS_HASHPATH}"
          "-o" "tools/buildtools/${GS_OUTPATH}"
  WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
  RESULT_VARIABLE EXECUTE_RV
  )
if(NOT EXECUTE_RV STREQUAL "0")
  message(FATAL_ERROR "Execution failed with unexpected result: ${EXECUTE_RV}")
endif()


#
# Target configuration.
#

# Include the libcef_dll_wrapper target (executes libcef_dll/CMakeLists.txt).
add_subdirectory(${CEF_LIBCEF_DLL_WRAPPER_PATH} libcef_dll_wrapper)

# Include CEF's test application targets (executes <target>/CMakeLists.txt).
#add_subdirectory(${CEF_ROOT}/tests/cefclient)
#add_subdirectory(${CEF_ROOT}/tests/cefsimple)
#add_subdirectory(${CEF_ROOT}/tests/gtest)
#add_subdirectory(${CEF_ROOT}/tests/ceftests)

# Allow includes relative to the current source directory.
include_directories(${CMAKE_CURRENT_SOURCE_DIR})

add_subdirectory(src)

# Display configuration settings.
PRINT_CEF_CONFIG()
