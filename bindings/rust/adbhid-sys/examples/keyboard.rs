// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
//! Presses and releases the letter "a" on the first Android phone found.
//!
//! Open a text field on the phone first. Every value below is the program's own choice; none is a
//! default of the library (the limits they sit within are in docs/LIMITS.md). The phone needs USB
//! debugging on and the adb server running; docs/QUICKSTART.md says how to get there.

use adbhid_sys::*;
use core::ptr;
use std::ffi::CStr;
use std::{thread, time::Duration};

const KEY_A: u16 = 0x04; // HID Keyboard page usage
const TIMEOUT_MS: u32 = 500;

/// A zeroed structure with only struct_size set, as the C `*_init` functions do.
macro_rules! init {
    ($type:ty) => {{
        // SAFETY: every field of these repr(C) structures is an integer, an array of integers,
        // a raw pointer or an Option of a function pointer, for all of which zero is valid.
        let mut value: $type = unsafe { core::mem::zeroed() };
        value.struct_size = core::mem::size_of::<$type>() as u32;
        value
    }};
}

/// Turns a result other than ADBHID_OK into the library's own words for it. Call it right after
/// the call: the details belong to the calling thread's last result.
fn check(result: adbhid_result) -> Result<(), String> {
    if result == ADBHID_OK {
        return Ok(());
    }
    let text = |raw: *const core::ffi::c_char| {
        if raw.is_null() {
            String::new()
        } else {
            unsafe { CStr::from_ptr(raw) }
                .to_string_lossy()
                .into_owned()
        }
    };
    let detail = unsafe { &*adbhid_last_error() };
    let (field, reason) = (text(detail.field), text(detail.reason));
    let name = text(unsafe { adbhid_result_name(result) });
    Err(format!("{name}: {field}: {reason}"))
}

fn main() {
    let mut context_options = init!(adbhid_context_options);
    context_options.event_mode = ADBHID_EVENT_INTERNAL_THREAD;
    context_options.log_level = ADBHID_LOG_DISABLED;
    context_options.server_host = c"127.0.0.1".as_ptr();
    context_options.server_port = 5037;

    let mut device_options = init!(adbhid_device_options);
    device_options.agent_directory = c"/data/local/tmp".as_ptr();
    device_options.connect_timeout_ms = 5000;
    device_options.maximum_report_bytes = 1024;
    device_options.linux_hid.descriptor_bytes = 4096;
    device_options.linux_hid.fields_per_report = 256;
    device_options.linux_hid.global_stack_depth = 4;
    device_options.linux_hid.report_size_bits = 256;
    device_options.linux_hid.usages = 12288;
    device_options.linux_hid.report_data_bits = 65528;

    let mut keyboard = init!(adbhid_keyboard_options);
    keyboard.usage_minimum = 0x04;
    keyboard.usage_maximum = 0xDD;

    let mut placement = init!(adbhid_node_placement);
    placement.registration = 1; // its own uhid device
    placement.identity.name = c"libadbhid keyboard".as_ptr();
    placement.identity.bus = 3; // BUS_USB: Android sees an external keyboard
    let mut timeouts = init!(adbhid_commit_timeouts);
    timeouts.control_timeout_ms = TIMEOUT_MS;
    timeouts.drain_timeout_ms = TIMEOUT_MS;

    let mut context = ptr::null_mut();
    let mut discovery = ptr::null_mut();
    let mut device = ptr::null_mut();
    let mut spec = ptr::null_mut();
    let mut node = ptr::null_mut();
    let outcome = (|| unsafe {
        check(adbhid_context_create(&context_options, &mut context))?;
        check(adbhid_discover(context, TIMEOUT_MS, &mut discovery))?;
        if adbhid_discovery_count(discovery) == 0 {
            return Err("adb lists no device".to_string());
        }
        let info = adbhid_discovery_get(discovery, 0);
        check(adbhid_device_open(
            context,
            info,
            &device_options,
            &mut device,
        ))?;
        check(adbhid_spec_create_keyboard(&keyboard, &mut spec))?;
        check(adbhid_node_open(
            device, spec, &placement, &timeouts, &mut node,
        ))?;
        for down in [1, 0] {
            check(adbhid_keyboard_key(node, KEY_A, down))?;
            check(adbhid_node_submit_blocking(node, TIMEOUT_MS))?;
            thread::sleep(Duration::from_millis(50));
        }
        Ok(())
    })();
    unsafe {
        if !discovery.is_null() {
            adbhid_discovery_destroy(discovery);
        }
        if !spec.is_null() {
            adbhid_spec_release(spec);
        }
        if !node.is_null() {
            adbhid_node_close(node, &timeouts);
        }
        if !device.is_null() {
            adbhid_device_close(device, TIMEOUT_MS, TIMEOUT_MS);
        }
        if !context.is_null() {
            adbhid_context_destroy_blocking(context, TIMEOUT_MS, TIMEOUT_MS, TIMEOUT_MS);
        }
    }
    if let Err(message) = outcome {
        eprintln!("{message}");
        std::process::exit(1);
    }
}
