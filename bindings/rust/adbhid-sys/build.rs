// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
// Links only the externally installed native ABI; this crate does not build or
// configure libadbhid on the caller's behalf.
fn main() {
    if let Ok(directory) = std::env::var("ADBHID_LIB_DIR") {
        println!("cargo:rustc-link-search=native={directory}");
    }
    println!("cargo:rustc-link-lib=dylib=adbhid");
    println!("cargo:rerun-if-env-changed=ADBHID_LIB_DIR");
}
