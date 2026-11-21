# SPDX-License-Identifier: MIT
# Copyright (c) 2026 libadbhid contributors
cmake_minimum_required(VERSION 3.20)
if(NOT PROJECT_NAME)
  # Standalone: build the examples against an installed package.
  project(adbhid_examples LANGUAGES C CXX)
  set(CMAKE_C_STANDARD 11)
  set(CMAKE_CXX_STANDARD 20)
  find_package(adbhid REQUIRED)
endif()

# Inside the libadbhid build the executables carry the same sanitizer instrumentation as the
# library and sit next to its DLL; against an installed package there is nothing to do.
function(adbhid_example_instrument target)
  if(COMMAND adbhid_instrument_executable)
    adbhid_instrument_executable(${target})
  endif()
  # Windows finds adbhid.dll only next to the executable, and CTest runs the examples from the
  # build tree: build them where the library is.
  if(WIN32 AND TARGET adbhid)
    set_target_properties(${target} PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "$<TARGET_FILE_DIR:adbhid>")
  endif()
endfunction()

if(NOT WIN32)
  find_package(Threads REQUIRED)
endif()

add_executable(adbhid_example_c c/multi_profile.c)
target_link_libraries(adbhid_example_c PRIVATE adbhid::adbhid)
if(NOT WIN32)
  target_link_libraries(adbhid_example_c PRIVATE Threads::Threads)
endif()
adbhid_example_instrument(adbhid_example_c)

add_executable(adbhid_example_cpp cpp/multitouch_gesture.cpp)
target_link_libraries(adbhid_example_cpp PRIVATE adbhid::cpp)
set_target_properties(adbhid_example_cpp PROPERTIES
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED YES
    CXX_EXTENSIONS NO)
adbhid_example_instrument(adbhid_example_cpp)

# One example per adbhid_profile_kind value. Each builds a complete Spec and
# needs no device, so every one of them is runnable in CI.
set(ADBHID_PROFILE_EXAMPLES
    keyboard
    mouse
    toggle
    gamepad
    touchscreen
    touchpad
    pen
    digitizer
    keyboard_battery
    raw)
foreach(adbhid_profile_example IN LISTS ADBHID_PROFILE_EXAMPLES)
  add_executable(adbhid_example_${adbhid_profile_example}
      c/profiles/${adbhid_profile_example}.c)
  target_link_libraries(adbhid_example_${adbhid_profile_example} PRIVATE adbhid::adbhid)
  set_target_properties(adbhid_example_${adbhid_profile_example} PROPERTIES
      C_STANDARD 11
      C_STANDARD_REQUIRED YES
      C_EXTENSIONS NO)
  adbhid_example_instrument(adbhid_example_${adbhid_profile_example})
  if(ADBHID_BUILD_TESTS)
    string(REPLACE "_" "-" adbhid_profile_test_name "${adbhid_profile_example}")
    add_test(NAME adbhid.example-profile-${adbhid_profile_test_name}
        COMMAND adbhid_example_${adbhid_profile_example})
  endif()
endforeach()

if(ADBHID_BUILD_TESTS)
  # Port 1 has no adb server, so these run the "no server" path on any computer, one with a phone
  # plugged in included.
  add_test(NAME adbhid.example-c-shared COMMAND adbhid_example_c shared)
  add_test(NAME adbhid.example-c-threaded COMMAND adbhid_example_c threaded)
  set_tests_properties(adbhid.example-c-shared adbhid.example-c-threaded PROPERTIES
      ENVIRONMENT "ADB_SERVER_HOST=127.0.0.1;ADB_SERVER_PORT=1")
endif()

# Human-observable real-device verification programs (docs/QUICKSTART.md).
# These need an actual phone and are meant to be watched, so unlike the
# examples above they are never registered as ctest cases.
set(ADBHID_VERIFY_EXAMPLES keyboard touch mouse toggle raw_leds all)
foreach(adbhid_verify_example IN LISTS ADBHID_VERIFY_EXAMPLES)
  add_executable(adbhid_verify_${adbhid_verify_example}
      c/verify/verify_${adbhid_verify_example}.c)
  target_link_libraries(adbhid_verify_${adbhid_verify_example} PRIVATE adbhid::adbhid)
  target_include_directories(adbhid_verify_${adbhid_verify_example} PRIVATE c/verify)
  if(NOT WIN32)
    target_link_libraries(adbhid_verify_${adbhid_verify_example} PRIVATE Threads::Threads m)
  endif()
  set_target_properties(adbhid_verify_${adbhid_verify_example} PROPERTIES
      C_STANDARD 17
      C_STANDARD_REQUIRED YES
      C_EXTENSIONS NO)
  adbhid_example_instrument(adbhid_verify_${adbhid_verify_example})
endforeach()
