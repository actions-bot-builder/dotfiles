fn main() {
    // DesignTokens.slint is written by `make generate-tokens`; the Makefile
    // regenerates it before cargo runs, and this makes an out-of-band token
    // change rebuild the UI instead of reusing the previous compiled globals.
    println!("cargo:rerun-if-changed=ui");
    println!("cargo:rerun-if-changed=../libs/common-qt-slint/ui/DesignTokens.slint");
    // The kit's helper registers the `@kit` import alias and compiles Slint's
    // module graph. It compiles one root per call, so `ui/roots.slint`
    // re-exports the application window, the snapshot host and the per-item
    // host; all three then live in the single generated `kit-app.rs`.
    //
    // Debug info is on for the whole graph because the interaction test finds
    // controls by accessible label and element id through ElementHandle.
    slint_kit_build::compile_with_config(
        "ui/roots.slint",
        slint_kit_build::config().with_debug_info(true),
    )
    .expect("failed to compile ui/roots.slint");
}
