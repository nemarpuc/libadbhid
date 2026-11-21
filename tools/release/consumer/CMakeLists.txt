# SPDX-License-Identifier: MIT
# Copyright (c) 2026 libadbhid contributors
cmake_minimum_required(VERSION 3.20)
project(adbhid_consumer_smoke LANGUAGES C)

set(ADBHID_FIND_COMPONENTS "" CACHE STRING
    "Semicolon-separated installed adbhid components requested by the smoke consumer.")
if(ADBHID_FIND_COMPONENTS)
  find_package(adbhid CONFIG REQUIRED COMPONENTS ${ADBHID_FIND_COMPONENTS})
else()
  find_package(adbhid CONFIG REQUIRED)
endif()

set(ADBHID_CONSUMER_TARGET "adbhid::adbhid" CACHE STRING
    "Installed libadbhid target exercised by this smoke consumer.")
if(NOT TARGET "${ADBHID_CONSUMER_TARGET}")
  message(FATAL_ERROR
      "Requested installed target does not exist: ${ADBHID_CONSUMER_TARGET}")
endif()

# One archive carries both components, so a smoke run states which flavour it
# must have linked and which other targets the same find_package() must define.
set(ADBHID_CONSUMER_EXPECTED_TYPE "" CACHE STRING
    "When set, the TYPE the consumer target must have (SHARED_LIBRARY or STATIC_LIBRARY).")
if(ADBHID_CONSUMER_EXPECTED_TYPE)
  get_target_property(_adbhid_consumer_type "${ADBHID_CONSUMER_TARGET}" TYPE)
  if(NOT _adbhid_consumer_type STREQUAL ADBHID_CONSUMER_EXPECTED_TYPE)
    message(FATAL_ERROR
        "${ADBHID_CONSUMER_TARGET} has TYPE ${_adbhid_consumer_type}, "
        "expected ${ADBHID_CONSUMER_EXPECTED_TYPE}")
  endif()
endif()
set(ADBHID_CONSUMER_REQUIRED_TARGETS "" CACHE STRING
    "Semicolon-separated installed targets that must also exist.")
foreach(_adbhid_required_target IN LISTS ADBHID_CONSUMER_REQUIRED_TARGETS)
  if(NOT TARGET "${_adbhid_required_target}")
    message(FATAL_ERROR
        "Required installed target does not exist: ${_adbhid_required_target}")
  endif()
endforeach()

add_executable(adbhid_consumer main.c)
target_link_libraries(adbhid_consumer PRIVATE "${ADBHID_CONSUMER_TARGET}")
set_target_properties(adbhid_consumer PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED YES)
