//! Headless page renders for the snapshot comparator.
//!
//! Slint's testing backend embeds the software rasterizer, so
//! `Window::take_snapshot()` draws the real frame without a display. The pages
//! are rendered on the C++ gallery's 1200x1000 canvas (no chrome, header or tab
//! bar), exactly the surface `apps/tests/snapshots/style-debugger` holds.
//!
//! `snapshot_test.py` sets `SLINT_SNAPSHOT_OUT` and converts the PPM files to
//! PNG; running the test directly writes to `target/snapshot-render/`.

use std::env;
use std::fs;
use std::io::Write;
use std::path::PathBuf;

use i_slint_backend_testing::{TestingBackend, TestingBackendOptions};

// One generated module holds every window: the pages, and the application
// window itself with its chrome, because the gallery pages are photographed
// without it and the title bar needs a frame of its own to catch a clipped bar
// or a content area that starts in the wrong place.
mod ui {
    include!(concat!(env!("OUT_DIR"), "/kit-app.rs"));
}

#[path = "../src/kit_theme.rs"]
mod kit_theme;

use slint::ComponentHandle;
use ui::SnapshotWindow;

const TABS: [&str; 6] = [
    "standard-widgets",
    "views-delegates",
    "ratings-meters",
    "theme-contrast",
    "editor-syntax",
    "dialogs-toasts",
];

fn write_ppm(path: &PathBuf, width: u32, height: u32, rgba: &[u8]) {
    let mut file = fs::File::create(path).unwrap();
    write!(file, "P6\n{width} {height}\n255\n").unwrap();
    let mut rgb = Vec::with_capacity((width * height * 3) as usize);
    for pixel in rgba.as_chunks::<4>().0 {
        rgb.extend_from_slice(&pixel[..3]);
    }
    file.write_all(&rgb).unwrap();
}

#[test]
fn render_gallery_pages() {
    let out = env::var("SLINT_SNAPSHOT_OUT")
        .map(PathBuf::from)
        .unwrap_or_else(|_| {
            PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("target/snapshot-render")
        });
    fs::create_dir_all(&out).unwrap();

    slint::platform::set_platform(Box::new(TestingBackend::new(TestingBackendOptions {
        renderer_name: Some("software".into()),
        ..Default::default()
    })))
    .expect("the testing backend must be the first platform");

    let ui = SnapshotWindow::new().unwrap();
    slint_kit::install(&ui);
    kit_theme::apply(&ui);
    ui.window().set_size(slint::PhysicalSize::new(1200, 1000));
    ui.show().unwrap();

    for (index, name) in TABS.iter().enumerate() {
        ui.set_tab(index as i32);
        // Force bindings, repeaters and conditional pages to settle before the
        // rasterizer walks the tree.
        slint::platform::update_timers_and_animations();

        let snapshot = ui.window().take_snapshot().expect("page did not render");
        assert_eq!(
            (snapshot.width(), snapshot.height()),
            (1200, 1000),
            "{name}"
        );
        // A page that failed to lay out is a single colour; catch it before the
        // comparator turns it into a baseline.
        let rgb = snapshot.as_bytes();
        let pixels = rgb.as_chunks::<4>().0;
        let first = pixels[0];
        assert!(
            pixels.iter().any(|pixel| pixel[..3] != first[..3]),
            "{name}: render is a single colour"
        );

        write_ppm(
            &out.join(format!("{name}.ppm")),
            snapshot.width(),
            snapshot.height(),
            rgb,
        );
    }

    let window = ui::AppWindow::new().unwrap();
    slint_kit::install(&window);
    kit_theme::apply(&window);
    window
        .window()
        .set_size(slint::PhysicalSize::new(1200, 900));
    window.show().unwrap();
    slint::platform::update_timers_and_animations();
    let snapshot = window
        .window()
        .take_snapshot()
        .expect("the window did not render");
    write_ppm(
        &out.join("window.ppm"),
        snapshot.width(),
        snapshot.height(),
        snapshot.as_bytes(),
    );
}
