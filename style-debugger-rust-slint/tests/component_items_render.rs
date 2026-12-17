//! Headless renders of one library control at a time.
//!
//! The sizes come from `apps/tests/snapshots/style-debugger/items/items.txt`,
//! which `apps/style-debugger/tests/component_items_snapshot_test.cpp` writes
//! from the C++ widgets themselves. Rendering at the reference's exact size is
//! what lets `component_items_test.py` compare the two painters per item
//! instead of comparing two page layouts.
//!
//! `component_items_test.py` sets `SLINT_ITEMS_OUT`; running the test directly
//! writes to `target/component-items/`.

use std::env;
use std::fs;
use std::io::Write;
use std::path::PathBuf;

use i_slint_backend_testing::{TestingBackend, TestingBackendOptions};

mod ui {
    include!(concat!(env!("OUT_DIR"), "/kit-app.rs"));
}

#[path = "../src/kit_theme.rs"]
mod kit_theme;

use slint::ComponentHandle;
use ui::ItemHost;

const ITEMS: &str = "../tests/snapshots/style-debugger/items/items.txt";

struct Item {
    id: String,
    width: u32,
    height: u32,
}

fn read_items() -> Vec<Item> {
    let path = PathBuf::from(env!("CARGO_MANIFEST_DIR")).join(ITEMS);
    let manifest =
        fs::read_to_string(&path).unwrap_or_else(|error| panic!("{}: {error}", path.display()));
    manifest
        .lines()
        .filter(|line| !line.trim().is_empty())
        .map(|line| {
            let mut fields = line.split_whitespace();
            let id = fields.next().expect("an item id").to_owned();
            let width = fields
                .next()
                .expect("a width")
                .parse()
                .expect("a numeric width");
            let height = fields
                .next()
                .expect("a height")
                .parse()
                .expect("a numeric height");
            Item { id, width, height }
        })
        .collect()
}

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
fn render_component_items() {
    let out = env::var("SLINT_ITEMS_OUT")
        .map(PathBuf::from)
        .unwrap_or_else(|_| {
            PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("target/component-items")
        });
    fs::create_dir_all(&out).unwrap();

    slint::platform::set_platform(Box::new(TestingBackend::new(TestingBackendOptions {
        renderer_name: Some("software".into()),
        ..Default::default()
    })))
    .expect("the testing backend must be the first platform");

    let ui = ItemHost::new().unwrap();
    slint_kit::install(&ui);
    kit_theme::apply(&ui);
    ui.show().unwrap();

    for item in read_items() {
        ui.set_item_id(item.id.as_str().into());
        ui.window()
            .set_size(slint::PhysicalSize::new(item.width, item.height));
        // Force bindings and conditionals to settle before the rasterizer walks
        // the tree.
        slint::platform::update_timers_and_animations();

        let snapshot = ui
            .window()
            .take_snapshot()
            .unwrap_or_else(|_| panic!("{} did not render", item.id));
        assert_eq!(
            (snapshot.width(), snapshot.height()),
            (item.width, item.height),
            "{}",
            item.id
        );
        let bytes = snapshot.as_bytes();
        let pixels = bytes.as_chunks::<4>().0;
        let first = pixels[0];
        // An item this gallery does not draw yet renders the empty host.
        // `component_items_test.py` only compares the controls it implements,
        // so those come out uncovered here instead of failing the renderer;
        // an implemented control that paints nothing still fails that
        // comparison.
        if !pixels.iter().any(|pixel| pixel[..3] != first[..3]) {
            println!("uncovered {}", item.id);
        }

        let file = item.id.replace('/', "-");
        // A transparent window background would make the comparator read the
        // window colour as "whatever the viewer chose"; the host fills it.
        write_ppm(
            &out.join(format!("{file}.ppm")),
            snapshot.width(),
            snapshot.height(),
            bytes,
        );
    }
}
