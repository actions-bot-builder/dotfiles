//! The repository's DTCG tokens projected into slint-kit's `KitTheme`.
//!
//! Kit components read `KitThemeContext.current`. The shipped kit themes are
//! Tailwind's palette, so this module copies the dark one and replaces its
//! semantic colours with the same generated tokens the C++ `QProxyStyle` and
//! the QML `CommonUi` module read. That is the "customization" the kit
//! documents: a `KitTheme` is a plain value, and every component that takes a
//! `theme` (or reads the context) paints with these values.
//!
//! The tokens are the generated Rust face of the DTCG files, the third face
//! beside `DesignTokens.slint` and the C++ header, so the theme cannot drift
//! from the rest of the repository.

use slint::ComponentHandle;
use slint_kit::ui::{KitThemeContext, KitThemes};

// The generated module starts with `#![allow(dead_code)]`, which is only legal
// as a module file's own inner attribute.
#[path = "../../libs/design-tokens/generated/rust/tokens.rs"]
pub mod tokens;

fn color((red, green, blue, alpha): (u8, u8, u8, u8)) -> slint::Color {
    slint::Color::from_argb_u8(alpha, red, green, blue)
}

/// The kit globals every generated window carries. `slint_kit::install` needs
/// the concrete component type (the global impls are generated per window), so
/// callers install first and then hand the window here.
pub trait ThemedWindow: ComponentHandle {
    fn kit_themes(&self) -> KitThemes<'_>;
    fn kit_theme_context(&self) -> KitThemeContext<'_>;
}

macro_rules! themed_window {
    ($window:ty) => {
        impl ThemedWindow for $window {
            fn kit_themes(&self) -> KitThemes<'_> {
                self.global::<KitThemes>()
            }
            fn kit_theme_context(&self) -> KitThemeContext<'_> {
                self.global::<KitThemeContext>()
            }
        }
    };
}

themed_window!(crate::ui::AppWindow);
themed_window!(crate::ui::SnapshotWindow);
themed_window!(crate::ui::ItemHost);

/// Overlay the DTCG semantic colours on the shipped dark theme.
///
/// The shipped value is the base so every nested group (shape, typography,
/// spacing, motion, geometry, icons) starts complete; the kit treats an omitted
/// struct field as zero, and a partial literal would paint transparent.
pub fn apply<W: ThemedWindow>(window: &W) {
    let mut theme = window.kit_themes().get_dark();

    // Surfaces.
    theme.canvas = color(tokens::color::SURFACE_WINDOW_RGBA);
    theme.surface = color(tokens::color::SURFACE_DEFAULT_RGBA);
    theme.surface_raised = color(tokens::color::SURFACE_ELEVATED_RGBA);
    theme.surface_inset = color(tokens::color::SURFACE_INPUT_RGBA);

    // Ink.
    theme.text_primary = color(tokens::color::TEXT_PRIMARY_RGBA);
    theme.text_secondary = color(tokens::color::TEXT_SECONDARY_RGBA);
    theme.placeholder = color(tokens::color::TEXT_DIM_RGBA);

    // Actions.
    theme.accent = color(tokens::color::ACCENT_PRIMARY_RGBA);
    theme.accent_hover = color(tokens::color::ACCENT_HOVER_RGBA);
    theme.accent_pressed = color(tokens::color::SURFACE_SELECTION_RGBA);
    theme.accent_subtle = color(tokens::color::SURFACE_FOCUSED_RGBA);
    theme.on_accent = color(tokens::color::TEXT_ON_ACCENT_RGBA);
    theme.selection = color(tokens::color::SURFACE_SELECTION_RGBA);
    theme.on_selection = color(tokens::color::TEXT_PRIMARY_RGBA);

    // Controls and choices.
    theme.control_fill = color(tokens::color::SURFACE_BUTTON_RGBA);
    theme.control_border = color(tokens::color::BORDER_DEFAULT_RGBA);
    theme.choice_fill = color(tokens::color::SURFACE_SELECTION_RGBA);
    theme.on_choice_fill = color(tokens::color::TEXT_PRIMARY_RGBA);
    theme.border_subtle = color(tokens::color::BORDER_SUBTLE_RGBA);
    theme.border_strong = color(tokens::color::BORDER_DEFAULT_RGBA);

    // States.
    theme.hover = color(tokens::color::SURFACE_FOCUSED_RGBA);
    theme.pressed = color(tokens::color::SURFACE_PRESSED_RGBA);
    theme.disabled_fill = color(tokens::color::SURFACE_ELEVATED_RGBA);
    theme.disabled_text = color(tokens::color::TEXT_DIM_RGBA);
    theme.scrim = color((0, 0, 0, 0x66));

    // Feedback.
    theme.danger = color(tokens::color::ACCENT_DANGER_RGBA);
    theme.danger_hover = color(tokens::color::ACCENT_DANGER_HOVER_RGBA);
    theme.danger_pressed = color(tokens::color::ACCENT_DANGER_DEEP_RGBA);
    theme.danger_subtle = color(tokens::color::SURFACE_ERROR_RGBA);
    theme.on_danger = color(tokens::color::TEXT_ON_ACCENT_RGBA);

    theme.success = color(tokens::color::ACCENT_SUCCESS_RGBA);
    theme.success_hover = color(tokens::color::ACCENT_SUCCESS_HOVER_RGBA);
    theme.success_pressed = color(tokens::color::ACCENT_SUCCESS_DEEP_RGBA);
    theme.success_subtle = color(tokens::color::SURFACE_SUCCESS_RGBA);
    theme.on_success = color(tokens::color::TEXT_ON_ACCENT_RGBA);

    theme.warning = color(tokens::color::ACCENT_WARNING_RGBA);
    theme.warning_hover = color(tokens::color::ACCENT_WARNING_HOVER_RGBA);
    theme.warning_pressed = color(tokens::color::BORDER_WARNING_RGBA);
    theme.warning_subtle = color(tokens::color::SURFACE_WARNING_RGBA);
    theme.on_warning = color(tokens::color::TEXT_ON_ACCENT_RGBA);

    theme.information = color(tokens::color::ACCENT_INFO_RGBA);
    theme.information_hover = color(tokens::color::ACCENT_HOVER_RGBA);
    theme.information_pressed = color(tokens::color::BORDER_ACTIVE_RGBA);
    theme.information_subtle = color(tokens::color::SURFACE_FOCUSED_RGBA);
    theme.on_information = color(tokens::color::TEXT_ON_ACCENT_RGBA);

    // Shape: the QProxyStyle radii, border widths and icon stroke.
    theme.shape.radius_control = tokens::geometry::CORNER_RADIUS_PX;
    theme.shape.radius_container = tokens::geometry::RADIUS_CARD;
    theme.shape.radius_overlay = tokens::geometry::RADIUS_TOAST;
    theme.shape.radius_pill = 999.0;
    theme.shape.border_width = tokens::geometry::BORDER_WIDTH;
    theme.shape.border_width_strong = tokens::geometry::FOCUS_UNDERLINE_ACTIVE;
    theme.shape.icon_stroke = 2.0;

    // Typography: the same faces and scale as `DesignTokens.slint`.
    theme.typography.family = "Atkinson Hyperlegible Next".into();
    theme.typography.family_monospace = "JetBrainsMono Nerd Font".into();
    theme.typography.size_caption = tokens::font_size::STEP_2XS;
    theme.typography.size_control = tokens::font_size::STEP_XS;
    theme.typography.size_body = tokens::font_size::STEP_BASE;
    theme.typography.size_subtitle = tokens::font_size::STEP_TITLE;
    theme.typography.size_title = tokens::font_size::STEP_TITLE;
    theme.typography.size_display = tokens::font_size::STEP_2XL;
    theme.typography.weight_regular = 400;
    theme.typography.weight_medium = 500;
    theme.typography.weight_semibold = 600;
    theme.typography.weight_bold = 700;

    // Spacing: a 4px unit, and the gallery's 26px control (24px compact).
    theme.spacing.unit = tokens::spacing::SPACE_4;
    theme.spacing.compact.height = 24.0;
    theme.spacing.compact.padding_inline = 8.0;
    theme.spacing.compact.padding_block = 2.0;
    theme.spacing.medium.height = 26.0;
    theme.spacing.medium.padding_inline = 12.0;
    theme.spacing.medium.padding_block = 3.0;
    theme.spacing.comfortable.height = 32.0;
    theme.spacing.comfortable.padding_inline = 16.0;
    theme.spacing.comfortable.padding_block = 6.0;

    // Focus: the accent ring, solid, at the 2px emphasis width.
    theme.focus.color = color(tokens::color::ACCENT_PRIMARY_RGBA);
    theme.focus.invalid_color = color(tokens::color::ACCENT_DANGER_RGBA);
    theme.focus.width = tokens::geometry::FOCUS_UNDERLINE_ACTIVE;
    theme.focus.offset = 0.0;

    // Motion: the hover and branch durations the pages already animate with.
    theme.motion.fast = tokens::motion::DURATION_HOVER_MS as i64;
    theme.motion.base = tokens::motion::DURATION_BRANCH_MS as i64;

    // This gallery is a dark-only debugger, like the C++ and QML ones.
    theme.text_scale = 1.0;
    theme.reduced_motion = false;

    window.kit_theme_context().set_current(theme);
}
