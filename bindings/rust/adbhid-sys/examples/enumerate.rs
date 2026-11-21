// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
//! Demonstrates literal Rust FFI discovery without supplying native options.

use adbhid_sys::*;
use core::ptr;
use std::ffi::CStr;

fn main() {
    let mut arguments = std::env::args().skip(1);
    let timeout_ms = arguments
        .next()
        .and_then(|value| value.parse::<u32>().ok())
        .filter(|value| *value != 0);
    if arguments.next().is_some() || timeout_ms.is_none() {
        eprintln!("usage: enumerate CONTROL_TIMEOUT_MS");
        std::process::exit(2);
    }
    let timeout_ms = timeout_ms.expect("validated above");
    let options = adbhid_context_options {
        struct_size: u32::try_from(std::mem::size_of::<adbhid_context_options>())
            .expect("context option structure fits its ABI field"),
        reserved: 0,
        event_mode: ADBHID_EVENT_INTERNAL_THREAD,
        log_level: ADBHID_LOG_DISABLED,
        log_sink: None,
        log_user: ptr::null_mut(),
        server_host: c"127.0.0.1".as_ptr(),
        server_port: 5037,
        reserved16: 0,
        reserved32: 0,
    };
    let mut context = ptr::null_mut();
    let create = unsafe { adbhid_context_create(&options, &mut context) };
    if create != ADBHID_OK {
        std::process::exit(create);
    }
    let mut discovery = ptr::null_mut();
    let mut discover = unsafe { adbhid_discover(context, timeout_ms, &mut discovery) };
    if discover == ADBHID_OK {
        let count = unsafe { adbhid_discovery_count(discovery) };
        if count == 0 {
            let detail = unsafe { adbhid_last_error() };
            if detail.is_null() {
                discover = ADBHID_ERR_INTERNAL;
            } else {
                let count_status = unsafe { (*detail).code };
                if count_status != ADBHID_OK {
                    discover = count_status;
                }
            }
        }
        for index in 0..count {
            let pointer = unsafe { adbhid_discovery_get(discovery, index) };
            if pointer.is_null() {
                let detail = unsafe { adbhid_last_error() };
                discover = if detail.is_null() {
                    ADBHID_ERR_INTERNAL
                } else {
                    unsafe { (*detail).code }
                };
                break;
            }
            let device = unsafe { &*pointer };
            let product = if device.product.is_null() {
                ""
            } else {
                unsafe { CStr::from_ptr(device.product) }
                    .to_str()
                    .unwrap_or("")
            };
            let serial = if device.serial.is_null() {
                ""
            } else {
                unsafe { CStr::from_ptr(device.serial) }
                    .to_str()
                    .unwrap_or("")
            };
            let state = if device.state.is_null() {
                ""
            } else {
                unsafe { CStr::from_ptr(device.state) }
                    .to_str()
                    .unwrap_or("")
            };
            println!("{serial} {state} {product}");
        }
        unsafe { adbhid_discovery_destroy(discovery) };
    }
    let close =
        unsafe { adbhid_context_destroy_blocking(context, timeout_ms, timeout_ms, timeout_ms) };
    std::process::exit(if discover == ADBHID_OK {
        close
    } else {
        discover
    });
}
