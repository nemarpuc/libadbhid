// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors

#include "transport/transport.hpp"

#include "../../proto/adbhid_frames.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <new>

namespace adb::transport {

namespace {

thread_local ErrorInfo g_error{};

using Clock = std::chrono::steady_clock;

Clock::time_point after(const std::uint32_t timeout_ms) noexcept {
    return Clock::now() + std::chrono::milliseconds(timeout_ms);
}

std::uint32_t left_ms(const Clock::time_point deadline) noexcept {
    const auto now = Clock::now();
    if (now >= deadline) {
        return 0U;
    }
    return static_cast<std::uint32_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count() + 1);
}

/* An error number from the connection to the adb server, while connecting. */
adbhid_result connect_result(const int error) noexcept {
    if (error == ETIMEDOUT) {
        return ADBHID_ERR_TIMEOUT;
    }
    return ADBHID_ERR_NO_SERVER;
}

/* An error number from an established stream. */
adbhid_result stream_result(const int error) noexcept {
    switch (error) {
    case ETIMEDOUT:
        return ADBHID_ERR_TIMEOUT;
    case EPIPE:
    case ECONNRESET:
        return ADBHID_ERR_NO_DEVICE;
    default:
        return ADBHID_ERR_IO;
    }
}

/* ---- adb server conversation ---- */

/* Reads "OKAY", or "FAIL" with its message. */
adbhid_result read_status(net::Socket* socket, const Clock::time_point deadline,
                          std::string* failure) {
    std::uint8_t status[4];
    int error = socket->receive_exact(status, sizeof(status), deadline);
    if (error != 0) {
        record_error(stream_result(error), error);
        return stream_result(error);
    }
    if (std::memcmp(status, "OKAY", 4U) == 0) {
        return ADBHID_OK;
    }
    if (std::memcmp(status, "FAIL", 4U) != 0) {
        record_error(ADBHID_ERR_PROTOCOL);
        return ADBHID_ERR_PROTOCOL;
    }
    std::uint8_t length_text[4];
    error = socket->receive_exact(length_text, sizeof(length_text), deadline);
    if (error != 0) {
        record_error(stream_result(error), error);
        return stream_result(error);
    }
    std::size_t length = 0U;
    for (const std::uint8_t digit : length_text) {
        std::size_t value = 0U;
        if (digit >= '0' && digit <= '9') {
            value = static_cast<std::size_t>(digit) - static_cast<std::size_t>('0');
        } else if (digit >= 'a' && digit <= 'f') {
            value = static_cast<std::size_t>(digit) - static_cast<std::size_t>('a') + 10U;
        } else if (digit >= 'A' && digit <= 'F') {
            value = static_cast<std::size_t>(digit) - static_cast<std::size_t>('A') + 10U;
        } else {
            record_error(ADBHID_ERR_PROTOCOL);
            return ADBHID_ERR_PROTOCOL;
        }
        length = length * 16U + value;
    }
    std::string text(length, '\0');
    if (length > 0U) {
        error =
            socket->receive_exact(reinterpret_cast<std::uint8_t*>(text.data()), length, deadline);
        if (error != 0) {
            record_error(stream_result(error), error);
            return stream_result(error);
        }
    }
    *failure = text;
    return ADBHID_ERR_STALL;
}

/* A refusal from the server for one device, as the result the caller should see. */
adbhid_result map_failure(const std::string& text) noexcept {
    if (text.find("unauthorized") != std::string::npos) {
        return ADBHID_ERR_UNAUTHORIZED;
    }
    if (text.find("not found") != std::string::npos || text.find("offline") != std::string::npos ||
        text.find("no devices") != std::string::npos) {
        return ADBHID_ERR_NO_DEVICE;
    }
    return ADBHID_ERR_UNSUPPORTED;
}

/* Sends one smart-socket request and reads the status. */
adbhid_result request_ok(net::Socket* socket, const std::string& text,
                         const Clock::time_point deadline) {
    const std::string request = wire::smart_request(text);
    if (request.empty()) {
        record_error(ADBHID_ERR_OVERFLOW);
        return ADBHID_ERR_OVERFLOW;
    }
    std::size_t sent = 0U;
    const int error = socket->send_all(reinterpret_cast<const std::uint8_t*>(request.data()),
                                       request.size(), deadline, &sent);
    if (error != 0) {
        record_error(stream_result(error), error);
        return stream_result(error);
    }
    std::string failure;
    const adbhid_result status = read_status(socket, deadline, &failure);
    if (status == ADBHID_ERR_STALL) {
        const adbhid_result mapped = map_failure(failure);
        record_error(mapped);
        return mapped;
    }
    return status;
}

/* Connects to the server and selects one device's transport. */
adbhid_result open_transport(const Runtime* runtime, const std::string& serial,
                             const std::uint32_t timeout_ms, net::Socket* socket) {
    const auto deadline = after(timeout_ms);
    const int error = socket->connect(runtime->host(), runtime->port(), deadline);
    if (error != 0) {
        record_error(connect_result(error), error);
        return connect_result(error);
    }
    return request_ok(socket, "host:transport:" + serial, deadline);
}

/* Runs `command` through the shell protocol on a fresh connection and collects its output. */
adbhid_result run_shell(const Runtime* runtime, const std::string& serial,
                        const std::string& command, const std::uint32_t timeout_ms,
                        std::string* out, int* exit_code) {
    net::Socket socket;
    adbhid_result opened = open_transport(runtime, serial, timeout_ms, &socket);
    if (opened != ADBHID_OK) {
        return opened;
    }
    const auto deadline = after(timeout_ms);
    opened = request_ok(&socket, "shell,v2:" + command, deadline);
    if (opened != ADBHID_OK) {
        return opened;
    }
    wire::ShellDecoder decoder;
    out->clear();
    std::uint8_t buffer[4096];
    for (;;) {
        wire::ShellPacket packet;
        while (decoder.next(&packet)) {
            if (packet.id == wire::kShellStdout) {
                out->append(reinterpret_cast<const char*>(packet.data.data()), packet.data.size());
            } else if (packet.id == wire::kShellExit) {
                *exit_code = packet.data.empty() ? 0 : packet.data[0];
                return ADBHID_OK;
            }
        }
        if (decoder.bad()) {
            record_error(ADBHID_ERR_PROTOCOL);
            return ADBHID_ERR_PROTOCOL;
        }
        std::size_t received = 0U;
        const int error = socket.receive_some(buffer, sizeof(buffer), &received, left_ms(deadline));
        if (error != 0) {
            record_error(stream_result(error), error);
            return stream_result(error);
        }
        if (!decoder.feed(buffer, received)) {
            record_error(ADBHID_ERR_PROTOCOL);
            return ADBHID_ERR_PROTOCOL;
        }
    }
}

/* Makes sure the agent file is on the device: stat first, push when it is not there. */
adbhid_result ensure_agent(const Runtime* runtime, const std::string& serial,
                           const std::string& path, const AgentImage& image,
                           const std::uint32_t timeout_ms) {
    net::Socket socket;
    adbhid_result result = open_transport(runtime, serial, timeout_ms, &socket);
    if (result != ADBHID_OK) {
        return result;
    }
    const auto deadline = after(timeout_ms);
    result = request_ok(&socket, "sync:", deadline);
    if (result != ADBHID_OK) {
        return result;
    }
    const auto send = [&](const std::uint8_t* data, const std::size_t length) -> adbhid_result {
        std::size_t sent = 0U;
        const int error = socket.send_all(data, length, deadline, &sent);
        if (error != 0) {
            record_error(stream_result(error), error);
            return stream_result(error);
        }
        return ADBHID_OK;
    };
    std::uint8_t header[wire::kSyncHeaderBytes];
    wire::sync_put_header(header, "STAT", static_cast<std::uint32_t>(path.size()));
    std::vector<std::uint8_t> stat_request(header, header + sizeof(header));
    stat_request.insert(stat_request.end(), path.begin(), path.end());
    result = send(stat_request.data(), stat_request.size());
    if (result != ADBHID_OK) {
        return result;
    }
    std::uint8_t stat_reply[16];
    int error = socket.receive_exact(stat_reply, sizeof(stat_reply), deadline);
    if (error != 0) {
        record_error(stream_result(error), error);
        return stream_result(error);
    }
    wire::SyncStat stat;
    if (!wire::sync_parse_stat(stat_reply, sizeof(stat_reply), &stat)) {
        record_error(ADBHID_ERR_PROTOCOL);
        return ADBHID_ERR_PROTOCOL;
    }
    constexpr std::uint32_t kExecutableMode = 0100755U;
    if (stat.mode != 0U && stat.size == image.size && (stat.mode & 0111U) != 0U) {
        return ADBHID_OK; // the same file (its name carries the hash) is already there
    }
    const std::string target = wire::sync_send_target(path, kExecutableMode);
    wire::sync_put_header(header, "SEND", static_cast<std::uint32_t>(target.size()));
    std::vector<std::uint8_t> send_request(header, header + sizeof(header));
    send_request.insert(send_request.end(), target.begin(), target.end());
    result = send(send_request.data(), send_request.size());
    if (result != ADBHID_OK) {
        return result;
    }
    for (std::size_t offset = 0U; offset < image.size; offset += wire::kSyncMaxData) {
        const std::size_t chunk = std::min<std::size_t>(wire::kSyncMaxData, image.size - offset);
        std::vector<std::uint8_t> data(wire::kSyncHeaderBytes + chunk);
        wire::sync_put_header(data.data(), "DATA", static_cast<std::uint32_t>(chunk));
        std::memcpy(data.data() + wire::kSyncHeaderBytes, image.data + offset, chunk);
        result = send(data.data(), data.size());
        if (result != ADBHID_OK) {
            return result;
        }
    }
    wire::sync_put_header(header, "DONE", 0U);
    result = send(header, sizeof(header));
    if (result != ADBHID_OK) {
        return result;
    }
    std::uint8_t reply[wire::kSyncHeaderBytes];
    error = socket.receive_exact(reply, sizeof(reply), deadline);
    if (error != 0) {
        record_error(stream_result(error), error);
        return stream_result(error);
    }
    if (std::memcmp(reply, "OKAY", 4U) != 0) {
        record_error(ADBHID_ERR_AGENT_EXEC);
        return ADBHID_ERR_AGENT_EXEC;
    }
    wire::sync_put_header(header, "QUIT", 0U);
    static_cast<void>(send(header, sizeof(header)));
    return ADBHID_OK;
}

/* The embedded agent of the first ABI in the device's list that has one, or null. */
void find_agent_for(const std::string& abilist, const AgentImage** image) {
    std::size_t count = 0U;
    const AgentImage* images = agent_images(&count);
    std::size_t at = 0U;
    while (at <= abilist.size()) {
        std::size_t end = abilist.find(',', at);
        if (end == std::string::npos) {
            end = abilist.size();
        }
        std::string abi = abilist.substr(at, end - at);
        while (!abi.empty() && (abi.back() == '\n' || abi.back() == '\r' || abi.back() == ' ')) {
            abi.pop_back();
        }
        for (std::size_t i = 0U; i < count; ++i) {
            if (abi == images[i].abi) {
                *image = &images[i];
                return;
            }
        }
        at = end + 1U;
    }
    *image = nullptr;
}

} // namespace

ErrorInfo last_error() noexcept { return g_error; }

bool is_cancelled_completion_status(const std::int32_t native_status) noexcept {
    return native_status == ECANCELED;
}

void reset_error() noexcept { g_error = ErrorInfo{}; }

void record_error(const adbhid_result result, const std::int32_t native_status,
                  const std::int32_t request, const std::uint16_t hid_id,
                  const std::uint32_t offset, const std::uint32_t length) noexcept {
    g_error = ErrorInfo{result, native_status, request, hid_id, offset, length, 0U};
}

/* ---- Runtime ---- */

adbhid_result Runtime::create(const adbhid_event_mode event_mode, const std::string& host,
                              const std::uint16_t port, Runtime** out) noexcept {
    *out = nullptr;
    auto* runtime = new (std::nothrow) Runtime();
    if (runtime == nullptr) {
        record_error(ADBHID_ERR_INTERNAL);
        return ADBHID_ERR_INTERNAL;
    }
    try {
        runtime->host_ = host;
    } catch (...) {
        delete runtime;
        record_error(ADBHID_ERR_INTERNAL);
        return ADBHID_ERR_INTERNAL;
    }
    runtime->port_ = port;
    runtime->event_mode_ = event_mode;
    if (!net::make_wake_pair(&runtime->wake_reader_, &runtime->wake_writer_)) {
        delete runtime;
        record_error(ADBHID_ERR_INTERNAL);
        return ADBHID_ERR_INTERNAL;
    }
    *out = runtime;
    return ADBHID_OK;
}

Runtime::~Runtime() noexcept = default;

void Runtime::interrupt_event_handler() noexcept {
    const std::uint8_t byte = 1U;
    std::size_t sent = 0U;
    static_cast<void>(wake_writer_.send_all(&byte, 1U, after(100U), &sent));
}

bool Runtime::add(Device* device) noexcept {
    {
        const std::lock_guard<std::mutex> lock(devices_mutex_);
        try {
            devices_.push_back(device);
        } catch (...) {
            return false;
        }
    }
    interrupt_event_handler();
    return true;
}

void Runtime::remove(Device* device) noexcept {
    {
        const std::lock_guard<std::mutex> lock(devices_mutex_);
        devices_.erase(std::remove(devices_.begin(), devices_.end(), device), devices_.end());
    }
    interrupt_event_handler();
}

adbhid_result Runtime::poll(const std::uint32_t timeout_ms) noexcept {
    // Native handles are copied under the lock: a Device may be destroyed while this thread waits.
    std::vector<std::intptr_t> handles;
    std::vector<Device*> snapshot;
    try {
        const std::lock_guard<std::mutex> lock(devices_mutex_);
        snapshot.reserve(devices_.size());
        handles.reserve(devices_.size() + 1U);
        handles.push_back(wake_reader_.native());
        for (Device* device : devices_) {
            // A closed connection stays readable for ever: waiting on a lost Device would spin.
            if (device->present()) {
                snapshot.push_back(device);
                handles.push_back(device->socket_.native());
            }
        }
    } catch (...) {
        record_error(ADBHID_ERR_INTERNAL);
        return ADBHID_ERR_INTERNAL;
    }
    std::unique_ptr<bool[]> ready(new (std::nothrow) bool[handles.size()]());
    if (!ready) {
        record_error(ADBHID_ERR_INTERNAL);
        return ADBHID_ERR_INTERNAL;
    }
    const int count = net::wait_readable(handles.data(), ready.get(), handles.size(), timeout_ms);
    if (count <= 0) {
        return ADBHID_OK;
    }
    if (ready[0]) {
        std::uint8_t drain[64];
        std::size_t received = 0U;
        while (wake_reader_.receive_some(drain, sizeof(drain), &received, 0U) == 0) {
        }
    }
    const std::lock_guard<std::mutex> lock(devices_mutex_);
    for (std::size_t i = 0U; i < snapshot.size(); ++i) {
        if (ready[i + 1U] &&
            std::find(devices_.begin(), devices_.end(), snapshot[i]) != devices_.end()) {
            snapshot[i]->pump(0U);
        }
    }
    return ADBHID_OK;
}

adbhid_result Runtime::discover(const std::uint32_t timeout_ms, std::vector<Candidate>* out) {
    out->clear();
    net::Socket socket;
    const auto deadline = after(timeout_ms);
    const int error = socket.connect(host_, port_, deadline);
    if (error != 0) {
        record_error(connect_result(error), error);
        return connect_result(error);
    }
    adbhid_result result = request_ok(&socket, "host:devices-l", deadline);
    if (result != ADBHID_OK) {
        return result;
    }
    std::uint8_t length_text[4];
    int received = socket.receive_exact(length_text, sizeof(length_text), deadline);
    if (received != 0) {
        record_error(stream_result(received), received);
        return stream_result(received);
    }
    std::size_t length = 0U;
    for (const std::uint8_t digit : length_text) {
        std::size_t value = 0U;
        if (digit >= '0' && digit <= '9') {
            value = static_cast<std::size_t>(digit) - static_cast<std::size_t>('0');
        } else if (digit >= 'a' && digit <= 'f') {
            value = static_cast<std::size_t>(digit) - static_cast<std::size_t>('a') + 10U;
        } else if (digit >= 'A' && digit <= 'F') {
            value = static_cast<std::size_t>(digit) - static_cast<std::size_t>('A') + 10U;
        } else {
            record_error(ADBHID_ERR_PROTOCOL);
            return ADBHID_ERR_PROTOCOL;
        }
        length = length * 16U + value;
    }
    std::string text(length, '\0');
    if (length > 0U) {
        received =
            socket.receive_exact(reinterpret_cast<std::uint8_t*>(text.data()), length, deadline);
        if (received != 0) {
            record_error(stream_result(received), received);
            return stream_result(received);
        }
    }
    for (const wire::DeviceLine& line : wire::parse_devices(text)) {
        out->push_back(Candidate{line.serial, line.state, line.product, line.model, line.device,
                                 line.transport_id});
    }
    return ADBHID_OK;
}

/* ---- Device ---- */

adbhid_result Device::open(Runtime* runtime, const Candidate& candidate, const DeviceConfig& config,
                           Device** out) {
    *out = nullptr;
    if (candidate.state == "unauthorized") {
        record_error(ADBHID_ERR_UNAUTHORIZED);
        return ADBHID_ERR_UNAUTHORIZED;
    }
    if (!candidate.state.empty() && candidate.state != "device") {
        record_error(ADBHID_ERR_NO_DEVICE);
        return ADBHID_ERR_NO_DEVICE;
    }
    // 1. The CPU ABIs the device runs.
    std::string abilist;
    int exit_code = 0;
    adbhid_result result = run_shell(runtime, candidate.serial, "getprop ro.product.cpu.abilist",
                                     config.connect_timeout_ms, &abilist, &exit_code);
    if (result != ADBHID_OK) {
        return result;
    }
    const AgentImage* image = nullptr;
    find_agent_for(abilist, &image);
    if (image == nullptr) {
        record_error(ADBHID_ERR_UNSUPPORTED);
        return ADBHID_ERR_UNSUPPORTED;
    }
    // 2. The agent file.
    const std::string path = config.agent_directory + "/adbhid_agent-" + image->hash;
    result = ensure_agent(runtime, candidate.serial, path, *image, config.connect_timeout_ms);
    if (result != ADBHID_OK) {
        return result;
    }
    // 3. Start it and wait for its first frame.
    std::unique_ptr<Device> device;
    try {
        device.reset(new Device());
        device->runtime_ = runtime;
        device->config_ = config;
        device->event_thread_ = config.event_mode == ADBHID_EVENT_INTERNAL_THREAD;
        device->scratch_.resize(
            wire::kShellHeaderBytes + ADBHID_FRAME_HEADER_BYTES +
            std::min<std::size_t>(config.maximum_report_bytes, ADBHID_FRAME_MAX_DATA));
    } catch (...) {
        record_error(ADBHID_ERR_INTERNAL);
        return ADBHID_ERR_INTERNAL;
    }
    result = open_transport(runtime, candidate.serial, config.connect_timeout_ms, &device->socket_);
    if (result != ADBHID_OK) {
        return result;
    }
    const auto deadline = after(config.connect_timeout_ms);
    result = request_ok(&device->socket_, "shell,v2:" + path, deadline);
    if (result != ADBHID_OK) {
        return result;
    }
    for (;;) {
        {
            const std::lock_guard<std::mutex> lock(device->mutex_);
            if (device->hello_) {
                break;
            }
            if (device->exited_ || !device->present_) {
                // A stream the library could not read is not a failure to start the agent.
                const adbhid_result lost = device->latched_.result;
                const adbhid_result failure =
                    lost == ADBHID_ERR_INTERNAL || lost == ADBHID_ERR_PROTOCOL
                        ? lost
                        : ADBHID_ERR_AGENT_EXEC;
                record_error(failure, device->exit_code_);
                return failure;
            }
        }
        if (left_ms(deadline) == 0U) {
            record_error(ADBHID_ERR_TIMEOUT);
            return ADBHID_ERR_TIMEOUT;
        }
        device->pump(left_ms(deadline));
    }
    if (device->hello_version_ != ADBHID_FRAME_VERSION) {
        record_error(ADBHID_ERR_AGENT_VERSION, static_cast<std::int32_t>(device->hello_version_));
        return ADBHID_ERR_AGENT_VERSION;
    }
    if (device->hello_uhid_errno_ != 0U) {
        record_error(ADBHID_ERR_NO_UHID, static_cast<std::int32_t>(device->hello_uhid_errno_));
        return ADBHID_ERR_NO_UHID;
    }
    if (!device->runtime_->add(device.get())) {
        record_error(ADBHID_ERR_INTERNAL);
        return ADBHID_ERR_INTERNAL;
    }
    *out = device.release();
    return ADBHID_OK;
}

Device::~Device() noexcept {
    if (runtime_ != nullptr) {
        runtime_->remove(this);
    }
}

bool Device::present() const noexcept {
    const std::lock_guard<std::mutex> lock(mutex_);
    return present_;
}

bool Device::drained() const noexcept { return true; }

adbhid_result Device::cancel_all() noexcept { return ADBHID_OK; }

adbhid_result Device::latched_error(ErrorInfo* detail) noexcept {
    const std::lock_guard<std::mutex> lock(mutex_);
    if (latched_.result == ADBHID_OK) {
        return ADBHID_OK;
    }
    const ErrorInfo error = latched_;
    if (detail != nullptr) {
        *detail = error;
    }
    if (error.result != ADBHID_ERR_NO_DEVICE) {
        latched_ = ErrorInfo{};
        // What lost the device has been told once; from then on the device is simply gone.
        if (!present_) {
            latched_.result = ADBHID_ERR_NO_DEVICE;
        }
    }
    return error.result;
}

int Device::node_index(const std::uint16_t hid_id) const noexcept {
    for (std::size_t i = 0U; i < node_hid_.size(); ++i) {
        if (node_hid_[i] == hid_id) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

void Device::lose_locked(const adbhid_result result, const std::int32_t native_status,
                         const std::int32_t request) noexcept {
    if (present_) {
        present_ = false;
        if (latched_.result == ADBHID_OK) {
            latched_ = ErrorInfo{result, native_status, request, 0U, 0U, 0U, 0U};
        }
    }
    condition_.notify_all();
}

void Device::handle_frame_locked(const std::uint8_t* bytes, const std::size_t length) noexcept {
    // bytes: type, node, payload...
    const std::uint8_t type = bytes[0];
    const std::uint8_t node = bytes[1];
    const std::uint8_t* data = bytes + 2;
    const std::size_t data_length = length - 2U;
    switch (type) {
    case ADBHID_FRAME_HELLO:
        if (data_length >= ADBHID_HELLO_BYTES) {
            hello_ = true;
            hello_version_ = data[0];
            agent_sdk_ = data[1];
            hello_uhid_errno_ = adbhid_get_u32(data + 8);
        }
        break;
    case ADBHID_FRAME_STATUS:
        if (data_length >= ADBHID_STATUS_BYTES) {
            status_.valid = true;
            status_.request = data[0];
            status_.node = node;
            status_.error = adbhid_get_u32(data + 4);
        }
        break;
    case ADBHID_FRAME_OUTPUT: {
        // Only reached without a sink: handle_bytes gives the event to a sink itself.
        adbhid_event event{};
        if (!parse_event_locked(node, data, data_length, &event)) {
            break;
        }
        try {
            QueuedEvent queued{event.kind,
                               event.registration,
                               event.report_type,
                               event.report_id,
                               event.value,
                               event.control_token,
                               {}};
            if (event.length != 0U) {
                queued.data.assign(event.data, event.data + event.length);
            }
            Queue& queue = queues_[node];
            if (queue.events.size() >= kQueueDepth) {
                queue.events.pop_front();
                queue.dropped = true;
            }
            queue.events.push_back(std::move(queued));
        } catch (...) {
            // An event that cannot be stored is dropped like an overflow.
            queues_[node].dropped = true;
        }
        break;
    }
    case ADBHID_FRAME_ERROR:
        if (data_length >= ADBHID_ERROR_BYTES && present_ && latched_.result == ADBHID_OK) {
            latched_ = ErrorInfo{ADBHID_ERR_IO,
                                 static_cast<std::int32_t>(adbhid_get_u32(data + 4)),
                                 data[0],
                                 node < node_hid_.size() ? node_hid_[node] : std::uint16_t{0U},
                                 0U,
                                 0U,
                                 0U};
        }
        break;
    default:
        break;
    }
    condition_.notify_all();
}

bool Device::parse_event_locked(const std::uint8_t node, const std::uint8_t* data,
                                const std::size_t length, adbhid_event* event) const noexcept {
    if (length < ADBHID_OUTPUT_FIXED_BYTES || node >= node_hid_.size() || node_hid_[node] == 0U) {
        return false;
    }
    switch (data[0]) {
    case ADBHID_FRAME_OUT_REPORT:
        event->kind = ADBHID_EVENT_OUTPUT_REPORT;
        break;
    case ADBHID_FRAME_OUT_SET_REPORT:
        event->kind = ADBHID_EVENT_SET_REPORT;
        break;
    case ADBHID_FRAME_OUT_OPEN:
        event->kind = ADBHID_EVENT_OPEN;
        break;
    case ADBHID_FRAME_OUT_CLOSE:
        event->kind = ADBHID_EVENT_CLOSE;
        break;
    case ADBHID_FRAME_OUT_GET_REPORT:
        event->kind = ADBHID_EVENT_GET_REPORT;
        break;
    case ADBHID_FRAME_OUT_START:
        event->kind = ADBHID_EVENT_START;
        break;
    case ADBHID_FRAME_OUT_STOP:
        event->kind = ADBHID_EVENT_STOP;
        break;
    default:
        return false;
    }
    const HidInfo& info = node_info_[node];
    event->struct_size = static_cast<std::uint32_t>(sizeof(*event));
    event->registration = info.registration;
    event->length = length - ADBHID_OUTPUT_FIXED_BYTES;
    event->data = event->length != 0U ? data + ADBHID_OUTPUT_FIXED_BYTES : nullptr;
    // START carries the kernel's device flags where the others carry a report type.
    if (event->kind == ADBHID_EVENT_START) {
        event->value = data[1];
    } else {
        event->report_type = data[1];
    }
    // The agent reports the first byte of an Output report as its ID. It is one only when the
    // descriptor has Report IDs, which the library knows and the agent does not.
    if (event->kind == ADBHID_EVENT_OUTPUT_REPORT) {
        event->report_id = info.report_ids && event->length != 0U ? event->data[0] : 0U;
    } else {
        event->report_id = data[2];
    }
    // The library's uhid device number makes the agent's token unique on the Device.
    event->control_token =
        data[3] != 0U ? (static_cast<std::uint32_t>(node_hid_[node]) << 8U) | data[3] : 0U;
    return true;
}

void Device::handle_bytes(const std::uint8_t* data, const std::size_t length) noexcept {
    std::unique_lock<std::mutex> lock(mutex_);
    try {
        if (!decoder_.feed(data, length)) {
            lose_locked(ADBHID_ERR_PROTOCOL, 0, 0);
            return;
        }
        wire::ShellPacket packet;
        while (decoder_.next(&packet)) {
            if (packet.id == wire::kShellStdout) {
                frames_.insert(frames_.end(), packet.data.begin(), packet.data.end());
                std::size_t offset = 0U;
                for (;;) {
                    adbhid_frame frame;
                    std::size_t consumed = 0U;
                    const adbhid_frame_status split = adbhid_frame_split(
                        frames_.data() + offset, frames_.size() - offset, &frame, &consumed);
                    if (split == ADBHID_FRAME_INCOMPLETE) {
                        break;
                    }
                    if (split == ADBHID_FRAME_INVALID) {
                        lose_locked(ADBHID_ERR_PROTOCOL, 0, 0);
                        return;
                    }
                    if (config_.event_sink != nullptr && frame.type == ADBHID_FRAME_OUTPUT) {
                        adbhid_event event{};
                        if (parse_event_locked(frame.node, frame.data, frame.data_length, &event)) {
                            // Unlocked, so that the sink can reply. Only this thread touches
                            // frames_, so event.data stays where it is.
                            lock.unlock();
                            config_.event_sink(config_.event_user, &event);
                            lock.lock();
                        }
                    } else {
                        handle_frame_locked(frames_.data() + offset +
                                                ADBHID_FRAME_LENGTH_FIELD_BYTES,
                                            consumed - ADBHID_FRAME_LENGTH_FIELD_BYTES);
                    }
                    offset += consumed;
                }
                frames_.erase(frames_.begin(),
                              frames_.begin() + static_cast<std::ptrdiff_t>(offset));
            } else if (packet.id == wire::kShellStderr) {
                stderr_text_.append(reinterpret_cast<const char*>(packet.data.data()),
                                    packet.data.size());
                if (stderr_text_.size() > 512U) {
                    stderr_text_.erase(0U, stderr_text_.size() - 512U);
                }
            } else if (packet.id == wire::kShellExit) {
                exited_ = true;
                exit_code_ = packet.data.empty() ? 0 : packet.data[0];
                lose_locked(ADBHID_ERR_NO_DEVICE, exit_code_, 0);
            }
        }
        if (decoder_.bad()) {
            lose_locked(ADBHID_ERR_PROTOCOL, 0, 0);
        }
    } catch (...) {
        lose_locked(ADBHID_ERR_INTERNAL, 0, 0);
    }
    condition_.notify_all();
}

void Device::pump(const std::uint32_t timeout_ms) noexcept {
    std::uint8_t buffer[16384];
    std::uint32_t wait = timeout_ms;
    for (;;) {
        std::size_t received = 0U;
        const int error = socket_.receive_some(buffer, sizeof(buffer), &received, wait);
        if (error == 0) {
            handle_bytes(buffer, received);
            wait = 0U; // drain what else is ready without waiting again
            continue;
        }
        if (error == ECONNRESET) {
            const std::lock_guard<std::mutex> lock(mutex_);
            lose_locked(ADBHID_ERR_NO_DEVICE, error, 0);
        }
        return; // ETIMEDOUT: nothing more is ready
    }
}

adbhid_result Device::write_frame(const std::uint8_t type, const std::uint8_t node,
                                  const std::uint8_t* data, const std::size_t length,
                                  const std::uint32_t timeout_ms) noexcept {
    std::vector<std::uint8_t> bytes;
    try {
        bytes.resize(wire::kShellHeaderBytes + ADBHID_FRAME_HEADER_BYTES + length);
    } catch (...) {
        return ADBHID_ERR_INTERNAL;
    }
    if (adbhid_frame_write_header(bytes.data() + wire::kShellHeaderBytes, type, node, length) ==
        0U) {
        return ADBHID_ERR_OVERFLOW;
    }
    wire::shell_put_header(bytes.data(), wire::kShellStdin,
                           static_cast<std::uint32_t>(ADBHID_FRAME_HEADER_BYTES + length));
    if (length > 0U) {
        std::memcpy(bytes.data() + wire::kShellHeaderBytes + ADBHID_FRAME_HEADER_BYTES, data,
                    length);
    }
    const std::lock_guard<std::mutex> write_lock(write_mutex_);
    if (!present()) {
        return ADBHID_ERR_NO_DEVICE;
    }
    std::size_t sent = 0U;
    const int error = socket_.send_all(bytes.data(), bytes.size(), after(timeout_ms), &sent);
    if (error == 0) {
        return ADBHID_OK;
    }
    if (sent > 0U) {
        // The stream holds half a packet: nothing more can be said on it.
        const std::lock_guard<std::mutex> lock(mutex_);
        lose_locked(stream_result(error), error, type);
        return stream_result(error);
    }
    if (error == ETIMEDOUT) {
        return ADBHID_ERR_TIMEOUT;
    }
    const std::lock_guard<std::mutex> lock(mutex_);
    lose_locked(stream_result(error), error, type);
    return stream_result(error);
}

adbhid_result Device::wait_status(const std::uint8_t request, const std::uint8_t node,
                                  const std::uint32_t timeout_ms, std::uint32_t* error) noexcept {
    const auto deadline = after(timeout_ms);
    for (;;) {
        {
            std::unique_lock<std::mutex> lock(mutex_);
            if (status_.valid && status_.request == request && status_.node == node) {
                *error = status_.error;
                status_.valid = false;
                return ADBHID_OK;
            }
            if (!present_) {
                return ADBHID_ERR_NO_DEVICE;
            }
            if (event_thread_) {
                if (condition_.wait_until(lock, deadline) == std::cv_status::timeout &&
                    !(status_.valid && status_.request == request && status_.node == node)) {
                    return ADBHID_ERR_TIMEOUT;
                }
                continue;
            }
        }
        if (left_ms(deadline) == 0U) {
            return ADBHID_ERR_TIMEOUT;
        }
        pump(std::min<std::uint32_t>(left_ms(deadline), 10U));
    }
}

adbhid_result Device::register_hid(const std::uint16_t hid_id, const HidInfo& info,
                                   const Identity& identity, const std::vector<ControlRule>& rules,
                                   const std::uint8_t* descriptor,
                                   const std::size_t descriptor_length,
                                   const std::uint32_t control_timeout_ms) noexcept {
    int index = -1;
    for (std::size_t i = 0U; i < node_hid_.size(); ++i) {
        if (node_hid_[i] == 0U) {
            index = static_cast<int>(i);
            break;
        }
    }
    if (index < 0) {
        record_error(ADBHID_ERR_OVERFLOW, 0, ADBHID_FRAME_CREATE, hid_id);
        return ADBHID_ERR_OVERFLOW;
    }
    const auto node = static_cast<std::uint8_t>(index);
    if (identity.name.size() >= ADBHID_NAME_BYTES || identity.phys.size() >= ADBHID_PHYS_BYTES ||
        identity.uniq.size() >= ADBHID_UNIQ_BYTES || descriptor_length > ADBHID_FRAME_MAX_DATA) {
        record_error(ADBHID_ERR_OVERFLOW, 0, ADBHID_FRAME_CREATE, hid_id);
        return ADBHID_ERR_OVERFLOW;
    }
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        status_.valid = false;
        queues_[node].clear();
        // Named before the first frame: the phone may ask while the uhid device is created.
        node_hid_[node] = hid_id;
        node_info_[node] = info;
    }
    const adbhid_result created = create_hid(node, hid_id, identity, rules, descriptor,
                                             descriptor_length, control_timeout_ms);
    if (created != ADBHID_OK) {
        const std::lock_guard<std::mutex> lock(mutex_);
        node_hid_[node] = 0U;
    }
    return created;
}

adbhid_result Device::create_hid(const std::uint8_t node, const std::uint16_t hid_id,
                                 const Identity& identity, const std::vector<ControlRule>& rules,
                                 const std::uint8_t* descriptor,
                                 const std::size_t descriptor_length,
                                 const std::uint32_t control_timeout_ms) noexcept {
    for (std::size_t i = 0U; i < rules.size(); ++i) {
        const adbhid_result result = send_rule(node, hid_id, i, rules[i], control_timeout_ms);
        if (result != ADBHID_OK) {
            static_cast<void>(
                write_frame(ADBHID_FRAME_DESTROY, node, nullptr, 0U, control_timeout_ms));
            return result;
        }
    }
    std::vector<std::uint8_t> body;
    try {
        body.assign(ADBHID_CREATE_FIXED_BYTES + descriptor_length, 0U);
    } catch (...) {
        record_error(ADBHID_ERR_INTERNAL);
        return ADBHID_ERR_INTERNAL;
    }
    adbhid_put_u16(body.data(), identity.bus);
    adbhid_put_u32(body.data() + 4, identity.vendor);
    adbhid_put_u32(body.data() + 8, identity.product);
    adbhid_put_u32(body.data() + 12, identity.version);
    adbhid_put_u32(body.data() + 16, identity.country);
    std::memcpy(body.data() + 20, identity.name.data(), identity.name.size());
    std::memcpy(body.data() + 20 + ADBHID_NAME_BYTES, identity.phys.data(), identity.phys.size());
    std::memcpy(body.data() + 20 + ADBHID_NAME_BYTES + ADBHID_PHYS_BYTES, identity.uniq.data(),
                identity.uniq.size());
    adbhid_put_u16(body.data() + ADBHID_CREATE_FIXED_BYTES - 2U,
                   static_cast<std::uint16_t>(descriptor_length));
    if (descriptor_length > 0U) {
        std::memcpy(body.data() + ADBHID_CREATE_FIXED_BYTES, descriptor, descriptor_length);
    }
    adbhid_result result =
        write_frame(ADBHID_FRAME_CREATE, node, body.data(), body.size(), control_timeout_ms);
    std::uint32_t error = 0U;
    if (result == ADBHID_OK) {
        result = wait_status(ADBHID_FRAME_CREATE, node, control_timeout_ms, &error);
    }
    if (result == ADBHID_OK && error != 0U) {
        record_error(ADBHID_ERR_STALL, static_cast<std::int32_t>(error), ADBHID_FRAME_CREATE,
                     hid_id, 0U, static_cast<std::uint32_t>(descriptor_length));
        return ADBHID_ERR_STALL;
    }
    if (result != ADBHID_OK) {
        record_error(result, 0, ADBHID_FRAME_CREATE, hid_id, 0U,
                     static_cast<std::uint32_t>(descriptor_length));
        return result;
    }
    return ADBHID_OK;
}

adbhid_result Device::send_rule(const std::uint8_t node, const std::uint16_t hid_id,
                                const std::size_t index, const ControlRule& rule,
                                const std::uint32_t control_timeout_ms) noexcept {
    if (rule.bytes.size() > ADBHID_FRAME_MAX_DATA || index >= ADBHID_AGENT_MAX_RULES) {
        record_error(ADBHID_ERR_OVERFLOW, 0, ADBHID_FRAME_RULE, hid_id);
        return ADBHID_ERR_OVERFLOW;
    }
    std::vector<std::uint8_t> body;
    try {
        body.resize(ADBHID_RULE_FIXED_BYTES + rule.bytes.size());
    } catch (...) {
        record_error(ADBHID_ERR_INTERNAL);
        return ADBHID_ERR_INTERNAL;
    }
    body[0] = static_cast<std::uint8_t>(index);
    body[1] = rule.direction;
    body[2] = rule.report_type;
    body[3] = rule.match_report_id;
    body[4] = rule.report_id;
    body[5] = rule.action;
    body[6] = rule.when_late;
    body[7] = 0U;
    adbhid_put_u16(body.data() + 8, rule.timeout_ms);
    adbhid_put_u16(body.data() + 10, static_cast<std::uint16_t>(rule.bytes.size()));
    if (!rule.bytes.empty()) {
        std::memcpy(body.data() + ADBHID_RULE_FIXED_BYTES, rule.bytes.data(), rule.bytes.size());
    }
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        status_.valid = false;
    }
    adbhid_result result =
        write_frame(ADBHID_FRAME_RULE, node, body.data(), body.size(), control_timeout_ms);
    std::uint32_t error = 0U;
    if (result == ADBHID_OK) {
        result = wait_status(ADBHID_FRAME_RULE, node, control_timeout_ms, &error);
    }
    if (result == ADBHID_OK && error != 0U) {
        record_error(ADBHID_ERR_STALL, static_cast<std::int32_t>(error), ADBHID_FRAME_RULE, hid_id);
        return ADBHID_ERR_STALL;
    }
    if (result != ADBHID_OK) {
        record_error(result, 0, ADBHID_FRAME_RULE, hid_id);
    }
    return result;
}

adbhid_result Device::set_rule(const std::uint16_t hid_id, const std::size_t index,
                               const ControlRule& rule,
                               const std::uint32_t control_timeout_ms) noexcept {
    int node = -1;
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        if (!present_) {
            return ADBHID_ERR_NO_DEVICE;
        }
        node = node_index(hid_id);
    }
    if (node < 0) {
        record_error(ADBHID_ERR_NO_DEVICE, 0, ADBHID_FRAME_RULE, hid_id);
        return ADBHID_ERR_NO_DEVICE;
    }
    return send_rule(static_cast<std::uint8_t>(node), hid_id, index, rule, control_timeout_ms);
}

adbhid_result Device::reply(const std::uint16_t hid_id, const std::uint8_t token,
                            const std::uint8_t action, const std::uint8_t* data,
                            const std::size_t length,
                            const std::uint32_t send_timeout_ms) noexcept {
    int node = -1;
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        if (!present_) {
            record_error(ADBHID_ERR_NO_DEVICE, 0, ADBHID_FRAME_REPLY, hid_id);
            return ADBHID_ERR_NO_DEVICE;
        }
        node = node_index(hid_id);
    }
    if (node < 0) {
        return ADBHID_OK; // the uhid device is gone, and the request with it
    }
    if (length > ADBHID_FRAME_MAX_DATA) {
        record_error(ADBHID_ERR_OVERFLOW, 0, ADBHID_FRAME_REPLY, hid_id);
        return ADBHID_ERR_OVERFLOW;
    }
    std::vector<std::uint8_t> body;
    try {
        body.resize(ADBHID_REPLY_FIXED_BYTES + length);
    } catch (...) {
        record_error(ADBHID_ERR_INTERNAL);
        return ADBHID_ERR_INTERNAL;
    }
    body[0] = token;
    body[1] = action;
    adbhid_put_u16(body.data() + 2, static_cast<std::uint16_t>(length));
    if (length != 0U) {
        std::memcpy(body.data() + ADBHID_REPLY_FIXED_BYTES, data, length);
    }
    const adbhid_result result = write_frame(ADBHID_FRAME_REPLY, static_cast<std::uint8_t>(node),
                                             body.data(), body.size(), send_timeout_ms);
    if (result != ADBHID_OK) {
        record_error(result, 0, ADBHID_FRAME_REPLY, hid_id);
    }
    return result;
}

adbhid_result Device::unregister_hid(const std::uint16_t hid_id,
                                     const std::uint32_t control_timeout_ms) noexcept {
    int index = -1;
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        index = node_index(hid_id);
        if (!present_) {
            return ADBHID_ERR_NO_DEVICE;
        }
    }
    if (index < 0) {
        return ADBHID_OK; // the agent has no such device: nothing to destroy
    }
    const auto node = static_cast<std::uint8_t>(index);
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        status_.valid = false;
    }
    adbhid_result result = write_frame(ADBHID_FRAME_DESTROY, node, nullptr, 0U, control_timeout_ms);
    std::uint32_t error = 0U;
    if (result == ADBHID_OK) {
        result = wait_status(ADBHID_FRAME_DESTROY, node, control_timeout_ms, &error);
    }
    if (result != ADBHID_OK) {
        record_error(result, 0, ADBHID_FRAME_DESTROY, hid_id);
        return result;
    }
    const std::lock_guard<std::mutex> lock(mutex_);
    node_hid_[node] = 0U;
    queues_[node].clear();
    if (error != 0U && error != static_cast<std::uint32_t>(ENOENT)) {
        record_error(ADBHID_ERR_STALL, static_cast<std::int32_t>(error), ADBHID_FRAME_DESTROY,
                     hid_id);
        return ADBHID_ERR_STALL;
    }
    return ADBHID_OK;
}

adbhid_result Device::acquire(const std::uint16_t hid_id, const std::size_t report_length,
                              void* user, const Completion completion,
                              PreparedTransfer* out) noexcept {
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        if (!present_) {
            record_error(ADBHID_ERR_NO_DEVICE, 0, ADBHID_FRAME_INPUT, hid_id);
            return ADBHID_ERR_NO_DEVICE;
        }
        pending_node_ = node_index(hid_id);
    }
    if (pending_node_ < 0) {
        record_error(ADBHID_ERR_NO_DEVICE, 0, ADBHID_FRAME_INPUT, hid_id);
        return ADBHID_ERR_NO_DEVICE;
    }
    const std::size_t capacity =
        scratch_.size() - wire::kShellHeaderBytes - ADBHID_FRAME_HEADER_BYTES;
    if (report_length == 0U || report_length > capacity) {
        record_error(ADBHID_ERR_OVERFLOW, 0, ADBHID_FRAME_INPUT, hid_id, 0U,
                     static_cast<std::uint32_t>(report_length));
        return ADBHID_ERR_OVERFLOW;
    }
    pending_ = true;
    pending_user_ = user;
    pending_completion_ = completion;
    pending_hid_ = hid_id;
    out->slot = this;
    out->payload = scratch_.data() + wire::kShellHeaderBytes + ADBHID_FRAME_HEADER_BYTES;
    out->capacity = capacity;
    return ADBHID_OK;
}

void Device::abandon(PreparedTransfer) noexcept { pending_ = false; }

adbhid_result Device::submit(const PreparedTransfer prepared, const std::size_t report_length,
                             const std::uint16_t report_id,
                             const std::uint32_t send_timeout_ms) noexcept {
    static_cast<void>(prepared);
    pending_ = false;
    const Completion completion = pending_completion_;
    void* const user = pending_user_;
    std::uint8_t* const frame = scratch_.data() + wire::kShellHeaderBytes;
    adbhid_frame_write_header(frame, ADBHID_FRAME_INPUT, static_cast<std::uint8_t>(pending_node_),
                              report_length);
    wire::shell_put_header(scratch_.data(), wire::kShellStdin,
                           static_cast<std::uint32_t>(ADBHID_FRAME_HEADER_BYTES + report_length));
    const std::size_t total = wire::kShellHeaderBytes + ADBHID_FRAME_HEADER_BYTES + report_length;
    std::unique_lock<std::mutex> write_lock(write_mutex_);
    std::size_t sent = 0U;
    const int error = socket_.send_all(scratch_.data(), total, after(send_timeout_ms), &sent);
    adbhid_result result = ADBHID_OK;
    std::int32_t native = 0;
    if (error != 0) {
        const bool refused = sent == 0U;
        result = error == ETIMEDOUT ? ADBHID_ERR_TIMEOUT : stream_result(error);
        // Nothing written: not accepted (negative), so the state stays pending for a retry. Half
        // a packet written: accepted but unknown, and the stream cannot be used any more.
        native = refused ? -error : error;
        if (!refused || error != ETIMEDOUT) {
            const std::lock_guard<std::mutex> lock(mutex_);
            lose_locked(result, error, ADBHID_FRAME_INPUT);
        }
        record_error(result, error, ADBHID_FRAME_INPUT, pending_hid_, 0U,
                     static_cast<std::uint32_t>(report_length));
    }
    write_lock.unlock();
    static_cast<void>(report_id);
    if (completion != nullptr) {
        completion(user, result, native);
    }
    return result;
}

adbhid_result Device::take_event(const std::uint16_t hid_id, QueuedEvent* out,
                                 bool* dropped) noexcept {
    const std::lock_guard<std::mutex> lock(mutex_);
    const int index = node_index(hid_id);
    if (index < 0) {
        return ADBHID_ERR_TIMEOUT;
    }
    Queue& queue = queues_[static_cast<std::size_t>(index)];
    *dropped = queue.dropped;
    if (queue.dropped) {
        queue.dropped = false;
        return ADBHID_ERR_OVERFLOW;
    }
    if (queue.events.empty()) {
        return ADBHID_ERR_TIMEOUT;
    }
    *out = std::move(queue.events.front());
    queue.events.pop_front();
    return ADBHID_OK;
}

void Device::requeue_event(const std::uint16_t hid_id, QueuedEvent&& event) noexcept {
    const std::lock_guard<std::mutex> lock(mutex_);
    const int index = node_index(hid_id);
    if (index < 0) {
        return;
    }
    try {
        queues_[static_cast<std::size_t>(index)].events.push_front(std::move(event));
    } catch (...) {
        queues_[static_cast<std::size_t>(index)].dropped = true;
    }
}

adbhid_result Device::close(const std::uint32_t timeout_ms) noexcept {
    const auto deadline = after(timeout_ms);
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        if (!present_) {
            return ADBHID_OK;
        }
    }
    std::uint8_t packet[wire::kShellHeaderBytes];
    wire::shell_put_header(packet, wire::kShellCloseStdin, 0U);
    std::size_t sent = 0U;
    {
        const std::lock_guard<std::mutex> write_lock(write_mutex_);
        static_cast<void>(socket_.send_all(packet, sizeof(packet), deadline, &sent));
    }
    for (;;) {
        {
            std::unique_lock<std::mutex> lock(mutex_);
            if (exited_ || !present_) {
                return ADBHID_OK;
            }
            if (event_thread_) {
                if (condition_.wait_until(lock, deadline) == std::cv_status::timeout) {
                    return exited_ || !present_ ? ADBHID_OK : ADBHID_ERR_TIMEOUT;
                }
                continue;
            }
        }
        if (left_ms(deadline) == 0U) {
            return ADBHID_ERR_TIMEOUT;
        }
        pump(std::min<std::uint32_t>(left_ms(deadline), 10U));
    }
}

} // namespace adb::transport
