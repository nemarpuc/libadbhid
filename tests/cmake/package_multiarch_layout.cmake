# SPDX-License-Identifier: MIT
# Copyright (c) 2026 libadbhid contributors
if(NOT DEFINED ADBHID_SOURCE_DIR OR NOT DEFINED ADBHID_TEST_BINARY_DIR OR
   NOT DEFINED ADBHID_GENERATOR)
  message(FATAL_ERROR "package layout test inputs are incomplete")
endif()

set(_ADBHID_CONFIGURE_COMMAND
    "${CMAKE_COMMAND}"
    -S "${ADBHID_SOURCE_DIR}"
    -B "${ADBHID_TEST_BINARY_DIR}"
    -G "${ADBHID_GENERATOR}"
    -DADBHID_BUILD_SHARED=ON
    -DADBHID_BUILD_STATIC=ON
    -DADBHID_BUILD_TESTS=OFF
    -DADBHID_BUILD_EXAMPLES=OFF
    -DCMAKE_INSTALL_LIBDIR=lib/x86_64-linux-gnu)
if(DEFINED ADBHID_GENERATOR_PLATFORM AND
   NOT ADBHID_GENERATOR_PLATFORM STREQUAL "")
  list(APPEND _ADBHID_CONFIGURE_COMMAND -A "${ADBHID_GENERATOR_PLATFORM}")
endif()
if(DEFINED ADBHID_GENERATOR_TOOLSET AND
   NOT ADBHID_GENERATOR_TOOLSET STREQUAL "")
  list(APPEND _ADBHID_CONFIGURE_COMMAND -T "${ADBHID_GENERATOR_TOOLSET}")
endif()

execute_process(
    COMMAND ${_ADBHID_CONFIGURE_COMMAND}
    RESULT_VARIABLE _ADBHID_CONFIGURE_RESULT
    OUTPUT_VARIABLE _ADBHID_CONFIGURE_STDOUT
    ERROR_VARIABLE _ADBHID_CONFIGURE_STDERR)
if(NOT _ADBHID_CONFIGURE_RESULT EQUAL 0)
  message(FATAL_ERROR
      "nested multiarch configure failed (${_ADBHID_CONFIGURE_RESULT})\n"
      "${_ADBHID_CONFIGURE_STDOUT}\n${_ADBHID_CONFIGURE_STDERR}")
endif()

function(adbhid_require_contains contents expected label)
  string(FIND "${contents}" "${expected}" _ADBHID_MATCH_INDEX)
  if(_ADBHID_MATCH_INDEX EQUAL -1)
    message(FATAL_ERROR "${label} does not contain expected text: ${expected}")
  endif()
endfunction()

file(READ "${ADBHID_TEST_BINARY_DIR}/adbhid.pc" _ADBHID_PC)
adbhid_require_contains(
    "${_ADBHID_PC}" "prefix=\${pcfiledir}/../../.." "multiarch adbhid.pc")
adbhid_require_contains(
    "${_ADBHID_PC}"
    "libdir=\${exec_prefix}/lib/x86_64-linux-gnu"
    "multiarch adbhid.pc")
adbhid_require_contains(
    "${_ADBHID_PC}" "includedir=\${prefix}/include" "multiarch adbhid.pc")

file(READ "${ADBHID_TEST_BINARY_DIR}/adbhid-config.cmake" _ADBHID_CONFIG)
adbhid_require_contains(
    "${_ADBHID_CONFIG}"
    [=[get_filename_component(PACKAGE_PREFIX_DIR "${CMAKE_CURRENT_LIST_DIR}/../../../../" ABSOLUTE)]=]
    "multiarch CMake package config")
