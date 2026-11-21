// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors

#include "transport/adb_wire.hpp"

#include <algorithm>
#include <cstring>

namespace adb::wire {

std::string smart_request(const std::string_view text) {
    if (text.size() > 0xFFFFU) {
        return {};
    }
    static const char kHex[] = "0123456789abcdef";
    std::string request;
    request.reserve(4U + text.size());
    const auto length = static_cast<unsigned>(text.size());
    request.push_back(kHex[(length >> 12) & 0xFU]);
    request.push_back(kHex[(length >> 8) & 0xFU]);
    request.push_back(kHex[(length >> 4) & 0xFU]);
    request.push_back(kHex[length & 0xFU]);
    request.append(text);
    return request;
}

namespace {

std::vector<std::string_view> split_fields(const std::string_view line) {
    std::vector<std::string_view> fields;
    std::size_t at = 0U;
    while (at < line.size()) {
        while (at < line.size() && (line[at] == ' ' || line[at] == '\t')) {
            ++at;
        }
        const std::size_t begin = at;
        while (at < line.size() && line[at] != ' ' && line[at] != '\t') {
            ++at;
        }
        if (at > begin) {
            fields.push_back(line.substr(begin, at - begin));
        }
    }
    return fields;
}

} // namespace

std::vector<DeviceLine> parse_devices(const std::string_view text) {
    std::vector<DeviceLine> devices;
    std::size_t at = 0U;
    while (at < text.size()) {
        std::size_t end = text.find('\n', at);
        if (end == std::string_view::npos) {
            end = text.size();
        }
        std::string_view line = text.substr(at, end - at);
        at = end + 1U;
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1U);
        }
        const std::vector<std::string_view> fields = split_fields(line);
        if (fields.size() < 2U) {
            continue;
        }
        DeviceLine device;
        device.serial = std::string(fields[0]);
        device.state = std::string(fields[1]);
        for (std::size_t i = 2U; i < fields.size(); ++i) {
            const std::string_view field = fields[i];
            const std::size_t colon = field.find(':');
            if (colon == std::string_view::npos) {
                continue;
            }
            const std::string_view key = field.substr(0U, colon);
            const std::string value(field.substr(colon + 1U));
            if (key == "product") {
                device.product = value;
            } else if (key == "model") {
                device.model = value;
            } else if (key == "device") {
                device.device = value;
            } else if (key == "transport_id") {
                device.transport_id = value;
            }
        }
        devices.push_back(std::move(device));
    }
    return devices;
}

void shell_put_header(std::uint8_t* out, const std::uint8_t id,
                      const std::uint32_t length) noexcept {
    out[0] = id;
    out[1] = static_cast<std::uint8_t>(length & 0xFFU);
    out[2] = static_cast<std::uint8_t>((length >> 8) & 0xFFU);
    out[3] = static_cast<std::uint8_t>((length >> 16) & 0xFFU);
    out[4] = static_cast<std::uint8_t>((length >> 24) & 0xFFU);
}

bool ShellDecoder::feed(const std::uint8_t* data, const std::size_t length) {
    if (bad_) {
        return false;
    }
    pending_.insert(pending_.end(), data, data + length);
    // Reject an oversized declared length as soon as its header is complete.
    if (pending_.size() >= kShellHeaderBytes) {
        const std::uint32_t declared = static_cast<std::uint32_t>(pending_[1]) |
                                       (static_cast<std::uint32_t>(pending_[2]) << 8) |
                                       (static_cast<std::uint32_t>(pending_[3]) << 16) |
                                       (static_cast<std::uint32_t>(pending_[4]) << 24);
        if (declared > max_payload_) {
            bad_ = true;
            return false;
        }
    }
    return true;
}

bool ShellDecoder::next(ShellPacket* out) {
    if (bad_ || pending_.size() < kShellHeaderBytes) {
        return false;
    }
    const std::uint32_t declared = static_cast<std::uint32_t>(pending_[1]) |
                                   (static_cast<std::uint32_t>(pending_[2]) << 8) |
                                   (static_cast<std::uint32_t>(pending_[3]) << 16) |
                                   (static_cast<std::uint32_t>(pending_[4]) << 24);
    if (declared > max_payload_) {
        bad_ = true;
        return false;
    }
    const std::size_t total = kShellHeaderBytes + declared;
    if (pending_.size() < total) {
        return false;
    }
    out->id = pending_[0];
    out->data.assign(pending_.begin() + static_cast<std::ptrdiff_t>(kShellHeaderBytes),
                     pending_.begin() + static_cast<std::ptrdiff_t>(total));
    pending_.erase(pending_.begin(), pending_.begin() + static_cast<std::ptrdiff_t>(total));
    // The next header may already be here and declare too much.
    if (pending_.size() >= kShellHeaderBytes) {
        const std::uint32_t following = static_cast<std::uint32_t>(pending_[1]) |
                                        (static_cast<std::uint32_t>(pending_[2]) << 8) |
                                        (static_cast<std::uint32_t>(pending_[3]) << 16) |
                                        (static_cast<std::uint32_t>(pending_[4]) << 24);
        if (following > max_payload_) {
            bad_ = true;
        }
    }
    return true;
}

void sync_put_header(std::uint8_t* out, const char id[4], const std::uint32_t value) noexcept {
    std::memcpy(out, id, 4U);
    out[4] = static_cast<std::uint8_t>(value & 0xFFU);
    out[5] = static_cast<std::uint8_t>((value >> 8) & 0xFFU);
    out[6] = static_cast<std::uint8_t>((value >> 16) & 0xFFU);
    out[7] = static_cast<std::uint8_t>((value >> 24) & 0xFFU);
}

bool sync_parse_stat(const std::uint8_t* data, const std::size_t length, SyncStat* out) noexcept {
    if (length != 16U || std::memcmp(data, "STAT", 4U) != 0) {
        return false;
    }
    const auto word = [&](const std::size_t at) noexcept {
        return static_cast<std::uint32_t>(data[at]) |
               (static_cast<std::uint32_t>(data[at + 1U]) << 8) |
               (static_cast<std::uint32_t>(data[at + 2U]) << 16) |
               (static_cast<std::uint32_t>(data[at + 3U]) << 24);
    };
    out->mode = word(4U);
    out->size = word(8U);
    out->mtime = word(12U);
    return true;
}

std::string sync_send_target(const std::string_view path, const std::uint32_t mode) {
    std::string target(path);
    target.push_back(',');
    target.append(std::to_string(mode));
    return target;
}

} // namespace adb::wire
