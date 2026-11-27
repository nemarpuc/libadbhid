# SPDX-License-Identifier: MIT
# Copyright (c) 2026 libadbhid contributors
cmake_minimum_required(VERSION 3.20)

project(libadbhid VERSION 0.1.1
    DESCRIPTION "Host-side library that creates HID input devices on an Android device over adb"
    HOMEPAGE_URL "https://github.com/nemarpuc/libadbhid"
    LANGUAGES C CXX)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

option(ADBHID_WERROR "Treat compiler warnings as errors." ON)
option(ADBHID_BUILD_SHARED "Build the shared library." ON)
option(ADBHID_BUILD_STATIC "Build the static library." ON)
option(ADBHID_BUILD_TESTS "Build tests." OFF)
option(ADBHID_BUILD_EXAMPLES "Build examples." OFF)
option(ADBHID_BUILD_FUZZ "Build fuzz targets." OFF)
option(ADBHID_SANITIZE "Enable AddressSanitizer and UndefinedBehaviorSanitizer." OFF)
option(ADBHID_TSAN "Enable ThreadSanitizer for race detection." OFF)
option(ADBHID_CHECK_SERIALIZATION "Abort when two threads are inside calls on one Context (debugging aid)." OFF)
set(ADBHID_AGENT_DIR "" CACHE PATH "Directory with one <abi>/adbhid_agent file per Android ABI to embed (arm64-v8a, armeabi-v7a, x86_64, x86). Empty embeds none.")
option(ADBHID_TEST_AGENT "Embed a placeholder agent for tests (the fake adb server never runs it)." OFF)
option(ADBHID_COVERAGE "Instrument every target for gcov line and branch coverage (GCC or Clang)." OFF)

if(ADBHID_SANITIZE AND ADBHID_TSAN)
  message(FATAL_ERROR
      "ADBHID_SANITIZE and ADBHID_TSAN are mutually exclusive because "
      "ThreadSanitizer cannot be combined with AddressSanitizer.")
endif()
if(ADBHID_TSAN)
  if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR
        "ADBHID_TSAN is supported only for Linux host builds; "
        "CMAKE_SYSTEM_NAME is '${CMAKE_SYSTEM_NAME}'.")
  endif()
  if(NOT CMAKE_C_COMPILER_ID MATCHES "^(GNU|Clang)$" OR
     NOT CMAKE_CXX_COMPILER_ID MATCHES "^(GNU|Clang)$")
    message(FATAL_ERROR
        "ADBHID_TSAN requires GNU or Clang C and C++ compilers; found "
        "C='${CMAKE_C_COMPILER_ID}' and CXX='${CMAKE_CXX_COMPILER_ID}'.")
  endif()
  if((CMAKE_C_COMPILER_ID STREQUAL "GNU" AND CMAKE_C_COMPILER_VERSION VERSION_LESS 12) OR
     (CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 12))
    message(FATAL_ERROR
        "ADBHID_TSAN requires GCC 12 or newer when using the GNU ThreadSanitizer runtime. "
        "GCC 11 has the unresolved condition-variable false positive tracked as GCC bug 101978.")
  endif()
  if(ADBHID_BUILD_FUZZ)
    message(FATAL_ERROR
        "ADBHID_TSAN cannot be combined with ADBHID_BUILD_FUZZ because the "
        "fuzz target uses the incompatible AddressSanitizer runtime.")
  endif()

  # TSan requires a usable compiler runtime and position-independent
  # executables.  Probe both languages because the project ships C consumers
  # as well as the C++ implementation, and fail during configuration instead
  # of leaving an obscure compiler or linker error for the build step.
  include(CheckPIESupported)
  check_pie_supported(
      LANGUAGES C CXX
      OUTPUT_VARIABLE ADBHID_TSAN_PIE_DIAGNOSTIC)
  if(NOT CMAKE_C_LINK_PIE_SUPPORTED OR NOT CMAKE_CXX_LINK_PIE_SUPPORTED)
    message(FATAL_ERROR
        "ADBHID_TSAN requires PIE support for C and C++ executables. "
        "CMake's PIE probe reported: ${ADBHID_TSAN_PIE_DIAGNOSTIC}")
  endif()
  set(CMAKE_POSITION_INDEPENDENT_CODE ON)

  include(CheckCSourceCompiles)
  include(CheckCXXSourceCompiles)
  set(ADBHID_SAVED_REQUIRED_FLAGS "${CMAKE_REQUIRED_FLAGS}")
  set(ADBHID_SAVED_REQUIRED_LINK_OPTIONS "${CMAKE_REQUIRED_LINK_OPTIONS}")
  string(APPEND CMAKE_REQUIRED_FLAGS " -fsanitize=thread")
  list(APPEND CMAKE_REQUIRED_LINK_OPTIONS -fsanitize=thread)
  check_c_source_compiles(
      "int main(void) { return 0; }"
      ADBHID_C_TSAN_COMPILES_AND_LINKS)
  check_cxx_source_compiles(
      "int main() { return 0; }"
      ADBHID_CXX_TSAN_COMPILES_AND_LINKS)
  set(CMAKE_REQUIRED_FLAGS "${ADBHID_SAVED_REQUIRED_FLAGS}")
  set(CMAKE_REQUIRED_LINK_OPTIONS "${ADBHID_SAVED_REQUIRED_LINK_OPTIONS}")
  if(NOT ADBHID_C_TSAN_COMPILES_AND_LINKS OR
     NOT ADBHID_CXX_TSAN_COMPILES_AND_LINKS)
    message(FATAL_ERROR
        "ADBHID_TSAN was requested, but the selected C/C++ toolchain cannot "
        "compile and link against a usable ThreadSanitizer runtime.")
  endif()
endif()

if(ADBHID_COVERAGE)
  if(ADBHID_SANITIZE OR ADBHID_TSAN)
    message(FATAL_ERROR
        "ADBHID_COVERAGE cannot be combined with ADBHID_SANITIZE or ADBHID_TSAN: the sanitizer "
        "runtimes change the generated code and the counts would not describe a plain build.")
  endif()
  if(ADBHID_BUILD_FUZZ)
    message(FATAL_ERROR
        "ADBHID_COVERAGE cannot be combined with ADBHID_BUILD_FUZZ, which sets its own "
        "instrumentation.")
  endif()
  if(NOT CMAKE_C_COMPILER_ID MATCHES "^(GNU|Clang|AppleClang)$" OR
     NOT CMAKE_CXX_COMPILER_ID MATCHES "^(GNU|Clang|AppleClang)$")
    message(FATAL_ERROR
        "ADBHID_COVERAGE requires GNU or Clang C and C++ compilers; found "
        "C='${CMAKE_C_COMPILER_ID}' and CXX='${CMAKE_CXX_COMPILER_ID}'.")
  endif()
  # gcov notes and counters for every target. -O0 keeps each source line its
  # own block; atomic counter updates keep the multi-threaded tests (the
  # internal event thread, the channel threads) from losing counts.
  add_compile_options(--coverage -O0 -fprofile-update=atomic)
  add_link_options(--coverage)
endif()

set(ADBHID_INSTRUMENT_COMPILE_OPTIONS "")
set(ADBHID_INSTRUMENT_LINK_OPTIONS "")
if(ADBHID_SANITIZE AND NOT MSVC)
  set(ADBHID_INSTRUMENT_COMPILE_OPTIONS
      -fsanitize=address,undefined -fno-omit-frame-pointer)
  set(ADBHID_INSTRUMENT_LINK_OPTIONS -fsanitize=address,undefined)
elseif(ADBHID_TSAN)
  set(ADBHID_INSTRUMENT_COMPILE_OPTIONS
      -fsanitize=thread -fno-omit-frame-pointer)
  set(ADBHID_INSTRUMENT_LINK_OPTIONS -fsanitize=thread)
endif()

if(NOT ADBHID_BUILD_SHARED AND NOT ADBHID_BUILD_STATIC)
  message(FATAL_ERROR "At least one of ADBHID_BUILD_SHARED or ADBHID_BUILD_STATIC must be enabled.")
endif()
if(ADBHID_BUILD_TESTS AND NOT ADBHID_AGENT_DIR)
  set(ADBHID_TEST_AGENT ON CACHE BOOL "" FORCE)
endif()

set(ADBHID_AGENT_BLOB "${CMAKE_CURRENT_BINARY_DIR}/agent_blob.cpp")
set(ADBHID_SOURCES
    src/api/c_api_context.cpp
    src/api/c_api_device.cpp
    src/api/c_api_node.cpp
    src/api/c_api_send.cpp
    src/api/context_ops.cpp
    src/api/device_ops.cpp
    src/api/error_detail.cpp
    src/api/node_ops.cpp
    src/api/registration_ops.cpp
    src/hid/item_writer.cpp
    src/hid/descriptor_builder.cpp
    src/hid/validator.cpp
    src/profiles/hid_layer.cpp
    src/profiles/neutral.cpp
    src/profiles/spec.cpp
    src/profiles/spec_gamepad.cpp
    src/profiles/spec_keyboard.cpp
    src/profiles/spec_mouse.cpp
    src/profiles/spec_pen.cpp
    src/profiles/spec_raw.cpp
    src/profiles/spec_toggle.cpp
    src/profiles/spec_touch.cpp
    src/profiles/state.cpp
    src/profiles/state_battery.cpp
    src/profiles/state_gamepad.cpp
    src/profiles/state_keyboard.cpp
    src/profiles/state_mouse.cpp
    src/profiles/state_pen.cpp
    src/profiles/state_toggle.cpp
    src/profiles/state_touch.cpp
    src/transport/adb_wire.cpp
    src/transport/net.cpp
    src/transport/transport.cpp
    ${ADBHID_AGENT_BLOB})

# The agent images the library carries. The file is generated at build time so a rebuilt agent
# is always the one embedded.
find_package(Python3 3.9 REQUIRED COMPONENTS Interpreter)
set(THREADS_PREFER_PTHREAD_FLAG ON)
find_package(Threads REQUIRED)
set(ADBHID_AGENT_ARGS "")
set(ADBHID_AGENT_FILES "")
set(ADBHID_AGENT_ABIS arm64-v8a armeabi-v7a x86_64 x86)
if(ADBHID_AGENT_DIR)
  foreach(abi IN LISTS ADBHID_AGENT_ABIS)
    if(EXISTS "${ADBHID_AGENT_DIR}/${abi}/adbhid_agent")
      list(APPEND ADBHID_AGENT_ARGS "${abi}=${ADBHID_AGENT_DIR}/${abi}/adbhid_agent")
      list(APPEND ADBHID_AGENT_FILES "${ADBHID_AGENT_DIR}/${abi}/adbhid_agent")
    endif()
  endforeach()
elseif(ADBHID_TEST_AGENT)
  set(ADBHID_TEST_AGENT_FILE "${CMAKE_CURRENT_SOURCE_DIR}/tests/fake_adbd/placeholder_agent.bin")
  list(APPEND ADBHID_AGENT_ARGS "arm64-v8a=${ADBHID_TEST_AGENT_FILE}" "x86_64=${ADBHID_TEST_AGENT_FILE}")
  list(APPEND ADBHID_AGENT_FILES "${ADBHID_TEST_AGENT_FILE}")
endif()
add_custom_command(
    OUTPUT "${ADBHID_AGENT_BLOB}"
    COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tools/proto/embed_agents.py"
            "${ADBHID_AGENT_BLOB}" ${ADBHID_AGENT_ARGS}
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tools/proto/embed_agents.py" ${ADBHID_AGENT_FILES}
    COMMENT "Embedding the adbhid agent images"
    VERBATIM)
set_source_files_properties("${ADBHID_AGENT_BLOB}" PROPERTIES GENERATED TRUE)

# The check adds members to the internal Context, so the library and every
# test that includes its internal headers must agree on it.
if(ADBHID_CHECK_SERIALIZATION)
  add_compile_definitions(ADBHID_CHECK_SERIALIZATION=1)
endif()

# The shared and static libraries intentionally use separately compiled object
# files.  On Windows ADBHID_BUILDING_LIBRARY expands ADBHID_API to
# __declspec(dllexport), and reusing those objects in the static archive would
# leak /EXPORT directives into a consumer executable.  The test object set is
# separate as well so tests remain available in shared-only configurations
# without linking hidden internal implementation symbols from the DLL.
function(adbhid_add_objects target export_api)
  add_library(${target} OBJECT ${ADBHID_SOURCES})
  set_target_properties(${target} PROPERTIES
      CXX_STANDARD 20
      CXX_STANDARD_REQUIRED YES
      CXX_EXTENSIONS NO
      POSITION_INDEPENDENT_CODE YES)
  target_include_directories(${target}
      PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
      PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  if(export_api)
    target_compile_definitions(${target} PRIVATE ADBHID_BUILDING_LIBRARY=1)
  endif()
  target_include_directories(${target} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/proto)

  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 $<$<BOOL:${ADBHID_WERROR}>:/WX> /permissive- /EHsc /GR- /utf-8)
  else()
    target_compile_options(${target} PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Wshadow
        $<$<BOOL:${ADBHID_WERROR}>:-Werror> -fno-rtti -fvisibility=hidden)
  endif()

  if(ADBHID_INSTRUMENT_COMPILE_OPTIONS)
    target_compile_options(${target} PRIVATE
        ${ADBHID_INSTRUMENT_COMPILE_OPTIONS})
  endif()
endfunction()

function(adbhid_instrument_executable target)
  if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_GREATER_EQUAL 12)
    # GCC 12+ reports these two from inlined std::vector::insert/uninitialized_copy of small
    # initializer lists in -O2/-O3 builds (GCC bug 105329 and related). They are false positives in
    # libstdc++ and only fire in test code; the library keeps the full warning set.
    target_compile_options(${target} PRIVATE -Wno-array-bounds -Wno-stringop-overflow)
  endif()
  if(ADBHID_INSTRUMENT_COMPILE_OPTIONS)
    target_compile_options(${target} PRIVATE
        ${ADBHID_INSTRUMENT_COMPILE_OPTIONS})
    target_link_options(${target} PRIVATE ${ADBHID_INSTRUMENT_LINK_OPTIONS})
  endif()
endfunction()

if(ADBHID_BUILD_SHARED)
  adbhid_add_objects(adbhid_shared_objects TRUE)
endif()
if(ADBHID_BUILD_STATIC)
  adbhid_add_objects(adbhid_static_objects FALSE)
endif()
if(ADBHID_BUILD_TESTS)
  adbhid_add_objects(adbhid_test_objects FALSE)
endif()
if(ADBHID_BUILD_FUZZ AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  adbhid_add_objects(adbhid_fuzz_objects FALSE)
endif()

# The public ABI is C, but a static archive still contains C++ objects.  A
# consumer whose project enables only C must receive the C++ runtime as a
# transitive link-only dependency; selecting it from the compiler's own
# implicit-link metadata keeps this correct for GCC/libstdc++ and
# Clang/libc++ toolchains without guessing a platform runtime.
set(ADBHID_CXX_RUNTIME_LIBRARY "")
if(ADBHID_BUILD_STATIC AND NOT MSVC)
  foreach(ADBHID_CXX_RUNTIME_CANDIDATE IN ITEMS stdc++ c++)
    if(ADBHID_CXX_RUNTIME_LIBRARY STREQUAL "")
      list(FIND CMAKE_CXX_IMPLICIT_LINK_LIBRARIES
          "${ADBHID_CXX_RUNTIME_CANDIDATE}"
          ADBHID_CXX_RUNTIME_INDEX)
      if(NOT ADBHID_CXX_RUNTIME_INDEX EQUAL -1)
        set(ADBHID_CXX_RUNTIME_LIBRARY "${ADBHID_CXX_RUNTIME_CANDIDATE}")
      endif()
    endif()
  endforeach()
  if(ADBHID_CXX_RUNTIME_LIBRARY STREQUAL "")
    message(FATAL_ERROR
        "Cannot derive the C++ runtime required by static C consumers from CMAKE_CXX_IMPLICIT_LINK_LIBRARIES.")
  endif()
endif()

function(adbhid_configure_library target kind objects)
  add_library(${target} ${kind} $<TARGET_OBJECTS:${objects}>)
  if(WIN32)
    # Winsock, for the connection to the adb server.
    if(kind STREQUAL "STATIC")
      target_link_libraries(${target} PUBLIC ws2_32)
    else()
      target_link_libraries(${target} PRIVATE ws2_32)
    endif()
  endif()
  if(kind STREQUAL "STATIC")
    target_link_libraries(${target} PUBLIC Threads::Threads)
  else()
    target_link_libraries(${target} PRIVATE Threads::Threads)
  endif()
  if(kind STREQUAL "STATIC" AND NOT MSVC)
    target_link_libraries(${target} INTERFACE
        "$<LINK_ONLY:${ADBHID_CXX_RUNTIME_LIBRARY}>")
  endif()
  target_include_directories(${target} PUBLIC
      $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
      $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
  set_target_properties(${target} PROPERTIES
      VERSION ${PROJECT_VERSION}
      SOVERSION 0
      CXX_STANDARD 20
      CXX_STANDARD_REQUIRED YES)
  if(ADBHID_INSTRUMENT_LINK_OPTIONS)
    # A consumer participating in this diagnostic build must be instrumented
    # too; sanitizer runtimes cannot observe accesses in uninstrumented code.
    # These interface requirements do not exist in ordinary release exports.
    target_compile_options(${target} INTERFACE
        ${ADBHID_INSTRUMENT_COMPILE_OPTIONS})
    if(kind STREQUAL "STATIC")
      # The archive contains instrumented objects but has no link step of its
      # own.  Propagate the sanitizer runtimes to every executable/shared
      # library that consumes this target (including the descriptor exporter).
      target_link_options(${target} INTERFACE
          ${ADBHID_INSTRUMENT_LINK_OPTIONS})
    else()
      # The shared object needs the runtime for its own link.  PUBLIC supplies
      # the same audited runtime option to instrumented consumers as well.
      target_link_options(${target} PUBLIC ${ADBHID_INSTRUMENT_LINK_OPTIONS})
    endif()
  endif()
endfunction()

if(ADBHID_BUILD_SHARED)
  adbhid_configure_library(adbhid SHARED adbhid_shared_objects)
  add_library(adbhid::shared ALIAS adbhid)
  target_compile_definitions(adbhid INTERFACE ADBHID_SHARED=1)
  if(APPLE)
    set(ADBHID_APPLE_EXPORT_LIST "${CMAKE_CURRENT_SOURCE_DIR}/cmake/adbhid.exports")
    target_link_options(adbhid PRIVATE
        "LINKER:-exported_symbols_list,${ADBHID_APPLE_EXPORT_LIST}")
    set_property(TARGET adbhid APPEND PROPERTY LINK_DEPENDS
        "${ADBHID_APPLE_EXPORT_LIST}")
  elseif(UNIX)
    set(ADBHID_VERSION_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/cmake/adbhid.map")
    # The ABI is plain C, so the C++ runtime stays private to the shared
    # object: no libstdc++ or libgcc_s dependency, no runtime symbols exported.
    target_link_options(adbhid PRIVATE
        -static-libstdc++ -static-libgcc "-Wl,--exclude-libs,ALL"
        "-Wl,--version-script=${ADBHID_VERSION_SCRIPT}")
    set_property(TARGET adbhid APPEND PROPERTY LINK_DEPENDS "${ADBHID_VERSION_SCRIPT}")
  endif()
endif()

if(ADBHID_BUILD_STATIC)
  adbhid_configure_library(adbhid_static STATIC adbhid_static_objects)
  add_library(adbhid::static ALIAS adbhid_static)
  if(WIN32 OR ADBHID_BUILD_SHARED)
    set_target_properties(adbhid_static PROPERTIES OUTPUT_NAME adbhid_static)
  else()
    set_target_properties(adbhid_static PROPERTIES OUTPUT_NAME adbhid)
  endif()
  # Keep the installed static target name invariant across static-only and
  # combined packages.  The package config supplies the historical primary
  # name as an alias when no shared target is present.
  set_target_properties(adbhid_static PROPERTIES EXPORT_NAME adbhid_static)
endif()

set(ADBHID_PRIMARY_TARGET adbhid_static)
if(ADBHID_BUILD_SHARED)
  set(ADBHID_PRIMARY_TARGET adbhid)
endif()
add_library(adbhid::adbhid ALIAS ${ADBHID_PRIMARY_TARGET})

# The stable C ABI remains usable from a project that enables only C.  The
# separate C++ facade carries the language-level requirement of adbhid.hpp
# without making such pure-C consumers enable CXX merely to link the library.
if(ADBHID_BUILD_SHARED)
  add_library(adbhid_cpp INTERFACE)
  add_library(adbhid::cpp ALIAS adbhid_cpp)
  target_link_libraries(adbhid_cpp INTERFACE adbhid)
  target_compile_features(adbhid_cpp INTERFACE cxx_std_20)
  set_target_properties(adbhid_cpp PROPERTIES EXPORT_NAME cpp)
endif()
if(ADBHID_BUILD_STATIC)
  if(ADBHID_BUILD_SHARED)
    add_library(adbhid_cpp_static INTERFACE)
    add_library(adbhid::cpp_static ALIAS adbhid_cpp_static)
    target_link_libraries(adbhid_cpp_static INTERFACE adbhid_static)
    target_compile_features(adbhid_cpp_static INTERFACE cxx_std_20)
    set_target_properties(adbhid_cpp_static PROPERTIES EXPORT_NAME cpp_static)
  else()
    add_library(adbhid_cpp INTERFACE)
    add_library(adbhid::cpp ALIAS adbhid_cpp)
    target_link_libraries(adbhid_cpp INTERFACE adbhid_static)
    target_compile_features(adbhid_cpp INTERFACE cxx_std_20)
    set_target_properties(adbhid_cpp PROPERTIES EXPORT_NAME cpp)
  endif()
endif()

if(ADBHID_BUILD_TESTS)
  enable_testing()
  add_test(
      NAME adbhid.package-multiarch-layout
      COMMAND ${CMAKE_COMMAND}
          -DADBHID_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
          -DADBHID_TEST_BINARY_DIR=${CMAKE_CURRENT_BINARY_DIR}/package-multiarch-layout
          -DADBHID_GENERATOR=${CMAKE_GENERATOR}
          -DADBHID_GENERATOR_PLATFORM=${CMAKE_GENERATOR_PLATFORM}
          -DADBHID_GENERATOR_TOOLSET=${CMAKE_GENERATOR_TOOLSET}
          -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/cmake/package_multiarch_layout.cmake)
  add_test(
      NAME adbhid.package-component-contract
      COMMAND ${CMAKE_COMMAND}
          -DADBHID_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
          -DADBHID_TEST_BINARY_DIR=${CMAKE_CURRENT_BINARY_DIR}/package-component-contract
          -DADBHID_GENERATOR=${CMAKE_GENERATOR}
          -DADBHID_PROJECT_VERSION=${PROJECT_VERSION}
          -DADBHID_PROJECT_HOMEPAGE_URL=${PROJECT_HOMEPAGE_URL}
          -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/cmake/package_component_contract.cmake)
  # The real agent, built for this computer and run against a fake uhid socket (Linux only: it
  # needs <linux/uhid.h>). The Android builds are agent/CMakeLists.txt, once per ABI.
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_executable(adbhid_agent_host agent/main.c)
    target_include_directories(adbhid_agent_host PRIVATE proto)
    set_target_properties(adbhid_agent_host PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
    target_compile_options(adbhid_agent_host PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Wshadow $<$<BOOL:${ADBHID_WERROR}>:-Werror>)
    add_test(
        NAME adbhid.agent
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/agent/test_agent.py
            $<TARGET_FILE:adbhid_agent_host>)
  endif()

  add_executable(adbhid_abi_layout_oracle tests/abi/layout_oracle.c)
  target_include_directories(adbhid_abi_layout_oracle PRIVATE include)
  set_target_properties(adbhid_abi_layout_oracle PROPERTIES
      C_STANDARD 11
      C_STANDARD_REQUIRED YES
      C_EXTENSIONS NO)
  if(MSVC)
    target_compile_options(adbhid_abi_layout_oracle PRIVATE /W4 $<$<BOOL:${ADBHID_WERROR}>:/WX> /utf-8)
  else()
    target_compile_options(adbhid_abi_layout_oracle PRIVATE
        -Wall -Wextra -Wpedantic $<$<BOOL:${ADBHID_WERROR}>:-Werror> -fshort-enums)
  endif()
  adbhid_instrument_executable(adbhid_abi_layout_oracle)
  add_test(
      NAME adbhid.abi-layout-oracle
      COMMAND ${Python3_EXECUTABLE}
          ${CMAKE_CURRENT_SOURCE_DIR}/tests/abi/check_abi_golden.py
          $<TARGET_FILE:adbhid_abi_layout_oracle>)

  add_executable(adbhid_abi_init_oracle tests/abi/init_oracle.c)
  target_include_directories(adbhid_abi_init_oracle PRIVATE include)
  set_target_properties(adbhid_abi_init_oracle PROPERTIES
      C_STANDARD 11
      C_STANDARD_REQUIRED YES
      C_EXTENSIONS NO)
  if(MSVC)
    target_compile_options(adbhid_abi_init_oracle PRIVATE /W4 $<$<BOOL:${ADBHID_WERROR}>:/WX> /utf-8)
  else()
    target_compile_options(adbhid_abi_init_oracle PRIVATE
        -Wall -Wextra -Wpedantic $<$<BOOL:${ADBHID_WERROR}>:-Werror>)
  endif()
  adbhid_instrument_executable(adbhid_abi_init_oracle)

  add_executable(adbhid_c_abi_test tests/abi/test_c_abi.c)
  target_include_directories(adbhid_c_abi_test PRIVATE include)
  set_target_properties(adbhid_c_abi_test PROPERTIES
      C_STANDARD 11
      C_STANDARD_REQUIRED YES
      C_EXTENSIONS NO)
  if(MSVC)
    target_compile_options(adbhid_c_abi_test PRIVATE /W4 $<$<BOOL:${ADBHID_WERROR}>:/WX> /utf-8)
  else()
    target_compile_options(adbhid_c_abi_test PRIVATE
        -Wall -Wextra -Wpedantic $<$<BOOL:${ADBHID_WERROR}>:-Werror> -fshort-enums)
  endif()
  adbhid_instrument_executable(adbhid_c_abi_test)
  add_test(NAME adbhid.c-abi COMMAND adbhid_c_abi_test)

  add_executable(adbhid_cpp_wrapper_test tests/abi/test_cpp_wrapper.cpp)
  target_link_libraries(adbhid_cpp_wrapper_test PRIVATE adbhid::adbhid)
  set_target_properties(adbhid_cpp_wrapper_test PROPERTIES
      CXX_STANDARD 20
      CXX_STANDARD_REQUIRED YES
      CXX_EXTENSIONS NO)
  if(MSVC)
    target_compile_options(adbhid_cpp_wrapper_test PRIVATE
        /W4 $<$<BOOL:${ADBHID_WERROR}>:/WX> /permissive- /EHsc /GR- /utf-8)
  else()
    target_compile_options(adbhid_cpp_wrapper_test PRIVATE
        -Wall -Wextra -Wpedantic $<$<BOOL:${ADBHID_WERROR}>:-Werror> -fno-rtti)
  endif()
  adbhid_instrument_executable(adbhid_cpp_wrapper_test)
  add_test(NAME adbhid.cpp-wrapper COMMAND adbhid_cpp_wrapper_test)

  # The test executables hold the library's own objects (they reach into src/), so they link what
  # the library needs by hand.
  function(adbhid_test_executable target)
    add_executable(${target} ${ARGN} $<TARGET_OBJECTS:adbhid_test_objects>)
    target_include_directories(${target} PRIVATE include src tests proto)
    target_link_libraries(${target} PRIVATE Threads::Threads)
    if(WIN32)
      target_link_libraries(${target} PRIVATE ws2_32)
    endif()
    set_target_properties(${target} PROPERTIES
        CXX_STANDARD 20
        CXX_STANDARD_REQUIRED YES
        CXX_EXTENSIONS NO)
    if(MSVC)
      target_compile_options(${target} PRIVATE
          /W4 $<$<BOOL:${ADBHID_WERROR}>:/WX> /permissive- /EHsc /GR- /utf-8)
    else()
      target_compile_options(${target} PRIVATE
          -Wall -Wextra -Wpedantic $<$<BOOL:${ADBHID_WERROR}>:-Werror> -fno-rtti)
    endif()
    adbhid_instrument_executable(${target})
  endfunction()

  adbhid_test_executable(adbhid_tests
      tests/unit/test_main.cpp
      tests/unit/test_item_writer.cpp
      tests/unit/test_profiles.cpp
      tests/unit/test_profiles_keyboard.cpp
      tests/unit/test_profiles_mouse.cpp
      tests/unit/test_profiles_toggle.cpp
      tests/unit/test_profiles_gamepad.cpp
      tests/unit/test_profiles_touch.cpp
      tests/unit/test_profiles_pen.cpp
      tests/unit/test_profiles_raw.cpp
      tests/unit/test_profiles_battery.cpp
      tests/unit/test_spec_options.cpp
      tests/unit/test_raw_validator.cpp
      tests/unit/test_hid_layer.cpp
      tests/fake_adbd/fake_adbd.cpp
      tests/sim/test_adb.cpp
      tests/sim/test_report_state.cpp
      tests/sim/test_neutral_close.cpp
      tests/sim/test_api_arguments.cpp
      tests/sim/test_lifecycle.cpp)
  # One executable, two layers: the unit suites need no connection, the sim suite drives the whole
  # library against the fake adb server.
  add_test(NAME adbhid.unit COMMAND adbhid_tests item_writer profiles spec_options raw_descriptor hid_layer)
  add_test(NAME adbhid.sim
      COMMAND adbhid_tests sim_adb report_state neutral_close api_arguments lifecycle)

  # Replaces the global operator new, so it is an executable of its own.
  adbhid_test_executable(adbhid_sim_allocation_failure
      tests/sim/test_allocation_failure.cpp
      tests/fake_adbd/fake_adbd.cpp)
  if(NOT MSVC AND NOT (APPLE AND ADBHID_SANITIZE))
    # Not run with MSVC nor with the sanitizers on macOS, as in libaoahid; it still compiles
    # there. See tests/README.md, "Known platform differences".
    add_test(NAME adbhid.sim-allocation-failure COMMAND adbhid_sim_allocation_failure)
  endif()

  add_executable(adbhid_export_descriptors tests/hidtools/export_descriptors.cpp)
  target_link_libraries(adbhid_export_descriptors PRIVATE adbhid::adbhid)
  target_include_directories(adbhid_export_descriptors PRIVATE src)
  set_target_properties(adbhid_export_descriptors PROPERTIES
      CXX_STANDARD 20
      CXX_STANDARD_REQUIRED YES
      CXX_EXTENSIONS NO)
  if(MSVC)
    target_compile_options(adbhid_export_descriptors PRIVATE
        /W4 $<$<BOOL:${ADBHID_WERROR}>:/WX> /permissive- /EHsc /GR- /utf-8)
  else()
    target_compile_options(adbhid_export_descriptors PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Wshadow
        $<$<BOOL:${ADBHID_WERROR}>:-Werror> -fno-rtti)
  endif()
  adbhid_instrument_executable(adbhid_export_descriptors)
  add_test(
      NAME adbhid.golden-descriptors
      COMMAND adbhid_export_descriptors
          ${CMAKE_CURRENT_BINARY_DIR}/golden-descriptor-output
          ${CMAKE_CURRENT_SOURCE_DIR}/tests/golden
          ${CMAKE_CURRENT_BINARY_DIR}/support-manifests.tsv)
  add_test(
      NAME adbhid.support-table
      COMMAND ${Python3_EXECUTABLE}
          ${CMAKE_CURRENT_SOURCE_DIR}/tools/generate-support-table/generate.py
          --check
          --readme ${CMAKE_CURRENT_SOURCE_DIR}/README.md
          --catalog ${CMAKE_CURRENT_BINARY_DIR}/support-manifests.tsv)
  set_tests_properties(adbhid.support-table PROPERTIES
      DEPENDS adbhid.golden-descriptors)
endif()

if(ADBHID_BUILD_EXAMPLES)
  add_subdirectory(examples)
endif()

if(ADBHID_BUILD_FUZZ AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  # adbhid_fuzz_descriptor and adbhid_fuzz_wire
  foreach(name IN ITEMS descriptor wire)
    add_executable(adbhid_fuzz_${name}
        tests/fuzz/fuzz_${name}.cpp
        $<TARGET_OBJECTS:adbhid_fuzz_objects>)
    set_target_properties(adbhid_fuzz_${name} PROPERTIES
        CXX_STANDARD 20
        CXX_STANDARD_REQUIRED YES
        CXX_EXTENSIONS NO)
    target_include_directories(adbhid_fuzz_${name} PRIVATE include src proto)
    target_compile_options(adbhid_fuzz_${name} PRIVATE -fsanitize=fuzzer,address,undefined)
    target_link_options(adbhid_fuzz_${name} PRIVATE -fsanitize=fuzzer,address,undefined)
  endforeach()
endif()

set(ADBHID_CMAKE_INSTALL_DIR "${CMAKE_INSTALL_LIBDIR}/cmake/adbhid")
set(ADBHID_PC_INSTALL_DIR "${CMAKE_INSTALL_LIBDIR}/pkgconfig")

if(ADBHID_BUILD_SHARED)
  install(TARGETS adbhid adbhid_cpp
      EXPORT adbhid-shared-targets
      RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
      LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
      ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
      INCLUDES DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
  install(EXPORT adbhid-shared-targets
      FILE adbhid-shared-targets.cmake
      NAMESPACE adbhid::
      DESTINATION ${ADBHID_CMAKE_INSTALL_DIR})
endif()
if(ADBHID_BUILD_STATIC)
  set(ADBHID_STATIC_INSTALL_TARGETS adbhid_static)
  if(ADBHID_BUILD_SHARED)
    list(APPEND ADBHID_STATIC_INSTALL_TARGETS adbhid_cpp_static)
  else()
    list(APPEND ADBHID_STATIC_INSTALL_TARGETS adbhid_cpp)
  endif()
  install(TARGETS ${ADBHID_STATIC_INSTALL_TARGETS}
      EXPORT adbhid-static-targets
      RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
      LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
      ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
      INCLUDES DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
  install(EXPORT adbhid-static-targets
      FILE adbhid-static-targets.cmake
      NAMESPACE adbhid::
      DESTINATION ${ADBHID_CMAKE_INSTALL_DIR})
endif()

install(FILES include/adbhid.h include/adbhid.hpp DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})

# These carry the MIT notice and the third-party notices a redistributor is required to pass
# along. The official release archives already include them (see tools/release/); this makes a
# plain `cmake --install` from source carry them too.
install(FILES LICENSE NOTICE THIRD_PARTY_NOTICES.md
    DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/doc/libadbhid)

configure_package_config_file(
    cmake/adbhid-config.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/adbhid-config.cmake
    INSTALL_DESTINATION ${ADBHID_CMAKE_INSTALL_DIR}
    PATH_VARS CMAKE_INSTALL_INCLUDEDIR CMAKE_INSTALL_LIBDIR)
configure_file(
    cmake/adbhid-config-version.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/adbhid-config-version.cmake
    @ONLY)

# Derive the pkg-config prefix from the actual pkgconfig directory depth.  The
# previous fixed ../.. was correct only for lib/pkgconfig and produced a prefix
# inside lib/ for GNU multiarch layouts such as lib/<tuple>/pkgconfig.
if(IS_ABSOLUTE "${CMAKE_INSTALL_LIBDIR}")
  set(ADBHID_PC_PREFIX "${CMAKE_INSTALL_PREFIX}")
  set(ADBHID_PC_LIBDIR "${CMAKE_INSTALL_LIBDIR}")
else()
  file(RELATIVE_PATH ADBHID_PC_PREFIX_FROM_PCDIR
      "${CMAKE_INSTALL_PREFIX}/${ADBHID_PC_INSTALL_DIR}" "${CMAKE_INSTALL_PREFIX}")
  string(REGEX REPLACE "/+$" "" ADBHID_PC_PREFIX_FROM_PCDIR
      "${ADBHID_PC_PREFIX_FROM_PCDIR}")
  set(ADBHID_PC_PREFIX
      "\${pcfiledir}/${ADBHID_PC_PREFIX_FROM_PCDIR}")
  set(ADBHID_PC_LIBDIR "\${exec_prefix}/${CMAKE_INSTALL_LIBDIR}")
endif()
if(IS_ABSOLUTE "${CMAKE_INSTALL_INCLUDEDIR}")
  set(ADBHID_PC_INCLUDEDIR "${CMAKE_INSTALL_INCLUDEDIR}")
else()
  set(ADBHID_PC_INCLUDEDIR "\${prefix}/${CMAKE_INSTALL_INCLUDEDIR}")
endif()

set(ADBHID_PC_STATIC_REQUIRES_PRIVATE "")
set(ADBHID_PC_STATIC_LIBS_PRIVATE "")
if(ADBHID_BUILD_STATIC)
  if(NOT MSVC)
    set(ADBHID_PC_STATIC_LIBS_PRIVATE
        "Libs.private: -l${ADBHID_CXX_RUNTIME_LIBRARY}")
  endif()
endif()

set(ADBHID_PC_FILES "")
if(ADBHID_BUILD_SHARED)
  set(ADBHID_PC_NAME "libadbhid")
  set(ADBHID_PC_LIBRARY_NAME adbhid)
  set(ADBHID_PC_REQUIRES_PRIVATE "")
  set(ADBHID_PC_LIBS_PRIVATE "")
  configure_file(cmake/adbhid.pc.in ${CMAKE_CURRENT_BINARY_DIR}/adbhid.pc @ONLY)
  list(APPEND ADBHID_PC_FILES ${CMAKE_CURRENT_BINARY_DIR}/adbhid.pc)
endif()
if(ADBHID_BUILD_STATIC)
  set(ADBHID_PC_NAME "libadbhid")
  set(ADBHID_PC_LIBRARY_NAME adbhid)
  if(WIN32 OR ADBHID_BUILD_SHARED)
    set(ADBHID_PC_LIBRARY_NAME adbhid_static)
  endif()
  set(ADBHID_PC_REQUIRES_PRIVATE "${ADBHID_PC_STATIC_REQUIRES_PRIVATE}")
  set(ADBHID_PC_LIBS_PRIVATE "${ADBHID_PC_STATIC_LIBS_PRIVATE}")
  if(ADBHID_BUILD_SHARED)
    set(ADBHID_PC_NAME "libadbhid static")
    configure_file(
        cmake/adbhid.pc.in
        ${CMAKE_CURRENT_BINARY_DIR}/adbhid-static.pc
        @ONLY)
    list(APPEND ADBHID_PC_FILES ${CMAKE_CURRENT_BINARY_DIR}/adbhid-static.pc)
  else()
    configure_file(cmake/adbhid.pc.in ${CMAKE_CURRENT_BINARY_DIR}/adbhid.pc @ONLY)
    list(APPEND ADBHID_PC_FILES ${CMAKE_CURRENT_BINARY_DIR}/adbhid.pc)
  endif()
endif()
install(FILES
    ${CMAKE_CURRENT_BINARY_DIR}/adbhid-config.cmake
    ${CMAKE_CURRENT_BINARY_DIR}/adbhid-config-version.cmake
    DESTINATION ${ADBHID_CMAKE_INSTALL_DIR})
install(FILES ${ADBHID_PC_FILES} DESTINATION ${ADBHID_PC_INSTALL_DIR})
