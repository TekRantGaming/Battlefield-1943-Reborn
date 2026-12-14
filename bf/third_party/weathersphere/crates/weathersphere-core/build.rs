// SPDX-License-Identifier: LicenseRef-WeatherSphere
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.

//! The NOTICE's check (LICENSE's condition: the NOTICE kept, unchanged, with every copy): `cargo build` fails without
//! it or with its permission line altered. Gives the crate WEATHERSPHERE_NOTICE_ID (`crate::NOTICE_ID`).

include!("notice_hash.rs");

fn main() {
    let dir = std::env::var("CARGO_MANIFEST_DIR").expect("CARGO_MANIFEST_DIR");
    let path = std::path::Path::new(&dir).join("../../NOTICE");
    println!("cargo:rerun-if-changed={}", path.display());
    println!("cargo:rerun-if-changed=notice_hash.rs");
    let text = match std::fs::read_to_string(&path) {
        Ok(t) => t,
        Err(e) => panic!("{NOTICE_FAIL} ({}: {e})", path.display()),
    };
    let id = permission_line(&text)
        .and_then(notice_id)
        .unwrap_or_else(|| {
            panic!(
                "{NOTICE_FAIL} ({}: the permission line is not the one granted)",
                path.display()
            )
        });
    println!("cargo:rustc-env=WEATHERSPHERE_NOTICE_ID={id}");
}
