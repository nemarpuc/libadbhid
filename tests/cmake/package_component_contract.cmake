# SPDX-License-Identifier: MIT
# Copyright (c) 2026 libadbhid contributors
if(NOT DEFINED ADBHID_SOURCE_DIR OR NOT DEFINED ADBHID_TEST_BINARY_DIR OR
   NOT DEFINED ADBHID_GENERATOR OR NOT DEFINED ADBHID_PROJECT_VERSION OR
   NOT DEFINED ADBHID_PROJECT_HOMEPAGE_URL)
  message(FATAL_ERROR "package component contract test inputs are incomplete")
endif()

# This is a configure-package contract test. It deliberately does not start a
# nested C/C++ toolchain: doing so made the test depend on the host/target
# pairing of the Visual Studio runner even though no object file is required to
# validate CMake component selection.
include(CMakePackageConfigHelpers)

set(_ADBHID_STAGE "${ADBHID_TEST_BINARY_DIR}/stage")
set(_ADBHID_PACKAGE_DIR "${_ADBHID_STAGE}/lib/cmake/adbhid")
set(_ADBHID_CONSUMER_SOURCE "${ADBHID_TEST_BINARY_DIR}/consumer")
file(REMOVE_RECURSE "${ADBHID_TEST_BINARY_DIR}")
file(MAKE_DIRECTORY "${_ADBHID_PACKAGE_DIR}" "${_ADBHID_CONSUMER_SOURCE}")

# Generate the exact static-only installed configuration directly from the
# production template. These are the same substitution values used by a
# static-only build; no compiler discovery is needed.
set(PROJECT_VERSION "${ADBHID_PROJECT_VERSION}")
set(PROJECT_HOMEPAGE_URL "${ADBHID_PROJECT_HOMEPAGE_URL}")
set(ADBHID_BUILD_SHARED OFF)
set(ADBHID_BUILD_STATIC ON)
set(CMAKE_INSTALL_INCLUDEDIR "include")
set(CMAKE_INSTALL_LIBDIR "lib")
configure_package_config_file(
    "${ADBHID_SOURCE_DIR}/cmake/adbhid-config.cmake.in"
    "${_ADBHID_PACKAGE_DIR}/adbhid-config.cmake"
    INSTALL_DESTINATION "lib/cmake/adbhid"
    PATH_VARS CMAKE_INSTALL_INCLUDEDIR CMAKE_INSTALL_LIBDIR)
write_basic_package_version_file(
    "${_ADBHID_PACKAGE_DIR}/adbhid-config-version.cmake"
    VERSION "${PROJECT_VERSION}"
    COMPATIBILITY SameMajorVersion)

# Deliberately place both exports in the stage. The embedded OFF/ON build
# contract must still reject shared and accept static.
file(WRITE "${ADBHID_TEST_BINARY_DIR}/dummy-static.lib" "")
file(WRITE "${_ADBHID_PACKAGE_DIR}/adbhid-shared-targets.cmake"
    "add_library(adbhid::adbhid SHARED IMPORTED)\n")
file(WRITE "${_ADBHID_PACKAGE_DIR}/adbhid-static-targets.cmake"
    "add_library(adbhid::adbhid_static STATIC IMPORTED)\n"
    "set_target_properties(adbhid::adbhid_static PROPERTIES "
    "IMPORTED_LOCATION \"${ADBHID_TEST_BINARY_DIR}/dummy-static.lib\")\n")

# LANGUAGES NONE is intentional. Component selection is CMake package metadata
# behavior, so the test must behave identically on x64 and ARM64.
file(WRITE "${_ADBHID_CONSUMER_SOURCE}/CMakeLists.txt" [=[
cmake_minimum_required(VERSION 3.21)
project(adbhid_component_contract LANGUAGES NONE)
if(NOT DEFINED ADBHID_FIND_COMPONENTS)
  message(FATAL_ERROR "ADBHID_FIND_COMPONENTS is required")
endif()
find_package(adbhid CONFIG REQUIRED COMPONENTS ${ADBHID_FIND_COMPONENTS})
if(DEFINED ADBHID_EXPECT_TARGET AND NOT TARGET "${ADBHID_EXPECT_TARGET}")
  message(FATAL_ERROR "Expected installed target does not exist: ${ADBHID_EXPECT_TARGET}")
endif()
]=])

set(_ADBHID_CONSUMER_BASE
    "${CMAKE_COMMAND}"
    -S "${_ADBHID_CONSUMER_SOURCE}"
    -G "${ADBHID_GENERATOR}"
    "-DCMAKE_PREFIX_PATH=${_ADBHID_STAGE}")

execute_process(
    COMMAND ${_ADBHID_CONSUMER_BASE}
        -B "${ADBHID_TEST_BINARY_DIR}/wrong-shared"
        -DADBHID_FIND_COMPONENTS=shared
    RESULT_VARIABLE _ADBHID_WRONG_SHARED_RESULT
    OUTPUT_VARIABLE _ADBHID_WRONG_SHARED_STDOUT
    ERROR_VARIABLE _ADBHID_WRONG_SHARED_STDERR)
if(_ADBHID_WRONG_SHARED_RESULT EQUAL 0)
  message(FATAL_ERROR
      "static-only package accepted shared despite its embedded build contract\n"
      "${_ADBHID_WRONG_SHARED_STDOUT}\n${_ADBHID_WRONG_SHARED_STDERR}")
endif()

execute_process(
    COMMAND ${_ADBHID_CONSUMER_BASE}
        -B "${ADBHID_TEST_BINARY_DIR}/static"
        -DADBHID_FIND_COMPONENTS=static
        -DADBHID_EXPECT_TARGET=adbhid::adbhid_static
    RESULT_VARIABLE _ADBHID_STATIC_RESULT
    OUTPUT_VARIABLE _ADBHID_STATIC_STDOUT
    ERROR_VARIABLE _ADBHID_STATIC_STDERR)
if(NOT _ADBHID_STATIC_RESULT EQUAL 0)
  message(FATAL_ERROR
      "static-only package rejected its static component (${_ADBHID_STATIC_RESULT})\n"
      "${_ADBHID_STATIC_STDOUT}\n${_ADBHID_STATIC_STDERR}")
endif()
