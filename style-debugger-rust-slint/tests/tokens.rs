//! Guards the contract between the token generator and the Slint pages. The
//! page bindings use these names directly, so a renamed token must fail here
//! rather than render a transparent or zero-sized control.

#[test]
fn generated_global_covers_the_roles_the_gallery_uses() {
    let tokens = include_str!("../../libs/common-qt-slint/ui/DesignTokens.slint");

    for needle in [
        "export global DesignTokens",
        "out property <color> colorSurfaceWindow:",
        "out property <color> colorSurfaceDefault:",
        "out property <color> colorTextPrimary:",
        "out property <color> colorTextSecondary:",
        "out property <color> colorAccentPrimary:",
        "out property <color> colorBorderDefault:",
        "out property <length> space8:",
        "out property <string> fontFamilySans:",
        "out property <length> listRowHeightMedium:",
        "out property <length> popoverToastRadius:",
        "out property <length> buttonChangeIndicatorInset:",
        "out property <length> buttonChangeIndicatorSize:",
        "out property <length> sliderPreferredLength:",
        "out property <length> sliderVerticalLength:",
        "out property <length> sliderDialControlSize:",
        "out property <int> motionDurationHover:",
    ] {
        assert!(tokens.contains(needle), "missing {needle}");
    }
}

#[test]
fn shared_components_stay_on_generated_tokens() {
    let components = include_str!("../../libs/common-qt-slint/ui/components.slint");
    assert!(components.contains("import { DesignTokens } from \"DesignTokens.slint\";"));
    for component in [
        "SectionTitle",
        "Caption",
        "Divider",
        "Badge",
        "Card",
        "PaneHeader",
        "EmptyState",
        "Button",
        "ListRow",
        "Tab",
        "TabBar",
    ] {
        assert!(
            components.contains(&format!("export component {component} ")),
            "missing shared component {component}"
        );
    }
    assert!(
        !components.contains('#'),
        "shared components must use generated design tokens, not raw hex colours"
    );
}
