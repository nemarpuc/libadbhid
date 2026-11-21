// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
/*
 * This file owns thread-local diagnostics and stable result names. It performs
 * no allocation, logging, synchronization, or USB operation.
 */

#include "api/internal.hpp"

#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <system_error>

namespace {
thread_local adbhid_error_detail g_error{ADBHID_OK, nullptr, "No error.", 0, 0, 0, 0, 0, 0, 0, 0};

class LogLine final {
  public:
    void append(const std::string_view text) noexcept {
        for (const char value : text) {
            if (size_ + 1U >= bytes_.size())
                break;
            bytes_[size_++] = value;
        }
        bytes_[size_] = '\0';
    }

    template <typename Integer>
    void append_integer(const Integer value, const int base = 10) noexcept {
        if (size_ + 1U >= bytes_.size())
            return;
        const auto converted =
            std::to_chars(bytes_.data() + size_, bytes_.data() + bytes_.size() - 1U, value, base);
        if (converted.ec == std::errc{}) {
            size_ = static_cast<std::size_t>(converted.ptr - bytes_.data());
            bytes_[size_] = '\0';
        }
    }

    const char* data() const noexcept { return bytes_.data(); }

  private:
    std::array<char, 512U> bytes_{};
    std::size_t size_{};
};

void append_key(LogLine& line, const std::string_view key) noexcept {
    line.append(" ");
    line.append(key);
    line.append("=");
}
} // namespace

namespace adb::detail {

void set_error(const adbhid_result result, const char* field, const char* reason,
               const std::int32_t native_status, const std::int32_t request,
               const std::uint16_t hid_id, const std::uint16_t report_id,
               const std::uint32_t offset, const std::uint32_t length) noexcept {
    g_error = adbhid_error_detail{
        result,        field,   reason == nullptr ? "An unspecified error occurred." : reason,
        native_status, request, 0U,
        report_id,     hid_id,  0U,
        offset,        length};
}

void set_error_node(const std::uint16_t node_id) noexcept { g_error.node_id = node_id; }

void clear_error() noexcept {
    g_error = adbhid_error_detail{ADBHID_OK, nullptr, "No error.", 0, 0, 0, 0, 0, 0, 0, 0};
}

adbhid_result finish_result(const adbhid_result result, const char* field, const char* reason,
                            const std::int32_t native_status, const std::int32_t request,
                            const std::uint16_t hid_id, const std::uint16_t report_id,
                            const std::uint32_t offset, const std::uint32_t length) noexcept {
    if (result == ADBHID_OK) {
        clear_error();
    } else if (g_error.code != result) {
        set_error(result, field, reason, native_status, request, hid_id, report_id, offset, length);
    }
    return result;
}

const char* result_name(const adbhid_result result) noexcept {
    switch (result) {
    case ADBHID_OK:
        return "ADBHID_OK";
    case ADBHID_ERR_PARAM:
        return "ADBHID_ERR_PARAM";
    case ADBHID_ERR_UNSET_FIELD:
        return "ADBHID_ERR_UNSET_FIELD";
    case ADBHID_ERR_UNSUPPORTED:
        return "ADBHID_ERR_UNSUPPORTED";
    case ADBHID_ERR_NO_SERVER:
        return "ADBHID_ERR_NO_SERVER";
    case ADBHID_ERR_UNAUTHORIZED:
        return "ADBHID_ERR_UNAUTHORIZED";
    case ADBHID_ERR_NO_UHID:
        return "ADBHID_ERR_NO_UHID";
    case ADBHID_ERR_AGENT_EXEC:
        return "ADBHID_ERR_AGENT_EXEC";
    case ADBHID_ERR_AGENT_VERSION:
        return "ADBHID_ERR_AGENT_VERSION";
    case ADBHID_ERR_PROTOCOL:
        return "ADBHID_ERR_PROTOCOL";
    case ADBHID_ERR_BUSY:
        return "ADBHID_ERR_BUSY";
    case ADBHID_ERR_NO_DEVICE:
        return "ADBHID_ERR_NO_DEVICE";
    case ADBHID_ERR_STALL:
        return "ADBHID_ERR_STALL";
    case ADBHID_ERR_TIMEOUT:
        return "ADBHID_ERR_TIMEOUT";
    case ADBHID_ERR_IO:
        return "ADBHID_ERR_IO";
    case ADBHID_ERR_OVERFLOW:
        return "ADBHID_ERR_OVERFLOW";
    case ADBHID_CLOSE_PENDING:
        return "ADBHID_CLOSE_PENDING";
    case ADBHID_ERR_INTERNAL:
        return "ADBHID_ERR_INTERNAL";
    default:
        return nullptr;
    }
}

void emit_log(const adbhid_context* context, const adbhid_log_level level,
              const char* message) noexcept {
    if (context == nullptr || message == nullptr || level < ADBHID_LOG_ERROR ||
        context->options.log_level == ADBHID_LOG_DISABLED || context->options.log_level < level ||
        context->options.log_sink == nullptr) {
        return;
    }
#if defined(__cpp_exceptions) || defined(_CPPUNWIND)
    try {
        context->options.log_sink(context->options.log_user, level, message);
    } catch (...) {
        // A sink is foreign callback code. It cannot report a failure through
        // this void callback and must never unwind through libadbhid or a
        // reader-thread frame. Logging is therefore best-effort.
        return;
    }
#else
    context->options.log_sink(context->options.log_user, level, message);
#endif
}

void log_event(const adbhid_context* context, const adbhid_log_level level, const char* event,
               const adbhid_device* device, const adbhid_node* node,
               const LogEventStatus status) noexcept {
    if (context == nullptr || event == nullptr ||
        context->options.log_level == ADBHID_LOG_DISABLED || context->options.log_level < level ||
        context->options.log_sink == nullptr) {
        return;
    }
    LogLine line{};
    line.append("event=");
    line.append(event);
    if (device != nullptr) {
        append_key(line, "device_open");
        line.append(device->transport != nullptr && device->transport->present() ? "1" : "0");
    }
    if (node != nullptr) {
        append_key(line, "node_id");
        line.append_integer(node->node_id);
        append_key(line, "hid_id");
        line.append_integer(node->hid_id);
        if (node->spec != nullptr && node->spec->layout.has_report_id) {
            append_key(line, "report_id");
            line.append_integer(node->spec->layout.report_id);
        }
    }
    if (status.request != 0) {
        append_key(line, "request");
        line.append_integer(status.request);
    }
    if (status.offset != 0U) {
        append_key(line, "offset");
        line.append_integer(status.offset);
    }
    if (status.length != 0U) {
        append_key(line, "length");
        line.append_integer(status.length);
    }
    append_key(line, "result");
    const char* name = result_name(status.result);
    line.append(name == nullptr ? "ADBHID_RESULT_UNKNOWN" : name);
    if (status.native_status != 0) {
        append_key(line, "transport_status");
        line.append_integer(status.native_status);
    }
    emit_log(context, level, line.data());
}

bool valid_boolean(const std::uint32_t value) noexcept { return value == 0U || value == 1U; }

bool valid_struct(const void* value, const std::uint32_t actual_size,
                  const std::uint32_t expected_size, const char* field) noexcept {
    if (value == nullptr) {
        set_error(ADBHID_ERR_PARAM, field, "The required structure pointer is null.");
        return false;
    }
    if (actual_size != expected_size) {
        set_error(ADBHID_ERR_PARAM, field,
                  "struct_size must equal the size of the ABI structure used by this release.");
        return false;
    }
    return true;
}

} // namespace adb::detail

extern "C" {

const adbhid_error_detail* ADBHID_CALL adbhid_last_error(void) try {
    return &g_error;
} catch (...) {
    adb::detail::set_error(ADBHID_ERR_INTERNAL, "last_error",
                           "An internal C++ operation failed inside the public C ABI call.");
    return &g_error;
}

const char* ADBHID_CALL adbhid_result_name(const adbhid_result result) try {
    const char* name = adb::detail::result_name(result);
    if (name == nullptr) {
        adb::detail::set_error(ADBHID_ERR_PARAM, "result",
                               "The result value is outside the public adbhid_result enum.");
        return "ADBHID_RESULT_UNKNOWN";
    }
    adb::detail::clear_error();
    return name;
} catch (...) {
    adb::detail::set_error(ADBHID_ERR_INTERNAL, "result.name",
                           "An internal C++ operation failed inside the public C ABI call.");
    return "ADBHID_ERR_INTERNAL";
}

std::uint32_t ADBHID_CALL adbhid_version(void) try {
    adb::detail::clear_error();
    return (ADBHID_VERSION_MAJOR << 24U) | (ADBHID_VERSION_MINOR << 16U) | ADBHID_VERSION_PATCH;
} catch (...) {
    adb::detail::set_error(ADBHID_ERR_INTERNAL, "version",
                           "An internal C++ operation failed inside the public C ABI call.");
    return 0U;
}

} // extern "C"
