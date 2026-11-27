// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
/*
 * Fuzzes what the library reads from the adb server and the agent: the device list, the shell
 * protocol in any chunking, the agent frames inside its stdout and the sync STAT reply. It
 * asserts memory safety, and that nothing a parser returns points outside what it was given.
 */

#include "adbhid_frames.h"
#include "transport/adb_wire.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string_view>
#include <vector>

namespace {

void require(const bool condition) {
    if (!condition)
        std::abort();
}

// Takes the complete frames off the front of stream, as the library does.
void split_frames(std::vector<std::uint8_t>* stream) {
    std::size_t offset = 0U;
    for (;;) {
        adbhid_frame frame{};
        std::size_t consumed = 0U;
        const adbhid_frame_status status =
            adbhid_frame_split(stream->data() + offset, stream->size() - offset, &frame, &consumed);
        if (status == ADBHID_FRAME_INVALID) {
            stream->clear();
            return;
        }
        if (status != ADBHID_FRAME_COMPLETE)
            break;
        require(consumed > 0U && consumed <= stream->size() - offset);
        require(frame.data_length <= ADBHID_FRAME_MAX_DATA &&
                frame.data + frame.data_length <= stream->data() + offset + consumed);
        offset += consumed;
    }
    stream->erase(stream->begin(), stream->begin() + static_cast<std::ptrdiff_t>(offset));
}

void fuzz_shell(const std::uint8_t* data, std::size_t size) {
    if (size == 0U)
        return;
    const std::size_t chunk = 1U + data[0];
    ++data;
    --size;
    adb::wire::ShellDecoder decoder;
    std::vector<std::uint8_t> frames;
    for (std::size_t at = 0U; at < size; at += chunk) {
        if (!decoder.feed(data + at, std::min(chunk, size - at)))
            return;
        adb::wire::ShellPacket packet;
        while (decoder.next(&packet)) {
            require(packet.data.size() <= adb::wire::kShellMaxPayload);
            if (packet.id == adb::wire::kShellStdout) {
                frames.insert(frames.end(), packet.data.begin(), packet.data.end());
                split_frames(&frames);
            }
        }
        if (decoder.bad())
            return;
    }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, const std::size_t size) {
    fuzz_shell(data, size);
    std::vector<std::uint8_t> raw(data, data + size);
    split_frames(&raw);
    const std::string_view text(reinterpret_cast<const char*>(data), size);
    for (const adb::wire::DeviceLine& line : adb::wire::parse_devices(text)) {
        require(!line.serial.empty() && !line.state.empty() && line.serial.size() <= size);
    }
    adb::wire::SyncStat stat{};
    static_cast<void>(adb::wire::sync_parse_stat(data, size, &stat));
    return 0;
}
