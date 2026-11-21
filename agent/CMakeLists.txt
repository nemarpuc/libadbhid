# SPDX-License-Identifier: MIT
# Copyright (c) 2026 libadbhid contributors
#
# The agent that runs on the Android device. A project of its own so it is built with the NDK's
# toolchain file, once per ABI (docs/BUILDING.md):
#
#   cmake -S agent -B build/agent-arm64-v8a \
#         -DCMAKE_TOOLCHAIN_FILE=$ANDROID_NDK/build/cmake/android.toolchain.cmake \
#         -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-26 -DCMAKE_BUILD_TYPE=MinSizeRel
#   cmake --build build/agent-arm64-v8a
#
# Without a toolchain file it builds for this computer, which is how tests/agent runs it.
cmake_minimum_required(VERSION 3.20)
project(adbhid_agent LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

add_executable(adbhid_agent main.c)
target_include_directories(adbhid_agent PRIVATE ../proto)
target_compile_options(adbhid_agent PRIVATE
    -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Wshadow -Werror
    -ffunction-sections -fdata-sections -fno-ident)
target_link_options(adbhid_agent PRIVATE -Wl,--gc-sections)
if(ANDROID)
  # One file with no dependencies beyond bionic; stripped, since it is pushed on every new version.
  target_link_options(adbhid_agent PRIVATE -s)
endif()
