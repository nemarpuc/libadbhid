// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
/* TCP sockets for the adb server connection: a small portable layer over POSIX sockets and
 * Winsock, so the rest of the transport has no #ifdef. */
#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>

namespace adb::net {

/* One non-blocking TCP socket. Closing it twice is harmless. */
class Socket final {
  public:
    Socket() noexcept = default;
    ~Socket() noexcept;
    Socket(const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;
    Socket(Socket&& other) noexcept;
    Socket& operator=(Socket&& other) noexcept;

    /* Takes ownership of an already connected, non-blocking native socket. */
    static Socket adopt(std::intptr_t handle) noexcept;

    bool valid() const noexcept;
    void close() noexcept;
    std::intptr_t native() const noexcept { return handle_; }

    /* Resolves host and connects within the deadline; sets TCP_NODELAY and non-blocking mode.
     * Returns 0 or an errno / Winsock error number. */
    int connect(const std::string& host, std::uint16_t port,
                std::chrono::steady_clock::time_point deadline) noexcept;

    /* Sends all of data before the deadline. Returns 0, ETIMEDOUT, or an error number (EPIPE
     * when the peer is gone). *sent is how many bytes went out, so a caller can tell a refusal
     * (none) from a message cut in the middle. */
    int send_all(const std::uint8_t* data, std::size_t length,
                 std::chrono::steady_clock::time_point deadline, std::size_t* sent) noexcept;

    /* Reads what is available now (at least one byte) into buffer, waiting at most timeout_ms
     * for the first byte. Returns 0 with *received > 0, ETIMEDOUT with *received 0, or
     * ECONNRESET with *received 0 when the peer closed or the connection failed. */
    int receive_some(std::uint8_t* buffer, std::size_t capacity, std::size_t* received,
                     std::uint32_t timeout_ms) noexcept;

    /* Reads exactly length bytes before the deadline. Returns 0, ETIMEDOUT or ECONNRESET. */
    int receive_exact(std::uint8_t* buffer, std::size_t length,
                      std::chrono::steady_clock::time_point deadline) noexcept;

  private:
    std::intptr_t handle_{-1};
};

/* A connected loopback pair used to wake a thread blocked in poll. */
bool make_wake_pair(Socket* reader, Socket* writer) noexcept;

/* Waits until one of the sockets is readable. Fills ready[i] for each. Returns the number ready,
 * 0 on timeout, or -1 on error. */
int wait_readable(const Socket* const* sockets, bool* ready, std::size_t count,
                  std::uint32_t timeout_ms) noexcept;

} // namespace adb::net
