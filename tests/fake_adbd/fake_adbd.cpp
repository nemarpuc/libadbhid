// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
#include "fake_adbd.hpp"

#include "adbhid_frames.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <list>
#include <mutex>
#include <thread>

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
using socket_t = SOCKET;
static constexpr socket_t kBadSocket = INVALID_SOCKET;
static constexpr int kSendFlags = 0;
static void close_socket(socket_t s) { ::closesocket(s); }
static void shutdown_both(socket_t s) { ::shutdown(s, SD_BOTH); }
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
using socket_t = int;
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif
static constexpr socket_t kBadSocket = -1;
static constexpr int kSendFlags = MSG_NOSIGNAL;
static void close_socket(socket_t s) { ::close(s); }
static void shutdown_both(socket_t s) { ::shutdown(s, SHUT_RDWR); }
#endif

namespace fake {

namespace {

thread_local bool t_server_thread = false;

bool read_exact(socket_t s, std::uint8_t* out, std::size_t length) {
    std::size_t done = 0U;
    while (done < length) {
        const auto got =
            ::recv(s, reinterpret_cast<char*>(out + done), static_cast<int>(length - done), 0);
        if (got <= 0) {
            return false;
        }
        done += static_cast<std::size_t>(got);
    }
    return true;
}

bool write_all(socket_t s, const std::uint8_t* data, std::size_t length) {
    std::size_t done = 0U;
    while (done < length) {
        const auto sent = ::send(s, reinterpret_cast<const char*>(data + done),
                                 static_cast<int>(length - done), kSendFlags);
        if (sent <= 0) {
            return false;
        }
        done += static_cast<std::size_t>(sent);
    }
    return true;
}

bool write_text(socket_t s, const std::string& text) {
    return write_all(s, reinterpret_cast<const std::uint8_t*>(text.data()), text.size());
}

std::string hex4(std::size_t value) {
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%04zx", value);
    return buffer;
}

bool write_fail(socket_t s, const std::string& message) {
    return write_text(s, "FAIL" + hex4(message.size()) + message);
}

void put_shell(std::vector<std::uint8_t>* out, std::uint8_t id, const std::uint8_t* data,
               std::size_t length) {
    out->push_back(id);
    for (int i = 0; i < 4; ++i) {
        out->push_back(static_cast<std::uint8_t>((length >> (8 * i)) & 0xFFU));
    }
    out->insert(out->end(), data, data + length);
}

std::vector<std::uint8_t> frame(std::uint8_t type, std::uint8_t node,
                                const std::vector<std::uint8_t>& payload) {
    std::vector<std::uint8_t> bytes(ADBHID_FRAME_HEADER_BYTES);
    adbhid_frame_write_header(bytes.data(), type, node, payload.size());
    bytes.resize(bytes.size() + payload.size());
    std::copy(payload.begin(), payload.end(),
              bytes.end() - static_cast<std::ptrdiff_t>(payload.size()));
    return bytes;
}

std::string cstring(const std::uint8_t* data, std::size_t capacity) {
    std::size_t length = 0U;
    while (length < capacity && data[length] != 0U) {
        ++length;
    }
    return std::string(reinterpret_cast<const char*>(data), length);
}

} // namespace

bool on_server_thread() noexcept { return t_server_thread; }

struct Server::Impl {
    mutable std::mutex mutex;
    mutable std::condition_variable condition;
    socket_t listener{kBadSocket};
    std::uint16_t port{};
    std::atomic<bool> stopping{false};
    std::thread acceptor;
    std::list<std::thread> workers;
    std::vector<socket_t> open_sockets;

    std::vector<PhoneConfig> phones;
    std::vector<std::string> pushed_paths;
    std::vector<std::vector<std::uint8_t>> pushed_files;
    std::vector<std::uint32_t> pushed_modes;
    std::vector<std::string> existing; /* paths that exist on the phone (all phones share one fs) */
    std::size_t agent_starts{0U};
    std::size_t agent_exits{0U};
    std::vector<Created> created;
    std::vector<std::uint8_t> destroyed;
    std::vector<Input> inputs;
    std::vector<Rule> rules;
    std::vector<Reply> replies;
    std::size_t transport_requests{0U};
    std::vector<std::string> shell_commands;
    socket_t agent_socket{kBadSocket};
    std::mutex agent_write_mutex;

    const PhoneConfig* find(const std::string& serial) {
        for (const auto& phone : phones) {
            if (phone.serial == serial) {
                return &phone;
            }
        }
        return nullptr;
    }

    void serve(socket_t s);
    bool handle_shell(socket_t s, const PhoneConfig& phone, const std::string& command);
    void run_agent(socket_t s, const PhoneConfig& phone);
    bool handle_sync(socket_t s);
    bool agent_send(socket_t s, const std::vector<std::uint8_t>& bytes);
};

bool Server::Impl::agent_send(socket_t s, const std::vector<std::uint8_t>& bytes) {
    std::vector<std::uint8_t> packet;
    put_shell(&packet, 1U, bytes.data(), bytes.size());
    const std::lock_guard<std::mutex> lock(agent_write_mutex);
    return write_all(s, packet.data(), packet.size());
}

bool Server::Impl::handle_sync(socket_t s) {
    std::string path;
    std::uint32_t mode = 0U;
    std::vector<std::uint8_t> file;
    bool receiving = false;
    for (;;) {
        std::uint8_t header[8];
        if (!read_exact(s, header, sizeof(header))) {
            return false;
        }
        const std::uint32_t value = static_cast<std::uint32_t>(header[4]) |
                                    (static_cast<std::uint32_t>(header[5]) << 8) |
                                    (static_cast<std::uint32_t>(header[6]) << 16) |
                                    (static_cast<std::uint32_t>(header[7]) << 24);
        const std::string id(reinterpret_cast<const char*>(header), 4U);
        if (id == "STAT") {
            std::string name(value, '\0');
            if (value != 0U &&
                !read_exact(s, reinterpret_cast<std::uint8_t*>(name.data()), value)) {
                return false;
            }
            std::uint32_t found_mode = 0U;
            std::uint32_t size = 0U;
            {
                const std::lock_guard<std::mutex> lock(mutex);
                for (std::size_t i = 0U; i < pushed_paths.size(); ++i) {
                    if (pushed_paths[i] == name) {
                        found_mode = pushed_modes[i];
                        size = static_cast<std::uint32_t>(pushed_files[i].size());
                    }
                }
            }
            std::uint8_t reply[16];
            std::memcpy(reply, "STAT", 4U);
            const std::uint32_t fields[3] = {found_mode, size, 0U};
            for (int f = 0; f < 3; ++f) {
                for (int i = 0; i < 4; ++i) {
                    reply[4 + f * 4 + i] =
                        static_cast<std::uint8_t>((fields[f] >> (8 * i)) & 0xFFU);
                }
            }
            if (!write_all(s, reply, sizeof(reply))) {
                return false;
            }
        } else if (id == "SEND") {
            std::string target(value, '\0');
            if (value != 0U &&
                !read_exact(s, reinterpret_cast<std::uint8_t*>(target.data()), value)) {
                return false;
            }
            const std::size_t comma = target.rfind(',');
            path = target.substr(0U, comma);
            mode = comma == std::string::npos ? 0U
                                              : static_cast<std::uint32_t>(std::strtoul(
                                                    target.c_str() + comma + 1U, nullptr, 10));
            file.clear();
            receiving = true;
        } else if (id == "DATA" && receiving) {
            const std::size_t at = file.size();
            file.resize(at + value);
            if (value != 0U && !read_exact(s, file.data() + at, value)) {
                return false;
            }
        } else if (id == "DONE" && receiving) {
            {
                const std::lock_guard<std::mutex> lock(mutex);
                pushed_paths.push_back(path);
                pushed_files.push_back(file);
                pushed_modes.push_back(mode);
            }
            condition.notify_all();
            std::uint8_t reply[8] = {'O', 'K', 'A', 'Y', 0, 0, 0, 0};
            if (!write_all(s, reply, sizeof(reply))) {
                return false;
            }
            receiving = false;
        } else if (id == "QUIT") {
            return true;
        } else {
            return false;
        }
    }
}

void Server::Impl::run_agent(socket_t s, const PhoneConfig& phone) {
    {
        const std::lock_guard<std::mutex> lock(mutex);
        ++agent_starts;
        agent_socket = s;
    }
    condition.notify_all();
    std::vector<std::uint8_t> hello(ADBHID_HELLO_BYTES, 0U);
    hello[0] = phone.agent_version;
    hello[1] = phone.agent_sdk;
    hello[2] = static_cast<std::uint8_t>(ADBHID_AGENT_MAX_NODES);
    adbhid_put_u32(hello.data() + 4, 2000U);
    adbhid_put_u32(hello.data() + 8, phone.uhid_errno);
    bool alive = agent_send(s, frame(ADBHID_FRAME_HELLO, 0U, hello));
    std::vector<std::uint8_t> stream;
    std::vector<std::uint8_t> pending; /* shell packet bytes */
    std::size_t input_count = 0U;
    while (alive) {
        std::uint8_t chunk[4096];
        const auto got = ::recv(s, reinterpret_cast<char*>(chunk), sizeof(chunk), 0);
        if (got <= 0) {
            break;
        }
        pending.insert(pending.end(), chunk, chunk + got);
        for (;;) {
            if (pending.size() < 5U) {
                break;
            }
            const std::uint32_t length = static_cast<std::uint32_t>(pending[1]) |
                                         (static_cast<std::uint32_t>(pending[2]) << 8) |
                                         (static_cast<std::uint32_t>(pending[3]) << 16) |
                                         (static_cast<std::uint32_t>(pending[4]) << 24);
            if (pending.size() < 5U + length) {
                break;
            }
            const std::uint8_t id = pending[0];
            if (id == 0U) {
                stream.insert(stream.end(), pending.begin() + 5, pending.begin() + 5 + length);
            } else if (id == 4U) {
                alive = false;
            }
            pending.erase(pending.begin(), pending.begin() + 5 + length);
        }
        for (;;) {
            adbhid_frame parsed;
            std::size_t consumed = 0U;
            const adbhid_frame_status status =
                adbhid_frame_split(stream.data(), stream.size(), &parsed, &consumed);
            if (status != ADBHID_FRAME_COMPLETE) {
                if (status == ADBHID_FRAME_INVALID) {
                    alive = false;
                }
                break;
            }
            const std::vector<std::uint8_t> payload(parsed.data, parsed.data + parsed.data_length);
            const std::uint8_t node = parsed.node;
            const std::uint8_t type = parsed.type;
            stream.erase(stream.begin(), stream.begin() + static_cast<std::ptrdiff_t>(consumed));
            if (type == ADBHID_FRAME_CREATE && payload.size() >= ADBHID_CREATE_FIXED_BYTES) {
                Created item;
                item.node = node;
                item.bus = adbhid_get_u16(payload.data());
                item.vendor = adbhid_get_u32(payload.data() + 4);
                item.product = adbhid_get_u32(payload.data() + 8);
                item.version = adbhid_get_u32(payload.data() + 12);
                item.country = adbhid_get_u32(payload.data() + 16);
                item.name = cstring(payload.data() + 20, ADBHID_NAME_BYTES);
                item.phys = cstring(payload.data() + 20 + ADBHID_NAME_BYTES, ADBHID_PHYS_BYTES);
                item.uniq = cstring(payload.data() + 20 + ADBHID_NAME_BYTES + ADBHID_PHYS_BYTES,
                                    ADBHID_UNIQ_BYTES);
                const std::size_t at =
                    20U + ADBHID_NAME_BYTES + ADBHID_PHYS_BYTES + ADBHID_UNIQ_BYTES;
                const std::size_t descriptor_length = adbhid_get_u16(payload.data() + at);
                if (payload.size() >= at + 2U + descriptor_length) {
                    item.descriptor.assign(
                        payload.begin() + static_cast<std::ptrdiff_t>(at + 2U),
                        payload.begin() + static_cast<std::ptrdiff_t>(at + 2U + descriptor_length));
                }
                {
                    const std::lock_guard<std::mutex> lock(mutex);
                    created.push_back(std::move(item));
                }
                condition.notify_all();
                std::vector<std::uint8_t> status_payload(ADBHID_STATUS_BYTES, 0U);
                status_payload[0] = ADBHID_FRAME_CREATE;
                adbhid_put_u32(status_payload.data() + 4, phone.create_errno);
                alive = alive && agent_send(s, frame(ADBHID_FRAME_STATUS, node, status_payload));
            } else if (type == ADBHID_FRAME_RULE && payload.size() >= ADBHID_RULE_FIXED_BYTES) {
                Rule item;
                item.node = node;
                item.index = payload[0];
                item.direction = payload[1];
                item.report_type = payload[2];
                item.match_report_id = payload[3];
                item.report_id = payload[4];
                item.action = payload[5];
                item.when_late = payload[6];
                item.timeout_ms = adbhid_get_u16(payload.data() + 8);
                const std::size_t length = adbhid_get_u16(payload.data() + 10);
                if (payload.size() >= ADBHID_RULE_FIXED_BYTES + length) {
                    item.bytes.assign(payload.begin() + ADBHID_RULE_FIXED_BYTES,
                                      payload.begin() + static_cast<std::ptrdiff_t>(
                                                            ADBHID_RULE_FIXED_BYTES + length));
                }
                {
                    const std::lock_guard<std::mutex> lock(mutex);
                    rules.push_back(std::move(item));
                }
                std::vector<std::uint8_t> status_payload(ADBHID_STATUS_BYTES, 0U);
                status_payload[0] = ADBHID_FRAME_RULE;
                alive = alive && agent_send(s, frame(ADBHID_FRAME_STATUS, node, status_payload));
            } else if (type == ADBHID_FRAME_REPLY && payload.size() >= ADBHID_REPLY_FIXED_BYTES) {
                Reply item;
                item.node = node;
                item.token = payload[0];
                item.action = payload[1];
                const std::size_t length = adbhid_get_u16(payload.data() + 2);
                if (payload.size() >= ADBHID_REPLY_FIXED_BYTES + length) {
                    item.bytes.assign(payload.begin() + ADBHID_REPLY_FIXED_BYTES,
                                      payload.begin() + static_cast<std::ptrdiff_t>(
                                                            ADBHID_REPLY_FIXED_BYTES + length));
                }
                {
                    const std::lock_guard<std::mutex> lock(mutex);
                    replies.push_back(std::move(item));
                }
                condition.notify_all();
            } else if (type == ADBHID_FRAME_INPUT) {
                {
                    const std::lock_guard<std::mutex> lock(mutex);
                    inputs.push_back(Input{node, payload});
                }
                condition.notify_all();
                ++input_count;
                if (phone.die_after_inputs != 0U && input_count >= phone.die_after_inputs) {
                    alive = false;
                }
            } else if (type == ADBHID_FRAME_DESTROY) {
                {
                    const std::lock_guard<std::mutex> lock(mutex);
                    destroyed.push_back(node);
                }
                condition.notify_all();
                std::vector<std::uint8_t> status_payload(ADBHID_STATUS_BYTES, 0U);
                status_payload[0] = ADBHID_FRAME_DESTROY;
                alive = alive && agent_send(s, frame(ADBHID_FRAME_STATUS, node, status_payload));
            }
        }
    }
    {
        const std::lock_guard<std::mutex> lock(mutex);
        if (agent_socket == s) {
            agent_socket = kBadSocket;
        }
        ++agent_exits;
    }
    const std::uint8_t exit_code = 0U;
    std::vector<std::uint8_t> packet;
    put_shell(&packet, 3U, &exit_code, 1U);
    {
        const std::lock_guard<std::mutex> lock(agent_write_mutex);
        write_all(s, packet.data(), packet.size());
    }
    condition.notify_all();
}

bool Server::Impl::handle_shell(socket_t s, const PhoneConfig& phone, const std::string& command) {
    {
        const std::lock_guard<std::mutex> lock(mutex);
        shell_commands.push_back(command);
    }
    if (!write_text(s, "OKAY")) {
        return false;
    }
    if (command.rfind("getprop ro.product.cpu.abilist", 0U) == 0U) {
        std::vector<std::uint8_t> packet;
        const std::string out = phone.abilist + "\n";
        put_shell(&packet, 1U, reinterpret_cast<const std::uint8_t*>(out.data()), out.size());
        const std::uint8_t code = 0U;
        put_shell(&packet, 3U, &code, 1U);
        return write_all(s, packet.data(), packet.size());
    }
    bool pushed = false;
    {
        const std::lock_guard<std::mutex> lock(mutex);
        pushed = std::find(pushed_paths.begin(), pushed_paths.end(), command) != pushed_paths.end();
    }
    if (!pushed || phone.exec_fails) {
        const std::string message = command + ": inaccessible or not found\n";
        std::vector<std::uint8_t> packet;
        put_shell(&packet, 2U, reinterpret_cast<const std::uint8_t*>(message.data()),
                  message.size());
        const std::uint8_t code = phone.exec_fails ? 126U : 127U;
        put_shell(&packet, 3U, &code, 1U);
        return write_all(s, packet.data(), packet.size());
    }
    run_agent(s, phone);
    return false;
}

void Server::Impl::serve(socket_t s) {
    const PhoneConfig* selected = nullptr;
    PhoneConfig phone;
    for (;;) {
        std::uint8_t length_text[4];
        if (!read_exact(s, length_text, sizeof(length_text))) {
            return;
        }
        std::size_t length = 0U;
        for (const std::uint8_t digit : length_text) {
            length = length * 16U + (digit <= '9'
                                         ? static_cast<std::size_t>(digit - '0')
                                         : static_cast<std::size_t>((digit | 0x20U) - 'a' + 10));
        }
        std::string request(length, '\0');
        if (length != 0U &&
            !read_exact(s, reinterpret_cast<std::uint8_t*>(request.data()), length)) {
            return;
        }
        if (request == "host:devices-l") {
            std::string text;
            {
                const std::lock_guard<std::mutex> lock(mutex);
                for (const auto& item : phones) {
                    text += item.serial + "\t" + item.state +
                            " product:fake_product model:Fake_Phone device:fake_device "
                            "transport_id:" +
                            std::to_string(1U + static_cast<unsigned>(&item - phones.data())) +
                            "\n";
                }
            }
            write_text(s, "OKAY" + hex4(text.size()) + text);
            return;
        }
        if (request.rfind("host:transport:", 0U) == 0U) {
            const std::string serial = request.substr(15U);
            {
                const std::lock_guard<std::mutex> lock(mutex);
                ++transport_requests;
                selected = find(serial);
                if (selected != nullptr) {
                    phone = *selected;
                }
            }
            if (selected == nullptr) {
                write_fail(s, "device '" + serial + "' not found");
                return;
            }
            if (phone.state == "unauthorized") {
                write_fail(s, "device unauthorized.");
                return;
            }
            if (phone.refuse_transport) {
                write_fail(s, "closed");
                return;
            }
            if (!write_text(s, "OKAY")) {
                return;
            }
            continue;
        }
        if (selected == nullptr) {
            write_fail(s, "unknown host service");
            return;
        }
        if (request == "sync:") {
            if (phone.reject_sync) {
                write_fail(s, "sync refused");
                return;
            }
            if (!write_text(s, "OKAY")) {
                return;
            }
            handle_sync(s);
            return;
        }
        if (request.rfind("shell,v2:", 0U) == 0U) {
            handle_shell(s, phone, request.substr(9U));
            return;
        }
        write_fail(s, "unknown service");
        return;
    }
}

Server::Server() : impl_(new Impl()) {}

Server::~Server() { stop(); }

bool Server::start() {
#if defined(_WIN32)
    WSADATA data;
    ::WSAStartup(MAKEWORD(2, 2), &data);
#endif
    Impl& i = *impl_;
    i.listener = ::socket(AF_INET, SOCK_STREAM, 0);
    if (i.listener == kBadSocket) {
        return false;
    }
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = 0;
    if (::bind(i.listener, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0 ||
        ::listen(i.listener, 16) != 0) {
        return false;
    }
#if defined(_WIN32)
    int size = sizeof(address);
#else
    socklen_t size = sizeof(address);
#endif
    if (::getsockname(i.listener, reinterpret_cast<sockaddr*>(&address), &size) != 0) {
        return false;
    }
    i.port = ntohs(address.sin_port);
    i.acceptor = std::thread([&i] {
        t_server_thread = true;
        while (!i.stopping.load()) {
            const socket_t client = ::accept(i.listener, nullptr, nullptr);
            if (client == kBadSocket) {
                break;
            }
            const std::lock_guard<std::mutex> lock(i.mutex);
            i.open_sockets.push_back(client);
            i.workers.emplace_back([&i, client] {
                t_server_thread = true;
                i.serve(client);
                shutdown_both(client);
            });
        }
    });
    return true;
}

void Server::stop() {
    Impl& i = *impl_;
    if (i.stopping.exchange(true)) {
        return;
    }
    if (i.listener != kBadSocket) {
        shutdown_both(i.listener);
        close_socket(i.listener);
    }
    if (i.acceptor.joinable()) {
        i.acceptor.join();
    }
    {
        const std::lock_guard<std::mutex> lock(i.mutex);
        for (const socket_t s : i.open_sockets) {
            shutdown_both(s);
        }
    }
    for (std::thread& worker : i.workers) {
        worker.join();
    }
    for (const socket_t s : i.open_sockets) {
        close_socket(s);
    }
    i.workers.clear();
    i.open_sockets.clear();
}

std::uint16_t Server::port() const { return impl_->port; }

std::size_t Server::add_phone(const PhoneConfig& config) {
    const std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->phones.push_back(config);
    return impl_->phones.size() - 1U;
}

void Server::configure(std::size_t phone, const PhoneConfig& config) {
    const std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->phones.at(phone) = config;
}

#define FAKE_GETTER(type, name, expr)                                                              \
    type Server::name() const {                                                                    \
        const std::lock_guard<std::mutex> lock(impl_->mutex);                                      \
        return expr;                                                                               \
    }
FAKE_GETTER(std::size_t, pushes, impl_->pushed_paths.size())
FAKE_GETTER(std::vector<std::string>, pushed_paths, impl_->pushed_paths)
FAKE_GETTER(std::size_t, agent_starts, impl_->agent_starts)
FAKE_GETTER(std::size_t, agent_exits, impl_->agent_exits)
FAKE_GETTER(bool, agent_running, impl_->agent_socket != kBadSocket)
FAKE_GETTER(std::vector<Created>, created, impl_->created)
FAKE_GETTER(std::vector<std::uint8_t>, destroyed, impl_->destroyed)
FAKE_GETTER(std::vector<Input>, inputs, impl_->inputs)
FAKE_GETTER(std::vector<Rule>, rules, impl_->rules)
FAKE_GETTER(std::vector<Reply>, replies, impl_->replies)
FAKE_GETTER(std::size_t, transport_requests, impl_->transport_requests)
FAKE_GETTER(std::vector<std::string>, shell_commands, impl_->shell_commands)
#undef FAKE_GETTER

std::vector<std::uint8_t> Server::pushed_file(std::size_t index) const {
    const std::lock_guard<std::mutex> lock(impl_->mutex);
    return index < impl_->pushed_files.size() ? impl_->pushed_files[index]
                                              : std::vector<std::uint8_t>{};
}

std::uint32_t Server::pushed_mode(std::size_t index) const {
    const std::lock_guard<std::mutex> lock(impl_->mutex);
    return index < impl_->pushed_modes.size() ? impl_->pushed_modes[index] : 0U;
}

bool Server::push_output(std::uint8_t node, std::uint8_t kind, std::uint8_t report_type,
                         std::uint8_t report_id, const std::vector<std::uint8_t>& bytes,
                         std::uint8_t token) {
    socket_t s;
    {
        const std::lock_guard<std::mutex> lock(impl_->mutex);
        s = impl_->agent_socket;
    }
    if (s == kBadSocket) {
        return false;
    }
    std::vector<std::uint8_t> payload{kind, report_type, report_id, token};
    payload.resize(payload.size() + bytes.size());
    std::copy(bytes.begin(), bytes.end(),
              payload.end() - static_cast<std::ptrdiff_t>(bytes.size()));
    return impl_->agent_send(s, frame(ADBHID_FRAME_OUTPUT, node, payload));
}

bool Server::push_error(std::uint8_t node, std::uint8_t request_type, std::uint32_t error) {
    socket_t s;
    {
        const std::lock_guard<std::mutex> lock(impl_->mutex);
        s = impl_->agent_socket;
    }
    if (s == kBadSocket) {
        return false;
    }
    std::vector<std::uint8_t> payload(ADBHID_ERROR_BYTES, 0U);
    payload[0] = request_type;
    adbhid_put_u32(payload.data() + 4, error);
    return impl_->agent_send(s, frame(ADBHID_FRAME_ERROR, node, payload));
}

bool Server::push_raw_stdout(const std::vector<std::uint8_t>& bytes) {
    socket_t s;
    {
        const std::lock_guard<std::mutex> lock(impl_->mutex);
        s = impl_->agent_socket;
    }
    if (s == kBadSocket) {
        return false;
    }
    return impl_->agent_send(s, bytes);
}

void Server::drop_agent() {
    socket_t s;
    {
        const std::lock_guard<std::mutex> lock(impl_->mutex);
        s = impl_->agent_socket;
    }
    if (s != kBadSocket) {
        shutdown_both(s);
    }
}

#define FAKE_WAIT(name, expr)                                                                      \
    bool Server::name(std::size_t count, std::uint32_t timeout_ms) const {                         \
        std::unique_lock<std::mutex> lock(impl_->mutex);                                           \
        return impl_->condition.wait_for(lock, std::chrono::milliseconds(timeout_ms),              \
                                         [&] { return (expr) >= count; });                         \
    }
FAKE_WAIT(wait_inputs, impl_->inputs.size())
FAKE_WAIT(wait_created, impl_->created.size())
FAKE_WAIT(wait_replies, impl_->replies.size())
FAKE_WAIT(wait_agent_exit, impl_->agent_exits)
#undef FAKE_WAIT

} // namespace fake
