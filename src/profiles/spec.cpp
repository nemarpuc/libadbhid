// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
/*
 * What every Spec has, whatever made it: its reference count, its descriptor and its manifest.
 * The factories are in spec_<profile>.cpp. No USB I/O, and no device-specific state.
 */

#include "profiles/spec_support.hpp"

using namespace adb::spec_build;

namespace adb::detail {

bool retain_spec(adbhid_spec* spec) noexcept {
    if (spec == nullptr) {
        return false;
    }
    std::uint32_t references = spec->references.load(std::memory_order_relaxed);
    while (references != std::numeric_limits<std::uint32_t>::max()) {
        if (spec->references.compare_exchange_weak(references, references + 1U,
                                                   std::memory_order_relaxed,
                                                   std::memory_order_relaxed)) {
            return true;
        }
    }
    return false;
}

bool release_spec(adbhid_spec* spec) noexcept {
    if (spec == nullptr) {
        return false;
    }
    std::uint32_t references = spec->references.load(std::memory_order_acquire);
    while (references != 0U) {
        if (spec->references.compare_exchange_weak(references, references - 1U,
                                                   std::memory_order_acq_rel,
                                                   std::memory_order_acquire)) {
            if (references == 1U) {
                delete spec;
            }
            return true;
        }
    }
    return false;
}

} // namespace adb::detail

extern "C" {

static void adbhid_spec_retain_impl(adbhid_spec* spec) {
    adb::detail::clear_error();
    if (!adb::detail::retain_spec(spec)) {
        set_error(spec == nullptr ? ADBHID_ERR_PARAM : ADBHID_ERR_OVERFLOW, "spec.retain",
                  spec == nullptr ? "The spec handle is null."
                                  : "The spec reference count cannot be incremented further.");
    }
}

static void adbhid_spec_release_impl(adbhid_spec* spec) {
    adb::detail::clear_error();
    if (!adb::detail::release_spec(spec)) {
        set_error(ADBHID_ERR_PARAM, "spec.release",
                  "The spec handle is null or has no owned reference to release.");
    }
}

static adbhid_result adbhid_spec_descriptor_impl(const adbhid_spec* spec,
                                                 const std::uint8_t** bytes, std::size_t* length) {
    adb::detail::clear_error();
    if (bytes != nullptr) {
        *bytes = nullptr;
    }
    if (length != nullptr) {
        *length = 0U;
    }
    if (spec == nullptr || bytes == nullptr || length == nullptr) {
        set_error(ADBHID_ERR_PARAM, "spec", "A required pointer is null.");
        return ADBHID_ERR_PARAM;
    }
    *bytes = spec->descriptor.data();
    *length = spec->descriptor.size();
    adb::detail::clear_error();
    return ADBHID_OK;
}

static adbhid_result adbhid_spec_manifest_impl(const adbhid_spec* spec,
                                               adbhid_capability_manifest* manifest) {
    adb::detail::clear_error();
    if (spec == nullptr || manifest == nullptr || manifest->struct_size != sizeof(*manifest) ||
        manifest->reserved != 0U) {
        set_error(ADBHID_ERR_PARAM, "manifest",
                  "The manifest pointer, struct_size, or reserved field is invalid.");
        return ADBHID_ERR_PARAM;
    }
    manifest->input_supported = 1U;
    manifest->output_supported = 1U;
    manifest->feature_transport_supported = 1U;
    manifest->android_status = spec->android_status;
    manifest->profile_kind = spec->kind;
    manifest->reports = spec->report_capabilities.data();
    manifest->report_count = spec->report_capabilities.size();
    manifest->descriptor_length = spec->descriptor.size();
    adb::detail::clear_error();
    return ADBHID_OK;
}

void ADBHID_CALL adbhid_spec_retain(adbhid_spec* spec) {
    abi_void("spec.retain", [&] { adbhid_spec_retain_impl(spec); });
}

void ADBHID_CALL adbhid_spec_release(adbhid_spec* spec) {
    abi_void("spec.release", [&] { adbhid_spec_release_impl(spec); });
}

adbhid_result ADBHID_CALL adbhid_spec_descriptor(const adbhid_spec* spec,
                                                 const std::uint8_t** bytes, std::size_t* length) {
    return abi_result("spec.descriptor",
                      [&] { return adbhid_spec_descriptor_impl(spec, bytes, length); });
}

adbhid_result ADBHID_CALL adbhid_spec_manifest(const adbhid_spec* spec,
                                               adbhid_capability_manifest* manifest) {
    return abi_result("spec.manifest", [&] { return adbhid_spec_manifest_impl(spec, manifest); });
}

} // extern "C"
