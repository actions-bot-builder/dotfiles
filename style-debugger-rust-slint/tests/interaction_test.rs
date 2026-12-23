//! Interaction regressions for the gallery pages.
//!
//! The snapshot comparator only proves that a page *looks* right, which is how
//! the dialogs tab shipped with every trigger doing nothing and the popups
//! centred instead of placed at their trigger. These tests drive the real
//! components through Slint's testing backend and assert the state the pages
//! publish: a dialog opens with its own heading, a picker lands under the button
//! that opened it, the file menu opens at the pointer, the toast buttons post
//! into the stack, and table line edits and combo boxes commit their changes.
//!
//! They run headless (`init_no_event_loop`), so timers never fire and the toast
//! stack is deterministic.

use i_slint_backend_testing::{ElementHandle, ElementQuery};
use slint::platform::{Key, PointerEventButton, WindowEvent};
use slint::{ComponentHandle, LogicalPosition};

mod ui {
    include!(concat!(env!("OUT_DIR"), "/kit-app.rs"));
}

#[path = "../src/kit_theme.rs"]
mod kit_theme;

use ui::SnapshotWindow;

const DIALOGS_TAB: i32 = 5;
const VIEWS_TAB: i32 = 1;
const THEME_TAB: i32 = 3;

fn window(tab: i32) -> SnapshotWindow {
    i_slint_backend_testing::init_no_event_loop();
    let ui = SnapshotWindow::new().expect("the snapshot window must build");
    slint_kit::install(&ui);
    kit_theme::apply(&ui);
    ui.set_tab(tab);
    ui.window().set_size(slint::PhysicalSize::new(1200, 1000));
    ui.show().expect("the window must show");
    ui
}

#[test]
fn segmented_buttons_keep_one_selection() {
    let ui = window(0);
    assert_eq!(
        ui.get_standard_selected_segment(),
        1,
        "Week starts selected"
    );

    click(&ui, "Day");
    assert_eq!(ui.get_standard_selected_segment(), 0);
    click(&ui, "Month");
    assert_eq!(ui.get_standard_selected_segment(), 2);
    click(&ui, "Month");
    assert_eq!(
        ui.get_standard_selected_segment(),
        2,
        "the group keeps one selected item"
    );
}

#[test]
fn checkable_group_toggles_its_content_state() {
    let ui = window(0);
    assert!(ui.get_standard_checkable_group_checked());

    click(&ui, "Checkable Group Container");
    assert!(!ui.get_standard_checkable_group_checked());
    click(&ui, "Checkable Group Container");
    assert!(ui.get_standard_checkable_group_checked());
}

#[test]
fn calendar_navigates_months_and_selects_a_date() {
    let ui = window(0);
    assert_eq!(ui.get_standard_calendar_month(), 11);
    assert_eq!(ui.get_standard_calendar_year(), 2025);
    assert_eq!(ui.get_standard_calendar_day(), 19);

    click(&ui, "‹");
    assert_eq!(ui.get_standard_calendar_month(), 10);
    click(&ui, "8");
    assert_eq!(ui.get_standard_calendar_day(), 8);
    assert_eq!(ui.get_standard_calendar_month(), 10);
    assert_eq!(ui.get_standard_calendar_year(), 2025);
}

#[test]
fn sliders_and_dial_share_values_with_the_progress_controls() {
    let ui = window(0);
    assert!((ui.get_standard_slider_value() - 0.65).abs() < 0.001);
    assert!((ui.get_standard_vertical_slider_value() - 0.8).abs() < 0.001);

    let dial = find(&ui, "Dial");
    let position = dial.absolute_position();
    let size = dial.size();
    click_at(
        &ui,
        LogicalPosition::new(
            position.x + size.width * 0.8,
            position.y + size.height / 2.0,
        ),
        PointerEventButton::Left,
    );
    assert!(
        (ui.get_standard_slider_value() - 0.8).abs() < 0.08,
        "the dial did not update its linked slider value: {}",
        ui.get_standard_slider_value()
    );

    click(&ui, "Vertical slider");
    assert!(
        (ui.get_standard_vertical_slider_value() - 0.5).abs() < 0.08,
        "the vertical slider did not update its linked progress value: {}",
        ui.get_standard_vertical_slider_value()
    );
}

/// A page combo opens its card inside the page, not in a popup window, and the
/// chosen option becomes the field's value.
#[test]
fn page_combo_opens_its_card_and_applies_the_choice() {
    let ui = window(0);
    assert_eq!(ui.get_standard_combo_text().as_str(), "Selection Option 1");

    click(&ui, "Selection Option 1");
    // The card lists both options under the field.
    click(&ui, "Selection Option 2");
    assert_eq!(ui.get_standard_combo_text().as_str(), "Selection Option 2");
}

fn find(ui: &SnapshotWindow, label: &str) -> ElementHandle {
    ElementQuery::from_root(ui)
        .match_accessible_label(label)
        .find_first()
        .unwrap_or_else(|| panic!("no element labelled `{label}`"))
}

fn centre(element: &ElementHandle) -> LogicalPosition {
    let position = element.absolute_position();
    let size = element.size();
    LogicalPosition::new(
        position.x + size.width / 2.0,
        position.y + size.height / 2.0,
    )
}

fn dispatch(
    ui: &SnapshotWindow,
    position: LogicalPosition,
    button: PointerEventButton,
    pressed: bool,
) {
    let event = if pressed {
        WindowEvent::PointerPressed { position, button }
    } else {
        WindowEvent::PointerReleased { position, button }
    };
    ui.window().dispatch_event(event);
}

fn click_at(ui: &SnapshotWindow, position: LogicalPosition, button: PointerEventButton) {
    ui.window()
        .dispatch_event(WindowEvent::PointerMoved { position });
    dispatch(ui, position, button, true);
    dispatch(ui, position, button, false);
}

fn click(ui: &SnapshotWindow, label: &str) {
    let position = centre(&find(ui, label));
    click_at(ui, position, PointerEventButton::Left);
}

fn key(ui: &SnapshotWindow, text: impl Into<slint::SharedString>) {
    let text = text.into();
    ui.window()
        .dispatch_event(WindowEvent::KeyPressed { text: text.clone() });
    ui.window()
        .dispatch_event(WindowEvent::KeyReleased { text });
}

fn type_text(ui: &SnapshotWindow, text: &str) {
    for character in text.chars() {
        key(ui, character.to_string());
    }
}

/// Two clicks inside the platform's click interval, which is what a widget's
/// double-click edit trigger sees.
fn double_click(ui: &SnapshotWindow, label: &str) {
    let position = centre(&find(ui, label));
    ui.window()
        .dispatch_event(WindowEvent::PointerMoved { position });
    dispatch(ui, position, PointerEventButton::Left, true);
    dispatch(ui, position, PointerEventButton::Left, false);
    dispatch(ui, position, PointerEventButton::Left, true);
    dispatch(ui, position, PointerEventButton::Left, false);
}

#[test]
fn every_dialog_trigger_opens_its_own_dialog_and_closes() {
    let ui = window(DIALOGS_TAB);
    assert_eq!(ui.get_open_dialog(), 0);

    for (trigger, kind, heading) in [
        ("Issues", 1, "Issues"),
        ("Error details", 2, "Error details"),
        ("Preview", 3, "Preview"),
        ("Themes", 4, "Themes"),
    ] {
        click(&ui, trigger);
        assert_eq!(
            ui.get_open_dialog(),
            kind,
            "{trigger} opened the wrong dialog"
        );
        assert_eq!(ui.get_dialog_heading().as_str(), heading);

        click(&ui, "Close");
        assert_eq!(ui.get_open_dialog(), 0, "{trigger} dialog did not close");
    }
}

#[test]
fn picker_opens_under_its_trigger_and_toggles_a_row() {
    let ui = window(DIALOGS_TAB);
    let trigger = find(&ui, "Tag picker");
    let trigger_position = trigger.absolute_position();
    let trigger_size = trigger.size();

    click(&ui, "Tag picker");
    assert!(ui.get_tag_popup_open(), "the tag picker did not open");

    // `Qt::Popup` is placed at the widget that opened it, not centred in the
    // window: the panel's top-left is the trigger's bottom-left.
    assert!(
        (ui.get_tag_popup_x() - trigger_position.x).abs() < 1.0,
        "picker x {} is not the trigger x {}",
        ui.get_tag_popup_x(),
        trigger_position.x
    );
    assert!(
        (ui.get_tag_popup_y() - (trigger_position.y + trigger_size.height)).abs() < 1.0,
        "picker y {} is not the trigger bottom {}",
        ui.get_tag_popup_y(),
        trigger_position.y + trigger_size.height
    );

    // A row click toggles that row and leaves the picker open for more.
    assert!(ui.get_tag_favorites(), "Favorites starts selected");
    click(&ui, "Favorites");
    assert!(
        !ui.get_tag_favorites(),
        "Favorites should have been cleared"
    );
    assert!(
        ui.get_tag_popup_open(),
        "a multi-choice row must not close the picker"
    );

    // Clicking away closes it, as Escape/press-outside does.
    click_at(
        &ui,
        LogicalPosition::new(600.0, 700.0),
        PointerEventButton::Left,
    );
    assert!(
        !ui.get_tag_popup_open(),
        "clicking away must close the picker"
    );
}

#[test]
fn context_menu_opens_at_the_pointer() {
    let ui = window(DIALOGS_TAB);
    let area = ElementQuery::from_root(&ui)
        .match_predicate(|element| {
            element
                .id()
                .map(|id| id.as_str().ends_with("context-area"))
                .unwrap_or(false)
        })
        .find_first()
        .expect("the context menu area must exist");
    let origin = area.absolute_position();
    let point = LogicalPosition::new(origin.x + 40.0, origin.y + 10.0);

    click_at(&ui, point, PointerEventButton::Right);
    assert!(ui.get_menu_open(), "a right click must open the file menu");
    assert!(
        (ui.get_menu_x() - point.x).abs() < 1.0,
        "menu x {} is not the click x {}",
        ui.get_menu_x(),
        point.x
    );
    assert!(
        (ui.get_menu_y() - point.y).abs() < 1.0,
        "menu y {} is not the click y {}",
        ui.get_menu_y(),
        point.y
    );

    // A choice runs and dismisses the menu.
    click(&ui, "Copy path");
    assert!(!ui.get_menu_open(), "choosing an entry must close the menu");
    assert_eq!(ui.get_dialogs_action().as_str(), "Chose a file action");
}

#[test]
fn toast_buttons_post_into_the_stack() {
    let ui = window(DIALOGS_TAB);
    // The rest state is the exported reference's three toasts.
    assert_eq!(ui.get_toast_count(), 3);

    click(&ui, "Warning");
    assert_eq!(ui.get_toast_count(), 4, "Warning must post a toast");
    assert_eq!(ui.get_dialogs_action().as_str(), "Posted a warning toast");

    click(&ui, "Error");
    assert_eq!(ui.get_toast_count(), 5, "Error must post a toast");

    click(&ui, "Stack three");
    assert_eq!(
        ui.get_toast_count(),
        3,
        "Stack three must leave three toasts"
    );
}

#[test]
fn table_line_and_combo_editors_commit_changes() {
    let ui = window(VIEWS_TAB);
    assert_eq!(ui.get_table_editing_row(), -1, "no editor at rest");
    assert_eq!(ui.get_table_editing_column(), -1);
    assert_eq!(
        ui.get_table_second_title().as_str(),
        "Example Novel C: Part Two"
    );
    assert_eq!(ui.get_table_second_rating().as_str(), "8.6");
    assert_eq!(ui.get_table_fourth_status().as_str(), "Archived");

    // A single click selects the row but must not open an editor.
    click(&ui, "Example Novel C: Part Two");
    assert_eq!(ui.get_table_editing_row(), -1);

    double_click(&ui, "Example Novel C: Part Two");
    assert_eq!(
        ui.get_table_editing_row(),
        1,
        "the title editor did not open"
    );
    assert_eq!(ui.get_table_editing_column(), 1);
    key(&ui, Key::End);
    type_text(&ui, " edited");
    assert_eq!(
        ui.get_table_editing_column(),
        1,
        "typing must leave the line editor open"
    );
    key(&ui, Key::Return);
    assert_eq!(ui.get_table_editing_row(), -1);
    assert_eq!(
        ui.get_table_second_title().as_str(),
        "Example Novel C: Part Two edited"
    );
    assert_eq!(
        ui.get_table_action().as_str(),
        "Edited Example Novel C: Part Two edited"
    );

    double_click(&ui, "8.6");
    assert_eq!(ui.get_table_editing_column(), 2);
    key(&ui, Key::End);
    type_text(&ui, "!");
    key(&ui, Key::Return);
    assert_eq!(ui.get_table_second_rating().as_str(), "8.6!");

    // The status column opens its combo, and the option card is part of the
    // table, not a separate popup window: opening it commits the chosen row.
    double_click(&ui, "Archived");
    assert_eq!(
        ui.get_table_editing_row(),
        3,
        "the status editor did not open"
    );
    assert_eq!(ui.get_table_editing_column(), 3);
    // The cell's own "Running" label belongs to row 1; the card opens under
    // row 4, so the lowest match is the option the pointer can reach.
    let running_option = ElementQuery::from_root(&ui)
        .match_accessible_label("Running")
        .find_all()
        .into_iter()
        .max_by(|left, right| {
            left.absolute_position()
                .y
                .partial_cmp(&right.absolute_position().y)
                .expect("a finite position")
        })
        .expect("the status card must expose its Running option");
    running_option.mock_single_click(PointerEventButton::Left);
    assert_eq!(ui.get_table_fourth_status().as_str(), "Running");
    assert_eq!(ui.get_table_editing_row(), -1);
    assert_eq!(ui.get_table_action().as_str(), "Edited Running");
}

/// Typing in a cell and clicking another one must save the edit: the widget
/// table commits on focus-out, so requiring Enter made the gallery lose edits.
#[test]
fn table_line_editor_commits_without_enter() {
    let ui = window(VIEWS_TAB);

    double_click(&ui, "Example Novel C: Part Two");
    assert_eq!(ui.get_table_editing_row(), 1);
    key(&ui, Key::End);
    type_text(&ui, " II");
    // No Return here: the next click anywhere else in the table is the commit.
    click(&ui, "8.6");
    assert_eq!(
        ui.get_table_editing_row(),
        -1,
        "clicking another cell must close the editor"
    );
    assert_eq!(
        ui.get_table_second_title().as_str(),
        "Example Novel C: Part Two II",
        "the typed title was thrown away"
    );
}

/// The three radios are one QButtonGroup: choosing B unchecks A, a disabled
/// radio cannot be chosen, and a click never leaves two of them checked.
#[test]
fn radio_buttons_keep_one_selection() {
    let ui = window(0);
    assert_eq!(ui.get_standard_radio_index(), 0);

    click(&ui, "Radio Option B");
    assert_eq!(ui.get_standard_radio_index(), 1);

    click(&ui, "Radio Option A (Active)");
    assert_eq!(ui.get_standard_radio_index(), 0);

    click(&ui, "Radio Option C (Disabled)");
    assert_eq!(
        ui.get_standard_radio_index(),
        0,
        "a disabled radio must not take the group"
    );
}

/// The spin boxes step from their arrows, and the disabled one stays put.
#[test]
fn spin_box_arrows_step_the_value() {
    let ui = window(0);
    assert!((ui.get_standard_spin_dollar() - 42.0).abs() < 0.01);

    let field = element_with_id(&ui, "dollar-spin-field");
    let position = field.absolute_position();
    let size = field.size();
    // The 13px chevron cells on the field's right edge.
    let up = LogicalPosition::new(position.x + size.width - 10.0, position.y + 6.0);
    let down = LogicalPosition::new(
        position.x + size.width - 10.0,
        position.y + size.height - 6.0,
    );

    click_at(&ui, up, PointerEventButton::Left);
    assert!(
        (ui.get_standard_spin_dollar() - 43.0).abs() < 0.01,
        "the up chevron did not step the value: {}",
        ui.get_standard_spin_dollar()
    );
    click_at(&ui, down, PointerEventButton::Left);
    assert!((ui.get_standard_spin_dollar() - 42.0).abs() < 0.01);

    let disabled = element_with_id(&ui, "count-spin-field");
    let position = disabled.absolute_position();
    let size = disabled.size();
    click_at(
        &ui,
        LogicalPosition::new(position.x + size.width - 10.0, position.y + 6.0),
        PointerEventButton::Left,
    );
    assert!(
        (ui.get_standard_spin_count() - 10.0).abs() < 0.01,
        "a disabled spin box must not step"
    );
}

/// QLineEdit's clear button empties the editable field.
#[test]
fn clear_button_empties_the_editable_field() {
    let ui = window(0);
    assert_eq!(
        ui.get_standard_clearable_text().as_str(),
        "Editable text with clear button"
    );

    click(&ui, "Clear");
    assert_eq!(ui.get_standard_clearable_text().as_str(), "");
}

/// The selection combo lists the third option the QML gallery has, and the font
/// combo's choice is what the preview text is drawn in.
#[test]
fn combo_third_option_and_live_font_preview() {
    let ui = window(0);

    click(&ui, "Selection Option 1");
    click(&ui, "Selection Option 3");
    assert_eq!(ui.get_standard_combo_text().as_str(), "Selection Option 3");

    assert_eq!(
        ui.get_standard_preview_font().as_str(),
        "Atkinson Hyperlegible Next"
    );
    click(&ui, "Atkinson Hyperlegible Next");
    click(&ui, "Adwaita Mono");
    assert_eq!(ui.get_standard_preview_font().as_str(), "Adwaita Mono");
}

/// The buttons the QML gallery announces report the same actions.
#[test]
fn standard_buttons_report_their_action() {
    let ui = window(0);

    click(&ui, "Standard QPushButton");
    assert_eq!(ui.get_standard_action().as_str(), "Standard button clicked");

    click(&ui, "Accent Primary Action");
    assert_eq!(ui.get_standard_action().as_str(), "Accent button clicked");

    click(&ui, "Browse");
    assert_eq!(ui.get_standard_action().as_str(), "Browse clicked");
}

/// The media cards' glyph buttons and the base cards' Open buttons report the
/// action and the row they belong to, as their QML counterparts announce.
#[test]
fn media_and_base_card_actions_report_their_row() {
    let ui = window(VIEWS_TAB);

    let play = topmost(&ui, "▶");
    play.mock_single_click(PointerEventButton::Left);
    assert_eq!(
        ui.get_table_action().as_str(),
        "Card action 'Play' fired on row 0"
    );

    let open = topmost(&ui, "Open");
    open.mock_single_click(PointerEventButton::Left);
    assert_eq!(
        ui.get_table_action().as_str(),
        "Card action 'Open' fired on BaseCard row 0"
    );
}

/// The first of several elements carrying the same label, top to bottom.
fn topmost(ui: &SnapshotWindow, label: &str) -> ElementHandle {
    ElementQuery::from_root(ui)
        .match_accessible_label(label)
        .find_all()
        .into_iter()
        .min_by(|left, right| {
            left.absolute_position()
                .y
                .partial_cmp(&right.absolute_position().y)
                .expect("a finite position")
        })
        .unwrap_or_else(|| panic!("no element labelled `{label}`"))
}

/// The views toolbar reports what it did instead of doing nothing.
#[test]
fn views_toolbar_buttons_report_their_action() {
    let ui = window(VIEWS_TAB);

    click(&ui, "Switch view");
    assert_eq!(ui.get_table_action().as_str(), "Switched view mode");

    click(&ui, "Copy selection");
    assert_eq!(
        ui.get_table_action().as_str(),
        "Copied selected list row to clipboard"
    );
}

fn element_with_id(ui: &SnapshotWindow, suffix: &str) -> ElementHandle {
    let needle = suffix.to_owned();
    ElementQuery::from_root(ui)
        .match_predicate(move |element| {
            element
                .id()
                .map(|id| id.as_str().ends_with(&needle))
                .unwrap_or(false)
        })
        .find_first()
        .unwrap_or_else(|| panic!("no element with id ending in `{suffix}`"))
}

/// The theme slider is the page's score model, not a painted handle: dragging
/// it moves the published score and the "x.x / 10.0" label with it.
#[test]
fn theme_score_slider_updates_the_score_and_label() {
    let ui = window(THEME_TAB);
    assert!((ui.get_theme_score() - 7.5).abs() < 0.01);
    assert_eq!(ui.get_theme_score_label().as_str(), "7.5 / 10.0");

    let slider = find(&ui, "Score slider");
    let position = slider.absolute_position();
    let size = slider.size();
    click_at(
        &ui,
        LogicalPosition::new(
            position.x + size.width * 0.9,
            position.y + size.height / 2.0,
        ),
        PointerEventButton::Left,
    );

    let score = ui.get_theme_score();
    assert!(
        (8.6..=9.4).contains(&score),
        "the slider did not move the score: {score}"
    );
    assert_ne!(
        ui.get_theme_score_label().as_str(),
        "7.5 / 10.0",
        "the label still shows the rest-state score"
    );
    assert!(ui.get_theme_score_label().as_str().ends_with(" / 10.0"));
}

/// The WCAG calculator recomputes from the picked sample colours: at rest it
/// reports the C++ tab's green-on-white 5.13:1, and a light danger background
/// drops it under the AA threshold and flips both badges.
#[test]
fn theme_contrast_picker_updates_ratio_and_badges() {
    let ui = window(THEME_TAB);
    assert!(
        (ui.get_theme_ratio() - 5.13).abs() < 0.02,
        "the rest ratio is {} not the reference 5.13",
        ui.get_theme_ratio()
    );
    assert!(ui.get_theme_passes_aa());
    assert!(!ui.get_theme_passes_aaa());

    click(&ui, "Pick Background");
    click(&ui, "Danger");

    assert!(
        ui.get_theme_ratio() < 4.5,
        "a light background should fail AA: {}",
        ui.get_theme_ratio()
    );
    assert!(!ui.get_theme_passes_aa());
}

/// Typing in the tag field drives the preview chip, which used to be a painted
/// SAMPLE button that did nothing.
#[test]
fn theme_tag_field_updates_the_preview_chip() {
    let ui = window(THEME_TAB);
    assert_eq!(ui.get_theme_tag_preview().as_str(), "SAMPLE");

    click_at(
        &ui,
        centre(&find(
            &ui,
            "Type any tag to view its deterministic palette…",
        )),
        PointerEventButton::Left,
    );
    type_text(&ui, "drama");
    assert_eq!(ui.get_theme_tag_preview().as_str(), "DRAMA");
}

/// A press outside the open page combo closes it, as the QML popup does, and
/// does not swallow the choice already made.
#[test]
fn page_combo_card_closes_on_a_click_away() {
    let ui = window(0);
    click(&ui, "Selection Option 1");
    assert!(ui.get_standard_combo_open(), "the card did not open");

    click(&ui, "Browse");
    assert!(
        !ui.get_standard_combo_open(),
        "a click away must close the card"
    );
    assert_eq!(ui.get_standard_combo_text().as_str(), "Selection Option 1");
}

/// A click on a toast dismisses it; the toast used to carry a zero-height hit
/// area, so only the timer (which never runs headless) could remove it.
#[test]
fn clicking_a_toast_dismisses_it() {
    let ui = window(DIALOGS_TAB);
    assert_eq!(ui.get_toast_count(), 3);

    click(&ui, "Changes saved");
    assert_eq!(ui.get_toast_count(), 2, "the toast ignored the click");
}

/// Clicking a different cell in the edited row closes the status cell's option
/// card and its combo, instead of leaving a card-less open editor behind.
#[test]
fn table_status_card_closes_when_another_cell_is_clicked() {
    let ui = window(VIEWS_TAB);

    double_click(&ui, "Archived");
    assert_eq!(ui.get_table_editing_column(), 3);
    assert!(
        ui.get_table_status_card_open(),
        "the status card did not open"
    );

    click(&ui, "Example Novel C: Part Two");

    assert!(!ui.get_table_status_card_open());
    assert_eq!(ui.get_table_editing_row(), -1);
    assert_eq!(ui.get_table_editing_column(), -1);
    // Clicking away is not a choice: the status keeps its value.
    assert_eq!(ui.get_table_fourth_status().as_str(), "Archived");
}

/// Collapsing the tree's root chevron hides the whole tree but keeps the row
/// selected and the root itself visible.
#[test]
fn tree_root_branch_collapses_the_whole_tree() {
    let ui = window(VIEWS_TAB);
    assert!(ui.get_tree_shows_visible());

    let root_row = ElementQuery::from_root(&ui)
        .match_predicate(|element| {
            element
                .id()
                .map(|id| id.as_str().ends_with("tree-root-row"))
                .unwrap_or(false)
        })
        .find_first()
        .expect("the tree's root row must exist");
    let position = root_row.absolute_position();
    click_at(
        &ui,
        LogicalPosition::new(position.x + 14.0, position.y + root_row.size().height / 2.0),
        PointerEventButton::Left,
    );

    assert!(
        !ui.get_tree_shows_visible(),
        "the root chevron did not collapse the tree"
    );
    assert_eq!(
        ui.get_tree_current_row(),
        0,
        "collapsing a branch must not change the selection"
    );
}

/// The tree's branches open and close, and a row click moves the current row.
#[test]
fn tree_branches_toggle_and_rows_select() {
    let ui = window(VIEWS_TAB);
    assert!(ui.get_tree_shows_visible());
    assert!(ui.get_tree_show_leaf_visible());

    // The chevron sits in the 12px slot before the label.
    let shows = find(&ui, "Shows");
    let position = shows.absolute_position();
    let chevron = LogicalPosition::new(position.x - 14.0, position.y + shows.size().height / 2.0);
    click_at(&ui, chevron, PointerEventButton::Left);
    assert!(
        !ui.get_tree_show_leaf_visible(),
        "the Shows branch did not close"
    );
    // Closing a branch hides only its children: the branch row stays.
    assert!(ui.get_tree_shows_visible());

    click_at(&ui, chevron, PointerEventButton::Left);
    assert!(ui.get_tree_show_leaf_visible(), "the branch did not reopen");

    click(&ui, "True Detective");
    assert_eq!(ui.get_tree_current_row(), 2);
}

/// The kit theme is this application's palette, not the kit's Tailwind one.
#[test]
fn kit_theme_carries_design_tokens() {
    use slint::Global as _;

    let ui = window(0);
    let theme = slint_kit::ui::KitThemeContext::get(&ui).get_current();
    let token = |(red, green, blue, alpha): (u8, u8, u8, u8)| {
        slint::Color::from_argb_u8(alpha, red, green, blue)
    };

    assert_eq!(
        theme.canvas,
        token(kit_theme::tokens::color::SURFACE_WINDOW_RGBA),
        "the kit canvas must be the gallery window colour"
    );
    assert_eq!(
        theme.accent,
        token(kit_theme::tokens::color::ACCENT_PRIMARY_RGBA),
        "the kit accent must be the gallery accent"
    );
    assert_eq!(
        theme.text_primary,
        token(kit_theme::tokens::color::TEXT_PRIMARY_RGBA)
    );

    let shipped = ui.global::<slint_kit::ui::KitThemes>().get_dark();
    assert_ne!(
        theme.canvas, shipped.canvas,
        "applying the tokens must replace the shipped Tailwind canvas"
    );
}

/// The kit's token groups follow the same tokens as the hand-painted pages.
#[test]
fn kit_theme_groups_carry_design_tokens() {
    use slint::Global as _;

    let ui = window(0);
    let theme = slint_kit::ui::KitThemeContext::get(&ui).get_current();

    assert_eq!(
        theme.shape.radius_control,
        kit_theme::tokens::geometry::CORNER_RADIUS_PX,
        "control corners must be the QProxyStyle radius"
    );
    assert_eq!(
        theme.spacing.medium.height, 26.0,
        "the gallery's standard control is 26px tall"
    );
    assert_eq!(theme.spacing.compact.height, 24.0);
    assert_eq!(
        theme.typography.size_body,
        kit_theme::tokens::font_size::STEP_BASE
    );
    assert_eq!(
        theme.typography.family.as_str(),
        "Atkinson Hyperlegible Next"
    );
    assert_eq!(
        theme.focus.width,
        kit_theme::tokens::geometry::FOCUS_UNDERLINE_ACTIVE
    );
    assert_eq!(
        theme.motion.fast,
        kit_theme::tokens::motion::DURATION_HOVER_MS as i64
    );
}

/// Kit supplies the button's keyboard activation: Space on the focused button
/// runs the same action as a click.
#[test]
fn kit_button_activates_with_space() {
    let ui = window(DIALOGS_TAB);
    assert_eq!(ui.get_toast_count(), 3);

    click(&ui, "Warning");
    assert_eq!(ui.get_toast_count(), 4, "the click must post a toast");

    key(&ui, " ");
    assert_eq!(
        ui.get_toast_count(),
        5,
        "Space did not activate the focused kit button"
    );
}
