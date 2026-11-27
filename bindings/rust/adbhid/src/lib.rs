// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
//! Typed ownership/reference wrappers over `adbhid-sys`.
//!
//! The option structures are those of `adbhid-sys`; their `Default` is the C header's `*_init`
//! (docs/API.md lists the values). `Context`, `Device` and `Node` own what they open and release
//! it in the right order on drop, and the borrow checker keeps a Node from outliving its Device.

#![deny(unsafe_op_in_unsafe_fn)]

use adbhid_sys as sys;
use core::marker::PhantomData;
use core::ops::Deref;
use core::ptr::NonNull;
use std::ffi::{CStr, CString};

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub struct Error(pub sys::adbhid_result);

fn result(value: sys::adbhid_result) -> Result<(), Error> {
    if value == sys::ADBHID_OK {
        Ok(())
    } else {
        Err(Error(value))
    }
}

macro_rules! safe_spec_type {
    ($name:ident, $options:ty, $factory:path) => {
        pub struct $name(NonNull<sys::adbhid_spec>);

        impl $name {
            pub fn create(options: &$options) -> Result<Self, Error> {
                let mut output = core::ptr::null_mut();
                let status = unsafe { $factory(options, &mut output) };
                if status != sys::ADBHID_OK {
                    return Err(Error(status));
                }
                NonNull::new(output)
                    .map(Self)
                    .ok_or(Error(sys::ADBHID_ERR_INTERNAL))
            }

            pub fn as_ptr(&self) -> *mut sys::adbhid_spec {
                self.0.as_ptr()
            }
        }

        impl Drop for $name {
            fn drop(&mut self) {
                unsafe { sys::adbhid_spec_release(self.0.as_ptr()) }
            }
        }
    };
}

macro_rules! pointer_spec_type {
    ($name:ident, $options:ty, $factory:path) => {
        pub struct $name(NonNull<sys::adbhid_spec>);

        impl $name {
            /// # Safety
            /// Every pointer/count pair and nested C string in `options` must
            /// identify readable storage for the duration of this call.
            pub unsafe fn create(options: &$options) -> Result<Self, Error> {
                let mut output = core::ptr::null_mut();
                let status = unsafe { $factory(options, &mut output) };
                if status != sys::ADBHID_OK {
                    return Err(Error(status));
                }
                NonNull::new(output)
                    .map(Self)
                    .ok_or(Error(sys::ADBHID_ERR_INTERNAL))
            }

            pub fn as_ptr(&self) -> *mut sys::adbhid_spec {
                self.0.as_ptr()
            }
        }

        impl Drop for $name {
            fn drop(&mut self) {
                unsafe { sys::adbhid_spec_release(self.0.as_ptr()) }
            }
        }
    };
}

safe_spec_type!(
    KeyboardSpec,
    sys::adbhid_keyboard_options,
    sys::adbhid_spec_create_keyboard
);
safe_spec_type!(
    MouseSpec,
    sys::adbhid_mouse_options,
    sys::adbhid_spec_create_mouse
);
pointer_spec_type!(
    ToggleSpec,
    sys::adbhid_toggle_options,
    sys::adbhid_spec_create_toggle
);
pointer_spec_type!(
    GamepadSpec,
    sys::adbhid_gamepad_options,
    sys::adbhid_spec_create_gamepad
);
safe_spec_type!(
    TouchscreenSpec,
    sys::adbhid_touchscreen_options,
    sys::adbhid_spec_create_touchscreen
);
safe_spec_type!(
    TouchpadSpec,
    sys::adbhid_touchpad_options,
    sys::adbhid_spec_create_touchpad
);
pointer_spec_type!(
    PenSpec,
    sys::adbhid_pen_options,
    sys::adbhid_spec_create_pen
);
pointer_spec_type!(
    DigitizerSpec,
    sys::adbhid_digitizer_options,
    sys::adbhid_spec_create_digitizer
);
pointer_spec_type!(
    RawSpec,
    sys::adbhid_raw_options,
    sys::adbhid_spec_create_raw
);

#[derive(Clone, Copy)]
pub struct NodeRef(NonNull<sys::adbhid_node>);

impl NodeRef {
    /// # Safety
    /// `node` must stay live for every call made through this non-owning value.
    pub unsafe fn from_raw(node: *mut sys::adbhid_node) -> Option<Self> {
        NonNull::new(node).map(Self)
    }

    pub fn as_ptr(self) -> *mut sys::adbhid_node {
        self.0.as_ptr()
    }

    pub fn submit(self, send_timeout_ms: u32) -> Result<(), Error> {
        result(unsafe { sys::adbhid_node_submit(self.as_ptr(), send_timeout_ms) })
    }

    pub fn submit_blocking(self, timeout_ms: u32) -> Result<(), Error> {
        result(unsafe { sys::adbhid_node_submit_blocking(self.as_ptr(), timeout_ms) })
    }

    /// Changes the bytes of ANSWER rule number `rule_index` (the order of the Identity's rules).
    /// `bytes` starts with the Report ID when the descriptor has them. It may be given at any
    /// time while the Node is open.
    pub fn set_rule_data(
        self,
        rule_index: usize,
        bytes: &[u8],
        control_timeout_ms: u32,
    ) -> Result<(), Error> {
        result(unsafe {
            sys::adbhid_node_set_rule_data(
                self.as_ptr(),
                rule_index,
                bytes.as_ptr(),
                bytes.len(),
                control_timeout_ms,
            )
        })
    }

    /// The oldest waiting event of this Node's uhid device (LEDs, rumble, open, close, a held
    /// GET_REPORT or SET_REPORT with its `control_token`, start, stop): the event and the bytes of
    /// its report, or `None` when there is none. Not for a Device opened with an event sink.
    pub fn poll_event(self, capacity: usize) -> Result<Option<(Event, Vec<u8>)>, Error> {
        let mut raw = sys::adbhid_event::default();
        let mut buffer = vec![0u8; capacity];
        let status = unsafe {
            sys::adbhid_node_poll_event(self.as_ptr(), &mut raw, buffer.as_mut_ptr(), buffer.len())
        };
        if status == sys::ADBHID_ERR_TIMEOUT {
            return Ok(None);
        }
        result(status)?;
        buffer.truncate(raw.length);
        let event = Event {
            kind: raw.kind,
            registration: raw.registration,
            report_type: raw.report_type,
            report_id: raw.report_id,
            value: raw.value,
            control_token: raw.control_token,
        };
        Ok(Some((event, buffer)))
    }
}

/// An event from the phone's side of a uhid device, without its data.
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub struct Event {
    /// An `ADBHID_EVENT_*` value.
    pub kind: sys::adbhid_event_kind,
    pub registration: u32,
    pub report_type: sys::adbhid_report_type,
    pub report_id: u32,
    /// START: the kernel's device flags.
    pub value: u32,
    /// Nonzero for a held request: answer it with `Device::control_reply`.
    pub control_token: u32,
}

macro_rules! node_type {
    ($name:ident) => {
        #[derive(Clone, Copy)]
        pub struct $name(NodeRef);

        impl $name {
            /// # Safety
            /// `node` must have this wrapper's profile kind and remain live.
            pub unsafe fn from_raw(node: *mut sys::adbhid_node) -> Option<Self> {
                unsafe { NodeRef::from_raw(node) }.map(Self)
            }

            pub fn as_ptr(self) -> *mut sys::adbhid_node {
                self.0.as_ptr()
            }

            pub fn submit(self, send_timeout_ms: u32) -> Result<(), Error> {
                self.0.submit(send_timeout_ms)
            }

            pub fn submit_blocking(self, timeout_ms: u32) -> Result<(), Error> {
                self.0.submit_blocking(timeout_ms)
            }

            /// The oldest waiting event, or `None` (see `NodeRef::poll_event`).
            pub fn poll_event(self, capacity: usize) -> Result<Option<(Event, Vec<u8>)>, Error> {
                self.0.poll_event(capacity)
            }

            /// Changes the bytes of an ANSWER rule (see `NodeRef::set_rule_data`).
            pub fn set_rule_data(
                self,
                rule_index: usize,
                bytes: &[u8],
                control_timeout_ms: u32,
            ) -> Result<(), Error> {
                self.0.set_rule_data(rule_index, bytes, control_timeout_ms)
            }

            /// Sets the battery level; the Spec must have a battery report.
            pub fn battery(self, strength: i32) -> Result<(), Error> {
                result(unsafe { sys::adbhid_battery_update(self.as_ptr(), strength) })
            }
        }
    };
}

node_type!(KeyboardNodeRef);
node_type!(MouseNodeRef);
node_type!(ToggleNodeRef);
node_type!(GamepadNodeRef);
node_type!(TouchscreenNodeRef);
node_type!(TouchpadNodeRef);
node_type!(PenNodeRef);
node_type!(DigitizerNodeRef);
node_type!(RawNodeRef);

impl KeyboardNodeRef {
    pub fn key(self, usage: u16, down: bool) -> Result<(), Error> {
        result(unsafe { sys::adbhid_keyboard_key(self.as_ptr(), usage, u32::from(down)) })
    }
}

impl MouseNodeRef {
    pub fn move_by(self, dx: i32, dy: i32) -> Result<(), Error> {
        result(unsafe { sys::adbhid_mouse_move(self.as_ptr(), dx, dy) })
    }
    pub fn scroll(self, wheel: i32, pan: i32) -> Result<(), Error> {
        result(unsafe { sys::adbhid_mouse_scroll(self.as_ptr(), wheel, pan) })
    }
    pub fn button(self, button: u32, down: bool) -> Result<(), Error> {
        result(unsafe { sys::adbhid_mouse_button(self.as_ptr(), button, u32::from(down)) })
    }
}

/// Covers every allow-listed one-bit selector page: Consumer, System Control,
/// Camera keys, Telephony keys, or a caller-chosen HUT page. Which page a
/// bound node speaks is decided entirely by the Spec it was opened with.
impl ToggleNodeRef {
    pub fn set(self, usage: u16, down: bool) -> Result<(), Error> {
        result(unsafe { sys::adbhid_toggle_usage(self.as_ptr(), usage, u32::from(down)) })
    }
}

impl GamepadNodeRef {
    pub fn button(self, button: u32, down: bool) -> Result<(), Error> {
        result(unsafe { sys::adbhid_gamepad_button(self.as_ptr(), button, u32::from(down)) })
    }
    pub fn axis(self, axis_index: usize, value: i32) -> Result<(), Error> {
        result(unsafe { sys::adbhid_gamepad_axis(self.as_ptr(), axis_index, value) })
    }
    pub fn dpad(self, up: bool, down: bool, right: bool, left: bool) -> Result<(), Error> {
        result(unsafe {
            sys::adbhid_gamepad_dpad(
                self.as_ptr(),
                u32::from(up),
                u32::from(down),
                u32::from(right),
                u32::from(left),
            )
        })
    }
}

/// Always fixed-slot Multi-Touch.
impl TouchscreenNodeRef {
    pub fn contact(
        self,
        contact_id: u32,
        down: bool,
        x: i32,
        y: i32,
        extra: Option<&sys::adbhid_touchscreen_extra>,
    ) -> Result<(), Error> {
        result(unsafe {
            sys::adbhid_touchscreen_contact(
                self.as_ptr(),
                contact_id,
                u32::from(down),
                x,
                y,
                extra.map_or(core::ptr::null(), |value| value as *const _),
            )
        })
    }
}

/// Always fixed-slot Multi-Touch under the Touch Pad Application Collection.
impl TouchpadNodeRef {
    pub fn contact(
        self,
        contact_id: u32,
        down: bool,
        x: i32,
        y: i32,
        extra: Option<&sys::adbhid_touchpad_extra>,
    ) -> Result<(), Error> {
        result(unsafe {
            sys::adbhid_touchpad_contact(
                self.as_ptr(),
                contact_id,
                u32::from(down),
                x,
                y,
                extra.map_or(core::ptr::null(), |value| value as *const _),
            )
        })
    }

    pub fn button(self, button: u32, down: bool) -> Result<(), Error> {
        result(unsafe { sys::adbhid_touchpad_button(self.as_ptr(), button, u32::from(down)) })
    }
}

impl PenNodeRef {
    pub fn update(self, sample: &sys::adbhid_pen_sample) -> Result<(), Error> {
        result(unsafe { sys::adbhid_pen_update(self.as_ptr(), sample) })
    }
}

/// Same stylus report shape as `PenNodeRef`, under the Digitizer Application
/// Collection.
impl DigitizerNodeRef {
    pub fn update(self, sample: &sys::adbhid_digitizer_sample) -> Result<(), Error> {
        result(unsafe { sys::adbhid_digitizer_update(self.as_ptr(), sample) })
    }
}

impl RawNodeRef {
    pub fn report(self, bytes: &[u8], send_timeout_ms: u32) -> Result<(), Error> {
        result(unsafe {
            sys::adbhid_raw_submit(self.as_ptr(), bytes.as_ptr(), bytes.len(), send_timeout_ms)
        })
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn error_preserves_native_code() {
        assert_eq!(Error(9), Error(9));
    }
}

/// adb's own defaults: the server listens on 127.0.0.1:5037, and /data/local/tmp is where the
/// shell user may write and execute (docs/QUICKSTART.md).
pub const ADB_SERVER_HOST: &CStr = c"127.0.0.1";
pub const ADB_SERVER_PORT: u16 = 5037;
pub const AGENT_DIRECTORY: &CStr = c"/data/local/tmp";
/// Linux's `BUS_USB`: Android treats the input device as external. `BUS_I2C` (0x18) makes it
/// built-in (docs/PROTOCOL.md "Built-in or external").
pub const BUS_USB: u32 = 3;
pub const BUS_I2C: u32 = 0x18;

/// `open_only` found a number of devices other than one, or a call failed.
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum OpenError {
    Adb(Error),
    /// Nothing is picked for the caller: with zero or several devices, use `discover` and `open`.
    DeviceCount(usize),
}

impl From<Error> for OpenError {
    fn from(error: Error) -> Self {
        Self::Adb(error)
    }
}

/// What the agent does with the phone's GET_REPORT or SET_REPORT that a rule matches. A report type
/// or Report ID left `None` matches any. The first rule that matches decides; a request no rule
/// matches is refused.
#[derive(Clone, Debug)]
pub struct ControlRule {
    /// `ADBHID_CONTROL_GET_REPORT` or `ADBHID_CONTROL_SET_REPORT`.
    pub direction: sys::adbhid_control_direction,
    /// `ADBHID_CONTROL_ANSWER` (GET only), `_ACCEPT` (SET only), `_ASK` or `_STALL`.
    pub action: sys::adbhid_control_rule_action,
    pub report_type: Option<sys::adbhid_report_type>,
    pub report_id: Option<u32>,
    /// The report an ANSWER rule replies with.
    pub bytes: Vec<u8>,
    /// ASK only: how long the program has to reply, then `when_late` happens.
    pub timeout_ms: u32,
    /// ASK only: `ADBHID_CONTROL_ACTION_STALL` or `ADBHID_CONTROL_ACTION_DROP`.
    pub when_late: sys::adbhid_control_action,
}

impl ControlRule {
    fn raw(&self) -> sys::adbhid_control_rule {
        // SAFETY: every field is an integer or a pointer, and all-zero bytes are valid for each.
        let mut rule: sys::adbhid_control_rule = unsafe { core::mem::zeroed() };
        rule.direction = self.direction;
        rule.action = self.action;
        if let Some(report_type) = self.report_type {
            rule.match_report_type = 1;
            rule.report_type = report_type;
        }
        if let Some(report_id) = self.report_id {
            rule.match_report_id = 1;
            rule.report_id = report_id;
        }
        rule.timeout_ms = self.timeout_ms;
        rule.when_late = self.when_late;
        if !self.bytes.is_empty() {
            rule.data = self.bytes.as_ptr();
            rule.length = self.bytes.len();
        }
        rule
    }
}

/// What a Node's uhid device calls itself, which is what the phone's input system sees.
#[derive(Clone, Debug)]
pub struct Identity {
    pub name: CString,
    pub bus: u32,
    pub vendor: u32,
    pub product: u32,
    pub version: u32,
    pub country: u32,
    /// The Node's control rules; none by default, so every request of the phone is refused.
    pub rules: Vec<ControlRule>,
}

impl Identity {
    /// An external (`BUS_USB`) device called `name`, with vendor and product 0.
    pub fn new(name: &str) -> Self {
        Self {
            name: CString::new(name).unwrap_or_default(),
            bus: BUS_USB,
            vendor: 0,
            product: 0,
            version: 0,
            country: 0,
            rules: Vec::new(),
        }
    }

    /// The same device with one more control rule.
    pub fn with_rule(mut self, rule: ControlRule) -> Self {
        self.rules.push(rule);
        self
    }

    /// The same device presented as built-in (`BUS_I2C`).
    pub fn built_in(mut self) -> Self {
        self.bus = BUS_I2C;
        self
    }
}

/// A libadbhid Context; destroyed on drop.
pub struct Context {
    raw: NonNull<sys::adbhid_context>,
}

impl Context {
    /// Context for the adb server at 127.0.0.1:5037 with an internal event thread.
    pub fn new() -> Result<Self, Error> {
        Self::with_server(ADB_SERVER_HOST, ADB_SERVER_PORT)
    }

    /// Context for the adb server at `host`:`port` with an internal event thread.
    pub fn with_server(host: &CStr, port: u16) -> Result<Self, Error> {
        let mut options = sys::adbhid_context_options::default();
        options.server_host = host.as_ptr();
        options.server_port = port;
        Self::create(&options)
    }

    pub fn create(options: &sys::adbhid_context_options) -> Result<Self, Error> {
        let expected = (sys::ADBHID_VERSION_MAJOR << 24)
            | (sys::ADBHID_VERSION_MINOR << 16)
            | sys::ADBHID_VERSION_PATCH;
        if unsafe { sys::adbhid_version() } != expected {
            return Err(Error(sys::ADBHID_ERR_UNSUPPORTED));
        }
        let mut raw = core::ptr::null_mut();
        result(unsafe { sys::adbhid_context_create(options, &mut raw) })?;
        NonNull::new(raw)
            .map(|raw| Self { raw })
            .ok_or(Error(sys::ADBHID_ERR_INTERNAL))
    }

    pub fn as_ptr(&self) -> *mut sys::adbhid_context {
        self.raw.as_ptr()
    }

    /// The devices the adb server lists now.
    pub fn discover(&self) -> Result<Discovery<'_>, Error> {
        let mut raw = core::ptr::null_mut();
        result(unsafe {
            sys::adbhid_discover(self.as_ptr(), sys::ADBHID_CONTROL_TIMEOUT_MS, &mut raw)
        })?;
        NonNull::new(raw)
            .map(|raw| Discovery {
                raw,
                _context: PhantomData,
            })
            .ok_or(Error(sys::ADBHID_ERR_INTERNAL))
    }

    /// Opens device `index` of `discovery` with `options`.
    pub fn open(
        &self,
        discovery: &Discovery<'_>,
        index: usize,
        options: &sys::adbhid_device_options,
    ) -> Result<Device<'_>, Error> {
        let info = discovery.info(index).ok_or(Error(sys::ADBHID_ERR_PARAM))?;
        let mut raw = core::ptr::null_mut();
        result(unsafe { sys::adbhid_device_open(self.as_ptr(), info, options, &mut raw) })?;
        NonNull::new(raw)
            .map(|raw| Device {
                raw,
                context: PhantomData,
                registrations: core::cell::Cell::new(0),
            })
            .ok_or(Error(sys::ADBHID_ERR_INTERNAL))
    }

    /// Discovers and opens the one device adb lists, with the agent in `/data/local/tmp` and
    /// the rest of `adbhid_device_options::default()`; any other count is `OpenError::DeviceCount`.
    pub fn open_only(&self) -> Result<Device<'_>, OpenError> {
        let discovery = self.discover()?;
        if discovery.count() != 1 {
            return Err(OpenError::DeviceCount(discovery.count()));
        }
        let mut options = sys::adbhid_device_options::default();
        options.agent_directory = AGENT_DIRECTORY.as_ptr();
        Ok(self.open(&discovery, 0, &options)?)
    }
}

impl Drop for Context {
    fn drop(&mut self) {
        let t = sys::ADBHID_CONTROL_TIMEOUT_MS;
        unsafe { sys::adbhid_context_destroy_blocking(self.as_ptr(), t, t, t) };
    }
}

/// A snapshot of the devices adb listed; destroyed on drop.
pub struct Discovery<'c> {
    raw: NonNull<sys::adbhid_discovery>,
    _context: PhantomData<&'c Context>,
}

impl Discovery<'_> {
    pub fn count(&self) -> usize {
        unsafe { sys::adbhid_discovery_count(self.raw.as_ptr()) }
    }

    pub fn info(&self, index: usize) -> Option<&sys::adbhid_device_info> {
        // SAFETY: valid until the snapshot is destroyed, which the borrow of `self` prevents.
        unsafe { sys::adbhid_discovery_get(self.raw.as_ptr(), index).as_ref() }
    }
}

impl Drop for Discovery<'_> {
    fn drop(&mut self) {
        unsafe { sys::adbhid_discovery_destroy(self.raw.as_ptr()) };
    }
}

/// An open device; closed on drop, after the Nodes borrowed from it.
pub struct Device<'c> {
    raw: NonNull<sys::adbhid_device>,
    context: PhantomData<&'c Context>,
    // The last registration number given out: each Node opened here is a uhid device of its own.
    registrations: core::cell::Cell<u32>,
}

fn commit_timeouts() -> sys::adbhid_commit_timeouts {
    let mut timeouts = sys::adbhid_commit_timeouts::default();
    timeouts.control_timeout_ms = sys::ADBHID_CONTROL_TIMEOUT_MS;
    timeouts.drain_timeout_ms = sys::ADBHID_DRAIN_TIMEOUT_MS;
    timeouts
}

/// A Node that closes itself on drop. It dereferences to the typed Node reference.
pub struct Node<'d, R> {
    raw: NonNull<sys::adbhid_node>,
    node: R,
    device: PhantomData<&'d ()>,
}

impl<R> Deref for Node<'_, R> {
    type Target = R;

    fn deref(&self) -> &R {
        &self.node
    }
}

impl<R> Drop for Node<'_, R> {
    fn drop(&mut self) {
        let timeouts = commit_timeouts();
        unsafe { sys::adbhid_node_close(self.raw.as_ptr(), &timeouts) };
    }
}

macro_rules! open_safe {
    ($method:ident, $spec:ident, $options:ty, $node:ident) => {
        pub fn $method(
            &self,
            options: &$options,
            identity: &Identity,
        ) -> Result<Node<'_, $node>, Error> {
            let spec = $spec::create(options)?;
            self.open_spec(spec.as_ptr(), identity, |node| unsafe {
                $node::from_raw(node)
            })
        }
    };
}

macro_rules! open_unsafe {
    ($method:ident, $spec:ident, $options:ty, $node:ident) => {
        /// # Safety
        /// Every pointer/count pair and nested C string in `options` must identify readable
        /// storage for the duration of this call (`Default` options always do).
        pub unsafe fn $method(
            &self,
            options: &$options,
            identity: &Identity,
        ) -> Result<Node<'_, $node>, Error> {
            let spec = unsafe { $spec::create(options) }?;
            self.open_spec(spec.as_ptr(), identity, |node| unsafe {
                $node::from_raw(node)
            })
        }
    };
}

impl Device<'_> {
    pub fn as_ptr(&self) -> *mut sys::adbhid_device {
        self.raw.as_ptr()
    }

    /// Answers the request an ASK rule holds: `token` is the event's `control_token`, `action` an
    /// `ADBHID_CONTROL_ACTION_*` value. `bytes` is the report for a GET_REPORT answered with
    /// `ADBHID_CONTROL_ACTION_ANSWER` (none accepts a SET_REPORT) and empty otherwise.
    pub fn control_reply(
        &self,
        token: u32,
        action: sys::adbhid_control_action,
        bytes: &[u8],
        send_timeout_ms: u32,
    ) -> Result<(), Error> {
        result(unsafe {
            sys::adbhid_device_control_reply(
                self.as_ptr(),
                token,
                action,
                bytes.as_ptr(),
                bytes.len(),
                send_timeout_ms,
            )
        })
    }

    fn open_spec<R>(
        &self,
        spec: *mut sys::adbhid_spec,
        identity: &Identity,
        typed: impl FnOnce(*mut sys::adbhid_node) -> Option<R>,
    ) -> Result<Node<'_, R>, Error> {
        self.registrations.set(self.registrations.get() + 1);
        let mut placement = sys::adbhid_node_placement::default();
        placement.registration = self.registrations.get();
        placement.identity.name = identity.name.as_ptr();
        placement.identity.bus = identity.bus;
        placement.identity.vendor = identity.vendor;
        placement.identity.product = identity.product;
        placement.identity.version = identity.version;
        placement.identity.country = identity.country;
        let rules: Vec<sys::adbhid_control_rule> =
            identity.rules.iter().map(ControlRule::raw).collect();
        placement.rule_count = rules.len();
        if !rules.is_empty() {
            placement.rules = rules.as_ptr();
        }
        let timeouts = commit_timeouts();
        let mut raw = core::ptr::null_mut();
        result(unsafe {
            sys::adbhid_node_open(self.as_ptr(), spec, &placement, &timeouts, &mut raw)
        })?;
        let raw = NonNull::new(raw).ok_or(Error(sys::ADBHID_ERR_INTERNAL))?;
        let Some(node) = typed(raw.as_ptr()) else {
            return Err(Error(sys::ADBHID_ERR_INTERNAL));
        };
        Ok(Node {
            raw,
            node,
            device: PhantomData,
        })
    }

    open_safe!(
        keyboard,
        KeyboardSpec,
        sys::adbhid_keyboard_options,
        KeyboardNodeRef
    );
    open_safe!(mouse, MouseSpec, sys::adbhid_mouse_options, MouseNodeRef);
    open_safe!(
        touchscreen,
        TouchscreenSpec,
        sys::adbhid_touchscreen_options,
        TouchscreenNodeRef
    );
    open_safe!(
        touchpad,
        TouchpadSpec,
        sys::adbhid_touchpad_options,
        TouchpadNodeRef
    );
    open_unsafe!(
        toggle,
        ToggleSpec,
        sys::adbhid_toggle_options,
        ToggleNodeRef
    );
    open_unsafe!(
        gamepad,
        GamepadSpec,
        sys::adbhid_gamepad_options,
        GamepadNodeRef
    );
    open_unsafe!(pen, PenSpec, sys::adbhid_pen_options, PenNodeRef);
    open_unsafe!(
        digitizer,
        DigitizerSpec,
        sys::adbhid_digitizer_options,
        DigitizerNodeRef
    );
    open_unsafe!(raw, RawSpec, sys::adbhid_raw_options, RawNodeRef);
}

impl Drop for Device<'_> {
    fn drop(&mut self) {
        unsafe {
            sys::adbhid_device_close(
                self.as_ptr(),
                sys::ADBHID_CONTROL_TIMEOUT_MS,
                sys::ADBHID_DRAIN_TIMEOUT_MS,
            )
        };
    }
}
