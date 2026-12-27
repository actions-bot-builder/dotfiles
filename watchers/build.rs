fn main() {
    println!("cargo:rerun-if-changed=ui");
    println!("cargo:rerun-if-changed=../libs/common-qt-slint/ui");
    println!("cargo:rerun-if-changed=../libs/common-qt-slint/ui/DesignTokens.slint");
    let manifest_dir = std::path::PathBuf::from(
        std::env::var_os("CARGO_MANIFEST_DIR").expect("CARGO_MANIFEST_DIR"),
    );
    let library_paths = std::collections::HashMap::from([(
        "common-qt-slint".to_string(),
        manifest_dir.join("../libs/common-qt-slint/ui"),
    )]);
    let config = slint_build::CompilerConfiguration::new().with_library_paths(library_paths);
    slint_build::compile_with_config("ui/mail_viewer.slint", config)
        .expect("failed to compile ui/mail_viewer.slint");
}
