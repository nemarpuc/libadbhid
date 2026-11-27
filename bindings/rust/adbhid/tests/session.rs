// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
//! Context, Device and Node against the fake adb server (tests/fake_adbd/fake_adbd.py).
//! ADBHID_FAKE_ADBD names fake_adbd.py; the library is linked as for any program. No phone is needed.

use adbhid::{Context, ControlRule, Identity, OpenError};
use adbhid_sys as sys;
use std::io::{BufRead, BufReader};
use std::process::{Child, ChildStdout, Command, Stdio};

struct Fake {
    child: Child,
    lines: BufReader<ChildStdout>,
    seen: Vec<String>,
    port: u16,
}

impl Fake {
    fn start() -> Self {
        let script = std::env::var("ADBHID_FAKE_ADBD").expect("ADBHID_FAKE_ADBD is not set");
        let mut child = Command::new("python3")
            .arg(script)
            .stdin(Stdio::piped())
            .stdout(Stdio::piped())
            .spawn()
            .expect("start the fake adb server");
        let mut lines = BufReader::new(child.stdout.take().unwrap());
        let mut first = String::new();
        lines.read_line(&mut first).unwrap();
        let port = first.split_whitespace().nth(1).unwrap().parse().unwrap();
        Self {
            child,
            lines,
            seen: Vec::new(),
            port,
        }
    }

    fn wait_for(&mut self, prefix: &str) -> String {
        loop {
            if let Some(line) = self.seen.iter().find(|l| l.starts_with(prefix)) {
                return line.clone();
            }
            let mut line = String::new();
            assert!(
                self.lines.read_line(&mut line).unwrap() > 0,
                "no {prefix}: {:?}",
                self.seen
            );
            self.seen.push(line.trim().to_string());
        }
    }
}

impl Drop for Fake {
    fn drop(&mut self) {
        drop(self.child.stdin.take());
        let _ = self.child.wait();
    }
}

#[test]
fn owning_wrappers_open_send_and_release() {
    let mut fake = Fake::start();
    let context = Context::with_server(c"127.0.0.1", fake.port).expect("context");
    {
        let device = context.open_only().expect("exactly one device");
        fake.wait_for("AGENT start");
        let built_in = Identity::new("Fake Built-in").built_in();
        let keyboard = device
            .keyboard(&Default::default(), &built_in)
            .expect("keyboard");
        let created: Vec<String> = fake
            .wait_for("CREATE")
            .split(' ')
            .map(String::from)
            .collect();
        assert_eq!(created[2], "24");
        assert_eq!(created[3], "Fake_Built-in");
        keyboard.key(0x04, true).unwrap();
        keyboard
            .submit_blocking(sys::ADBHID_SEND_TIMEOUT_MS)
            .unwrap();
        keyboard.key(0x04, false).unwrap();
        keyboard
            .submit_blocking(sys::ADBHID_SEND_TIMEOUT_MS)
            .unwrap();
        fake.wait_for("INPUT");
        assert!(keyboard.poll_event(64).unwrap().is_none());
        // This Node has no rules, so there is no rule to change; the library says so.
        assert!(keyboard
            .set_rule_data(0, &[5, 0xAA], sys::ADBHID_CONTROL_TIMEOUT_MS)
            .is_err());
        // No event carries a token of 0.
        assert!(device
            .control_reply(
                0,
                sys::ADBHID_CONTROL_ACTION_STALL,
                &[],
                sys::ADBHID_SEND_TIMEOUT_MS
            )
            .is_err());
        // A Node opened with an ANSWER rule can have its bytes changed later.
        let answering = device
            .keyboard(
                &Default::default(),
                &Identity::new("Answering").with_rule(ControlRule {
                    direction: sys::ADBHID_CONTROL_GET_REPORT,
                    action: sys::ADBHID_CONTROL_ANSWER,
                    report_type: Some(sys::ADBHID_REPORT_TYPE_FEATURE),
                    report_id: Some(5),
                    bytes: vec![5, 0xAA],
                    timeout_ms: 0,
                    when_late: 0,
                }),
            )
            .expect("answering keyboard");
        answering
            .set_rule_data(0, &[5, 0xBB], sys::ADBHID_CONTROL_TIMEOUT_MS)
            .unwrap();
        let mouse = device
            .mouse(&Default::default(), &Identity::new("Fake Mouse"))
            .expect("mouse");
        mouse.move_by(5, -5).unwrap();
        mouse.submit_blocking(sys::ADBHID_SEND_TIMEOUT_MS).unwrap();
        // SAFETY: the default gamepad options point at statics.
        let gamepad = unsafe { device.gamepad(&Default::default(), &Identity::new("Fake Pad")) }
            .expect("gamepad");
        gamepad.axis(0, 100).unwrap();
        gamepad
            .submit_blocking(sys::ADBHID_SEND_TIMEOUT_MS)
            .unwrap();
    } // Nodes, then the Device, are released here.
    fake.wait_for("DESTROY");
    fake.wait_for("AGENT exit");

    // An options structure that the library refuses comes back as its result code.
    let device = context.open_only().expect("device");
    let bad = sys::adbhid_keyboard_options {
        usage_minimum: 0,
        ..Default::default()
    };
    assert!(device.keyboard(&bad, &Identity::new("bad")).is_err());
    drop(device);
    drop(context);

    // No adb server there: the library says so.
    drop(fake);
    let context = Context::with_server(c"127.0.0.1", 1).expect("context");
    assert!(matches!(context.open_only().err(), Some(OpenError::Adb(_))));
}
