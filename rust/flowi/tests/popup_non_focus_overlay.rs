//! Headless integration tests for non-focus-stealing interactive element-anchored `Popup` overlays:
//! focus retention during typing, pointer capture (hover, wheel, click without fall-through),
//! click-before-blur & anchor-union outside-click dismissal, nested popup coexistence, and
//! element-anchored viewport flip-on-overflow.

use std::sync::Mutex;

use flowi::{
    col, element_id, element_state, fit, fixed, grow, Application, Button, Color, ElementId,
    ElementState, EmbeddedSettings, InputEvent, Item, ItemFlags, Key, KeyEvent, KeyEventType,
    KeyModifier, Layout, LayoutDirection, LayoutSizing, MouseButton, MouseButtonData,
    MouseEventKind, MouseMoveData, MouseWheelData, Popup, PopupAnchor, PopupConfig, SafeMouseEvent,
    SafeTextInputEvent, Scroll, ScrollAreaConfig, Signal, TextInput, TextInputConfig, UiInput,
    Vec2, WidgetConfig,
};

const OVERLAY_Z_INDEX: i16 = 200;
const OVERLAY_OFFSET_Y: f32 = 4.0;

static APP_LOCK: Mutex<()> = Mutex::new(());

fn lock_app() -> std::sync::MutexGuard<'static, ()> {
    APP_LOCK.lock().unwrap_or_else(|e| e.into_inner())
}

fn push_move(app: &Application, pos: Vec2) {
    app.push_input(InputEvent::Mouse(SafeMouseEvent {
        kind: MouseEventKind::Move(MouseMoveData {
            x: pos.x,
            y: pos.y,
            delta_x: 0.0,
            delta_y: 0.0,
        }),
        timestamp: 0,
    }));
}

fn push_btn_kind(app: &Application, button: MouseButton, pos: Vec2, down: bool) {
    let data = MouseButtonData {
        button,
        x: pos.x,
        y: pos.y,
        click_count: 1,
    };
    app.push_input(InputEvent::Mouse(SafeMouseEvent {
        kind: if down {
            MouseEventKind::ButtonDown(data)
        } else {
            MouseEventKind::ButtonUp(data)
        },
        timestamp: 0,
    }));
}

fn push_btn(app: &Application, pos: Vec2, down: bool) {
    push_btn_kind(app, MouseButton::Left, pos, down);
}

fn push_wheel(app: &Application, delta: Vec2) {
    app.push_input(InputEvent::Mouse(SafeMouseEvent {
        kind: MouseEventKind::Wheel(MouseWheelData {
            x: delta.x,
            y: delta.y,
        }),
        timestamp: 0,
    }));
}

fn push_text(app: &Application, text: &str) {
    app.push_input(InputEvent::TextInput(SafeTextInputEvent {
        text,
        timestamp: 0,
    }));
}

fn push_key(app: &Application, key: Key, down: bool) {
    app.push_input(InputEvent::Key(KeyEvent {
        r#type: if down {
            KeyEventType::Down
        } else {
            KeyEventType::Up
        },
        key,
        modifiers: KeyModifier::NONE,
        repeat: false,
        timestamp: 0,
    }));
}

fn center(e: ElementState) -> Vec2 {
    Vec2::new(e.pos.x + e.size.x * 0.5, e.pos.y + e.size.y * 0.5)
}

fn contains(e: ElementState, pos: Vec2) -> bool {
    pos.x >= e.pos.x
        && pos.x <= e.pos.x + e.size.x
        && pos.y >= e.pos.y
        && pos.y <= e.pos.y + e.size.y
}

fn passive_overlay_config(auto_close: bool) -> PopupConfig {
    PopupConfig {
        anchor: PopupAnchor::Element,
        offset: Vec2::new(0.0, OVERLAY_OFFSET_Y),
        z_index: OVERLAY_Z_INDEX,
        capture_input: true,
        auto_close,
        preserve_focus: true,
        ..PopupConfig::default()
    }
}

fn point_dialog_config(point: Vec2, z_index: i16) -> PopupConfig {
    PopupConfig {
        anchor: PopupAnchor::Point,
        point,
        z_index,
        capture_input: true,
        auto_close: true,
        ..PopupConfig::default()
    }
}

struct PopupTrace {
    was_closed: bool,
    closed_scope: ElementId,
    active_scope: ElementId,
}

impl PopupTrace {
    fn new() -> Self {
        Self {
            was_closed: false,
            closed_scope: ElementId::INVALID,
            active_scope: ElementId::INVALID,
        }
    }

    fn poll_closed(&mut self) {
        self.was_closed = Popup::was_closed();
        self.closed_scope = Popup::closed_scope_id();
    }

    fn poll_active(&mut self) {
        self.active_scope = Popup::active_scope_id();
    }

    fn closed(&self, id: &str) -> bool {
        self.was_closed && self.closed_scope == element_id(id, 0)
    }

    fn assert_dismissed_scope(&self, closed: ElementId, active: ElementId) {
        assert!(self.was_closed, "expected dismissal on this frame");
        assert_eq!(self.closed_scope, closed);
        assert_eq!(self.active_scope, active);
    }
}

fn run_frame<S>(app: &mut Application, state: &mut S, draw: impl FnOnce(&mut S)) {
    app.begin_frame(1.0 / 60.0);
    draw(state);
    app.end_frame();
}

fn pump<S>(app: &mut Application, state: &mut S, count: usize, mut draw: impl FnMut(&mut S)) {
    for _ in 0..count {
        run_frame(app, state, &mut draw);
    }
}

fn click_two_frame<S>(
    app: &mut Application,
    state: &mut S,
    pos: Vec2,
    mut draw: impl FnMut(&mut S),
) {
    push_move(app, pos);
    run_frame(app, state, &mut draw);
    push_btn(app, pos, true);
    run_frame(app, state, &mut draw);
    push_btn(app, pos, false);
    run_frame(app, state, &mut draw);
}

struct ScrollColumnSpec<'a> {
    scroll_id: &'a str,
    prefix: &'a str,
    height: f32,
}

fn draw_scroll_column(spec: ScrollColumnSpec<'_>) -> ElementState {
    Scroll::area_begin(
        spec.scroll_id,
        ScrollAreaConfig {
            sizing: LayoutSizing::new(fixed!(180.0), fixed!(spec.height)),
            direction: LayoutDirection::TopToBottom,
            child_gap: 4,
            background_color: Color::rgb(35, 35, 35),
            smooth_scroll: false,
            scroll_speed: 30.0,
            ..ScrollAreaConfig::default()
        },
    );
    let mut first = ElementState::default();
    for i in 0..8 {
        let id = format!("{}_{i}", spec.prefix);
        let _ = Button::new(id.as_str(), WidgetConfig::default());
        if i == 0 {
            first = element_state(id.as_str());
        }
    }
    Scroll::area_end();
    first
}

struct AutocompleteScene {
    input: TextInput,
    open: bool,
    input_focused: bool,
    row0_sig: Option<Signal>,
    row1_sig: Option<Signal>,
    under_sig: Option<Signal>,
    input_elem: ElementState,
    row0_elem: ElementState,
    row1_elem: ElementState,
    under_elem: ElementState,
    bg_item0_elem: ElementState,
    popup_item0_elem: ElementState,
    popup: PopupTrace,
    blurred: bool,
    show_scroll_areas: bool,
}

impl AutocompleteScene {
    fn new() -> Self {
        Self {
            input: TextInput::new(),
            open: false,
            input_focused: false,
            row0_sig: None,
            row1_sig: None,
            under_sig: None,
            input_elem: ElementState::default(),
            row0_elem: ElementState::default(),
            row1_elem: ElementState::default(),
            under_elem: ElementState::default(),
            bg_item0_elem: ElementState::default(),
            popup_item0_elem: ElementState::default(),
            popup: PopupTrace::new(),
            blurred: false,
            show_scroll_areas: false,
        }
    }

    fn assert_focused_open(&self) {
        assert!(self.input_focused, "input must stay focused");
        assert!(!self.blurred, "input must not blur");
        assert!(!self.popup.was_closed, "popup must stay open");
    }

    fn row0(&self) -> Signal {
        self.row0_sig.expect("row0 should have been drawn")
    }

    fn row1(&self) -> Signal {
        self.row1_sig.expect("row1 should have been drawn")
    }

    fn under(&self) -> Signal {
        self.under_sig
            .expect("underneath_btn should have been drawn")
    }
}

fn draw_autocomplete_scene(s: &mut AutocompleteScene) {
    s.popup.poll_closed();
    s.row0_sig = None;
    s.row1_sig = None;
    s.under_sig = None;

    col! { width: grow!(), height: grow!(), gap: 4 {
        s.input_focused = s
            .input
            .show(
                "ac_input",
                TextInputConfig {
                    min_width: 180.0,
                    retain_focus_on_nav: true,
                    ..Default::default()
                },
            )
            .focused;
        s.input_elem = element_state("ac_input");
        s.blurred = s.input.blurred();

        if s.show_scroll_areas {
            s.bg_item0_elem = draw_scroll_column(ScrollColumnSpec {
                scroll_id: "bg_scroll",
                prefix: "bg_row",
                height: 120.0,
            });
        } else {
            s.under_sig = Some(Button::new("underneath_btn", WidgetConfig::default()));
            s.under_elem = element_state("underneath_btn");
        }
    }}

    if s.open {
        let _popup = Popup::begin("ac_input", passive_overlay_config(true));
        col! { "ac_panel", width: fixed!(200.0), height: fixed!(120.0), color: [45, 45, 50] {
            if s.show_scroll_areas {
                s.popup_item0_elem = draw_scroll_column(ScrollColumnSpec {
                    scroll_id: "popup_scroll",
                    prefix: "pop_row",
                    height: 110.0,
                });
            } else {
                s.row0_sig = Some(Button::new("ac_row_0", WidgetConfig::default()));
                s.row0_elem = element_state("ac_row_0");
                s.row1_sig = Some(Button::new("ac_row_1", WidgetConfig::default()));
                s.row1_elem = element_state("ac_row_1");
            }
        }}
    }

    s.popup.poll_active();
}

#[test]
fn non_focus_overlay_keeps_input_focus_and_typing_uninterrupted() {
    let _guard = lock_app();
    let mut app = Application::embedded(EmbeddedSettings::new(400, 300)).expect("embedded flowi");
    let mut s = AutocompleteScene::new();

    s.input.request_focus(false);
    pump(&mut app, &mut s, 2, draw_autocomplete_scene);
    assert!(s.input_focused);

    s.open = true;
    run_frame(&mut app, &mut s, draw_autocomplete_scene);
    assert_eq!(s.popup.active_scope, ElementId::INVALID);
    s.assert_focused_open();

    push_text(&app, "hello");
    run_frame(&mut app, &mut s, draw_autocomplete_scene);
    assert_eq!(s.input.text(), "hello");
    s.assert_focused_open();

    push_text(&app, "_world");
    run_frame(&mut app, &mut s, draw_autocomplete_scene);
    assert_eq!(s.input.text(), "hello_world");
    s.assert_focused_open();
}

#[test]
fn non_focus_overlay_captures_hover_wheel_and_click_without_fallthrough() {
    let _guard = lock_app();
    let mut app = Application::embedded(EmbeddedSettings::new(400, 300)).expect("embedded flowi");
    let mut s = AutocompleteScene::new();
    s.open = true;

    pump(&mut app, &mut s, 2, draw_autocomplete_scene);
    let row0_pos = center(s.row0_elem);
    assert!(contains(s.under_elem, row0_pos));

    // Hover and click on a row directly over `underneath_btn` must not fall through.
    push_move(&app, row0_pos);
    pump(&mut app, &mut s, 3, draw_autocomplete_scene);
    assert!(s.row0().hovered);
    assert!(!s.under().hovered);

    click_two_frame(&mut app, &mut s, row0_pos, draw_autocomplete_scene);
    assert!(s.row0().clicked);
    assert!(!s.under().clicked);

    // Wheel scrolling over the popup's ScrollArea scrolls only the popup, never the ScrollArea underneath.
    s.show_scroll_areas = true;
    pump(&mut app, &mut s, 3, draw_autocomplete_scene);
    let bg_y_before = s.bg_item0_elem.pos.y;
    let pop_y_before = s.popup_item0_elem.pos.y;

    push_move(&app, center(s.popup_item0_elem));
    run_frame(&mut app, &mut s, draw_autocomplete_scene);
    push_wheel(&app, Vec2::new(0.0, -2.0));
    pump(&mut app, &mut s, 2, draw_autocomplete_scene);

    assert!(s.popup_item0_elem.pos.y < pop_y_before - 1.0);
    assert!((s.bg_item0_elem.pos.y - bg_y_before).abs() < 1e-3);
}

#[test]
fn non_focus_overlay_empty_panel_blocks_click_fallthrough() {
    let _guard = lock_app();
    let mut app = Application::embedded(EmbeddedSettings::new(400, 300)).expect("embedded flowi");

    let mut state = (None::<Signal>, ElementState::default());
    let draw = |(under_sig, under_elem): &mut (Option<Signal>, ElementState)| {
        col! { width: grow!(), height: grow!(), gap: 4 {
            col! { "anchor_box", width: fixed!(160.0), height: fixed!(24.0) {} }
            *under_sig = Some(Button::new("covered_btn", WidgetConfig::default()));
            *under_elem = element_state("covered_btn");
        }}
        let _p = Popup::begin("anchor_box", passive_overlay_config(true));
        col! { "blank_cover", width: fixed!(200.0), height: fixed!(80.0), color: [50, 50, 55] {} }
    };

    pump(&mut app, &mut state, 2, draw);
    assert!(state.1.found);

    let pos = center(state.1);
    click_two_frame(&mut app, &mut state, pos, draw);
    let sig = state.0.expect("covered_btn should have been drawn");
    assert!(!sig.hovered);
    assert!(!sig.pressed);
    assert!(!sig.clicked);
}

fn verify_row_clicks_before_blur(app: &mut Application, s: &mut AutocompleteScene) {
    let row0_pos = center(s.row0_elem);
    push_move(app, row0_pos);
    run_frame(app, s, draw_autocomplete_scene);
    push_btn(app, row0_pos, true);
    run_frame(app, s, draw_autocomplete_scene);
    s.assert_focused_open();

    push_btn(app, row0_pos, false);
    run_frame(app, s, draw_autocomplete_scene);
    assert!(s.row0().clicked);
    s.assert_focused_open();

    // Same-frame fast-tap on row 1 also delivers `clicked` without blurring or dismissing.
    let row1_pos = center(s.row1_elem);
    push_move(app, row1_pos);
    push_btn(app, row1_pos, true);
    push_btn(app, row1_pos, false);
    run_frame(app, s, draw_autocomplete_scene);
    assert!(s.row1().clicked);
    s.assert_focused_open();
}

#[test]
fn click_before_blur_and_anchor_union_outside_click_dismissal() {
    let _guard = lock_app();
    let mut app = Application::embedded(EmbeddedSettings::new(400, 300)).expect("embedded flowi");
    let mut s = AutocompleteScene::new();
    let anchor_id = element_id("ac_input", 0);

    s.input.request_focus(false);
    s.open = true;
    pump(&mut app, &mut s, 3, draw_autocomplete_scene);
    verify_row_clicks_before_blur(&mut app, &mut s);

    // Clicking inside the anchor TextInput keeps the popup open (anchor_rect U popup_rect).
    let input_pos = center(s.input_elem);
    click_two_frame(&mut app, &mut s, input_pos, draw_autocomplete_scene);
    s.assert_focused_open();

    // Clicking outside both the anchor and popup reports dismissal and blurs the input.
    let outside = Vec2::new(360.0, 260.0);
    push_move(&app, outside);
    push_btn(&app, outside, true);
    run_frame(&mut app, &mut s, draw_autocomplete_scene);
    s.popup
        .assert_dismissed_scope(anchor_id, ElementId::INVALID);
    assert!(s.blurred);
    s.open = false;

    push_btn(&app, outside, false);
    run_frame(&mut app, &mut s, draw_autocomplete_scene);
    assert!(!s.popup.was_closed);
    assert_eq!(s.popup.closed_scope, ElementId::INVALID);

    // Opening-frame press does not immediately close; subsequent Escape dismisses with anchor_id.
    s.open = true;
    push_btn(&app, outside, true);
    run_frame(&mut app, &mut s, draw_autocomplete_scene);
    assert!(!s.popup.was_closed);
    push_btn(&app, outside, false);
    run_frame(&mut app, &mut s, draw_autocomplete_scene);

    push_key(&app, Key::Escape, true);
    run_frame(&mut app, &mut s, draw_autocomplete_scene);
    s.popup
        .assert_dismissed_scope(anchor_id, ElementId::INVALID);
}

struct NestedScene {
    input: TextInput,
    outer_open: bool,
    ac_open: bool,
    sibling_mode: bool,
    input_focused: bool,
    outer_btn_sig: Option<Signal>,
    ac_overhang_sig: Option<Signal>,
    ac_overhang_elem: ElementState,
    blurred: bool,
    popup: PopupTrace,
}

impl NestedScene {
    fn new(sibling_mode: bool) -> Self {
        Self {
            input: TextInput::new(),
            outer_open: true,
            ac_open: true,
            sibling_mode,
            input_focused: false,
            outer_btn_sig: None,
            ac_overhang_sig: None,
            ac_overhang_elem: ElementState::default(),
            blurred: false,
            popup: PopupTrace::new(),
        }
    }

    fn should_draw_sibling_ac(&self) -> bool {
        self.outer_open && self.ac_open && self.sibling_mode
    }
}

fn draw_nested_ac(s: &mut NestedScene) {
    let _ac = Popup::begin("goto_input", passive_overlay_config(true));
    col! { "goto_ac_panel", width: fit!(), height: fit!(), color: [55, 55, 65] {
        let _ = Button::new("ac_top", WidgetConfig::default());
        col! { "goto_ac_spacer", width: fixed!(140.0), height: fixed!(40.0) {} }
        s.ac_overhang_sig = Some(Button::new("ac_pick", WidgetConfig::default()));
        s.ac_overhang_elem = element_state("ac_pick");
    }}
}

fn draw_nested_dialog(s: &mut NestedScene) {
    let _dialog = Popup::begin(
        "goto_dialog",
        point_dialog_config(Vec2::new(20.0, 20.0), 100),
    );
    col! { "goto_dialog_card", width: fixed!(260.0), height: fixed!(90.0), color: [35, 35, 40] {
        s.input_focused = s
            .input
            .show(
                "goto_input",
                TextInputConfig {
                    min_width: 180.0,
                    retain_focus_on_nav: true,
                    ..Default::default()
                },
            )
            .focused;
        s.blurred = s.input.blurred();
        s.outer_btn_sig = Some(Button::new("outer_dialog_btn", WidgetConfig::default()));

        if s.ac_open && !s.sibling_mode {
            draw_nested_ac(s);
        }
    }}
}

fn draw_nested_scene(s: &mut NestedScene) {
    s.popup.poll_closed();
    if s.popup.closed("goto_dialog") {
        s.outer_open = false;
    }
    s.ac_overhang_sig = None;
    s.outer_btn_sig = None;

    if s.outer_open {
        draw_nested_dialog(s);
    }
    if s.should_draw_sibling_ac() {
        draw_nested_ac(s);
    }
    s.popup.poll_active();
}

fn verify_nested_escape_layers(
    app: &mut Application,
    s: &mut NestedScene,
    input_scope: ElementId,
    dialog_scope: ElementId,
) {
    s.ac_open = true;
    pump(app, s, 2, draw_nested_scene);

    push_key(app, Key::Escape, true);
    run_frame(app, s, draw_nested_scene);
    s.popup.assert_dismissed_scope(input_scope, dialog_scope);
    s.ac_open = false;
    push_key(app, Key::Escape, false);
    run_frame(app, s, draw_nested_scene);

    push_key(app, Key::Escape, true);
    run_frame(app, s, draw_nested_scene);
    s.popup
        .assert_dismissed_scope(dialog_scope, ElementId::INVALID);
}

fn verify_nested_popup_coexistence(sibling_mode: bool) {
    let mut app = Application::embedded(EmbeddedSettings::new(400, 300)).expect("embedded flowi");
    let mut s = NestedScene::new(sibling_mode);
    let dialog_scope = element_id("goto_dialog", 0);
    let input_scope = element_id("goto_input", 0);

    pump(&mut app, &mut s, 3, draw_nested_scene);
    assert_eq!(s.popup.active_scope, dialog_scope);
    assert!(s.input_focused);

    push_text(&app, "sym");
    run_frame(&mut app, &mut s, draw_nested_scene);
    assert_eq!(s.input.text(), "sym");

    // Clicking the overhanging suggestion row (below outer dialog bounds) delivers the click without
    // blurring the input, dismissing autocomplete, closing the outer dialog, or falling through.
    let overhang_pos = center(s.ac_overhang_elem);
    assert!(overhang_pos.y > 110.0);
    click_two_frame(&mut app, &mut s, overhang_pos, draw_nested_scene);
    assert!(s.ac_overhang_sig.is_some_and(|sig| sig.clicked));
    assert!(!s.outer_btn_sig.is_some_and(|sig| sig.clicked));
    assert_eq!(s.popup.active_scope, dialog_scope);
    assert!(s.input_focused && !s.blurred && !s.popup.was_closed);

    // Clicking inside the outer dialog outside anchor+autocomplete dismisses ONLY autocomplete.
    let dialog_only = Vec2::new(255.0, 80.0);
    push_move(&app, dialog_only);
    push_btn(&app, dialog_only, true);
    run_frame(&mut app, &mut s, draw_nested_scene);
    s.popup.assert_dismissed_scope(input_scope, dialog_scope);
    s.ac_open = false;
    push_btn(&app, dialog_only, false);
    run_frame(&mut app, &mut s, draw_nested_scene);

    verify_nested_escape_layers(&mut app, &mut s, input_scope, dialog_scope);
}

#[test]
fn nested_non_focus_overlay_coexists_above_interactive_popup_dialog() {
    let _guard = lock_app();
    verify_nested_popup_coexistence(false);
    verify_nested_popup_coexistence(true);
}

struct FlipCase {
    phys_w: u32,
    phys_h: u32,
    scale: f32,
    top_spacer: f32,
    popup_height: f32,
}

fn measure_anchored_flip(case: FlipCase) -> (ElementState, ElementState) {
    let mut app = Application::embedded(
        EmbeddedSettings::new(case.phys_w, case.phys_h).with_scale(case.scale, case.scale, 1.0),
    )
    .expect("embedded flowi");

    let mut anchor_elem = ElementState::default();
    let mut popup_elem = ElementState::default();

    for _ in 0..3 {
        app.begin_frame(1.0 / 60.0);
        col! { width: grow!(), height: grow!() {
            col! { "flip_spacer", width: fixed!(100.0), height: fixed!(case.top_spacer) {} }
            let _ = Button::new("flip_anchor", WidgetConfig::default());
            anchor_elem = element_state("flip_anchor");
        }}

        {
            let _p = Popup::begin("flip_anchor", passive_overlay_config(false));
            let _ = Item::behavior("flip_card", ItemFlags::CLICKABLE);
            col! { "flip_card", width: fixed!(160.0), height: fixed!(case.popup_height), color: [60, 60, 65] {} }
            popup_elem = element_state("flip_card");
        }
        app.end_frame();
    }

    (anchor_elem, popup_elem)
}

#[test]
fn element_anchored_popup_flips_upward_on_bottom_overflow_at_1x_and_2x() {
    let _guard = lock_app();

    for (phys_w, phys_h, scale) in [(400, 300, 1.0_f32), (800, 600, 2.0_f32)] {
        let (anchor, popup) = measure_anchored_flip(FlipCase {
            phys_w,
            phys_h,
            scale,
            top_spacer: 20.0,
            popup_height: 80.0,
        });
        assert!(anchor.found && popup.found);
        assert!((popup.pos.y - (anchor.pos.y + anchor.size.y + OVERLAY_OFFSET_Y)).abs() < 1.5);

        let (anchor, popup) = measure_anchored_flip(FlipCase {
            phys_w,
            phys_h,
            scale,
            top_spacer: 240.0,
            popup_height: 80.0,
        });
        assert!(anchor.found && popup.found);
        assert!((popup.pos.y + popup.size.y - (anchor.pos.y - OVERLAY_OFFSET_Y)).abs() < 1.5);
        assert!(popup.pos.y >= 0.0);

        let (anchor, popup) = measure_anchored_flip(FlipCase {
            phys_w,
            phys_h,
            scale,
            top_spacer: 100.0,
            popup_height: 220.0,
        });
        assert!(anchor.found && popup.found);
        assert!((popup.pos.y - (anchor.pos.y + anchor.size.y + OVERLAY_OFFSET_Y)).abs() < 1.5);
    }
}

struct SameFrameCaptureScene {
    bg_sig: Option<Signal>,
    bg_wheel_query: Vec2,
    pop_sig: Option<Signal>,
    pop_wheel_query: Vec2,
    bg_elem: ElementState,
    pop_elem: ElementState,
}

impl SameFrameCaptureScene {
    fn new() -> Self {
        Self {
            bg_sig: None,
            bg_wheel_query: Vec2::ZERO,
            pop_sig: None,
            pop_wheel_query: Vec2::ZERO,
            bg_elem: ElementState::default(),
            pop_elem: ElementState::default(),
        }
    }
}

fn draw_same_frame_capture(s: &mut SameFrameCaptureScene) {
    let flags = ItemFlags::CLICKABLE | ItemFlags::RIGHT_CLICK | ItemFlags::SCROLL_TARGET;
    col! { width: grow!(), height: grow!(), gap: 4 {
        col! { "sf_anchor", width: fixed!(160.0), height: fixed!(24.0) {} }
        s.bg_sig = Some(Item::behavior("sf_bg_target", flags));
        s.bg_wheel_query = UiInput::mouse_wheel_delta("sf_bg_target");
        col! { "sf_bg_target", width: fixed!(340.0), height: fixed!(120.0), color: [30, 30, 35] {} }
        s.bg_elem = element_state("sf_bg_target");
    }}

    let _p = Popup::begin("sf_anchor", passive_overlay_config(false));
    s.pop_sig = Some(Item::behavior("sf_pop_target", flags));
    s.pop_wheel_query = UiInput::mouse_wheel_delta("sf_pop_target");
    col! { "sf_pop_target", width: fixed!(160.0), height: fixed!(80.0), color: [55, 55, 65] {} }
    s.pop_elem = element_state("sf_pop_target");
}

#[test]
fn same_frame_move_onto_overlay_blocks_scroll_target_wheel_and_right_click() {
    let _guard = lock_app();
    let mut app = Application::embedded(EmbeddedSettings::new(400, 300)).expect("embedded flowi");
    let mut s = SameFrameCaptureScene::new();

    pump(&mut app, &mut s, 2, draw_same_frame_capture);
    let exposed_bg = Vec2::new(s.bg_elem.pos.x + 280.0, s.bg_elem.pos.y + 40.0);
    let covered_pop = center(s.pop_elem);
    assert!(contains(s.bg_elem, covered_pop));

    // Settle hover on the exposed right side of the background Scroll Target.
    push_move(&app, exposed_bg);
    pump(&mut app, &mut s, 3, draw_same_frame_capture);
    assert!(s.bg_sig.is_some_and(|sig| sig.hovered));

    // Move onto the capturing overlay and wheel + right-click in the same frame.
    push_move(&app, covered_pop);
    push_wheel(&app, Vec2::new(0.0, -3.0));
    push_btn_kind(&app, MouseButton::Right, covered_pop, true);
    run_frame(&mut app, &mut s, draw_same_frame_capture);

    let bg = s.bg_sig.expect("bg_sig");
    let pop = s.pop_sig.expect("pop_sig");
    assert_eq!(bg.wheel_delta.y, 0.0);
    assert_eq!(s.bg_wheel_query.y, 0.0);
    assert!(!bg.right_clicked);
    assert!((pop.wheel_delta.y - -3.0).abs() < 1e-3);
    assert!((s.pop_wheel_query.y - -3.0).abs() < 1e-3);
    assert!(pop.right_clicked);
}

struct CoveredOverlayScene {
    top_open: bool,
    top_btn_sig: Option<Signal>,
    top_btn_elem: ElementState,
    popup: PopupTrace,
}

impl CoveredOverlayScene {
    fn new() -> Self {
        Self {
            top_open: false,
            top_btn_sig: None,
            top_btn_elem: ElementState::default(),
            popup: PopupTrace::new(),
        }
    }
}

fn draw_covered_overlay_scene(s: &mut CoveredOverlayScene) {
    s.popup.poll_closed();
    if s.popup.closed("top_dialog") {
        s.top_open = false;
    }
    s.top_btn_sig = None;

    col! { width: grow!(), height: grow!() {
        col! { "base_anchor", width: fixed!(120.0), height: fixed!(24.0) {} }
    }}

    {
        let _base = Popup::begin("base_anchor", passive_overlay_config(true));
        col! { "base_panel", width: fixed!(120.0), height: fixed!(40.0), color: [40, 40, 45] {} }
    }

    if s.top_open {
        let _top = Popup::begin(
            "top_dialog",
            point_dialog_config(Vec2::new(180.0, 80.0), 300),
        );
        col! { "top_card", width: fixed!(160.0), height: fixed!(90.0), color: [60, 60, 70] {
            s.top_btn_sig = Some(Button::new("top_ok", WidgetConfig::default()));
            s.top_btn_elem = element_state("top_ok");
        }}
    }

    s.popup.poll_active();
}

#[test]
fn covered_base_overlay_does_not_steal_clicks_or_escape_from_top_popup() {
    let _guard = lock_app();
    let mut app = Application::embedded(EmbeddedSettings::new(400, 300)).expect("embedded flowi");
    let mut s = CoveredOverlayScene::new();
    let top_scope = element_id("top_dialog", 0);

    // Open base passive overlay first, then open an interactive popup above it.
    pump(&mut app, &mut s, 2, draw_covered_overlay_scene);
    s.top_open = true;
    pump(&mut app, &mut s, 2, draw_covered_overlay_scene);
    assert_eq!(s.popup.active_scope, top_scope);

    // First click on the top popup's button lands without the covered base overlay swallowing it.
    let btn_pos = center(s.top_btn_elem);
    click_two_frame(&mut app, &mut s, btn_pos, draw_covered_overlay_scene);
    assert!(s.top_btn_sig.is_some_and(|sig| sig.clicked));
    assert!(!s.popup.was_closed);
    assert_eq!(s.popup.active_scope, top_scope);

    // Escape closes the top interactive popup rather than the covered base overlay.
    push_key(&app, Key::Escape, true);
    run_frame(&mut app, &mut s, draw_covered_overlay_scene);
    s.popup
        .assert_dismissed_scope(top_scope, ElementId::INVALID);
}

struct UnwindScene {
    input: TextInput,
    dialog_open: bool,
    input_focused: bool,
    popup: PopupTrace,
}

impl UnwindScene {
    fn new() -> Self {
        Self {
            input: TextInput::new(),
            dialog_open: true,
            input_focused: false,
            popup: PopupTrace::new(),
        }
    }
}

fn draw_unwind_scene(s: &mut UnwindScene) {
    s.popup.poll_closed();
    if s.popup.closed("uw_dialog") {
        s.dialog_open = false;
    }

    if s.dialog_open {
        let _dialog = Popup::begin("uw_dialog", point_dialog_config(Vec2::new(20.0, 20.0), 100));
        col! { "uw_card", width: fixed!(240.0), height: fixed!(120.0), color: [35, 35, 40] {
            s.input_focused = s
                .input
                .show(
                    "uw_input",
                    TextInputConfig {
                        min_width: 160.0,
                        ..Default::default()
                    },
                )
                .focused;
            let cp = Layout::checkpoint();
            let _unwound = Popup::begin("uw_input", passive_overlay_config(true));
            col! { "uw_overlay", width: fixed!(140.0), height: fixed!(60.0), color: [60, 60, 65] {} }
            Layout::unwind_to(cp);
        }}
    }
    s.popup.poll_active();
}

#[test]
fn unwinding_passive_popup_preserves_outer_scope_and_drops_overlay() {
    let _guard = lock_app();
    let mut app = Application::embedded(EmbeddedSettings::new(400, 300)).expect("embedded flowi");
    let mut s = UnwindScene::new();
    let dialog_scope = element_id("uw_dialog", 0);

    pump(&mut app, &mut s, 3, draw_unwind_scene);
    assert_eq!(s.popup.active_scope, dialog_scope);
    assert!(s.input_focused);

    // Clicking inside the outer dialog outside `uw_input` must not dismiss an unwound overlay.
    let dialog_pad = Vec2::new(220.0, 110.0);
    push_move(&app, dialog_pad);
    push_btn(&app, dialog_pad, true);
    run_frame(&mut app, &mut s, draw_unwind_scene);
    assert!(!s.popup.was_closed);
    assert_eq!(s.popup.active_scope, dialog_scope);
    push_btn(&app, dialog_pad, false);
    run_frame(&mut app, &mut s, draw_unwind_scene);

    // Escape closes the outer dialog directly instead of reporting the unwound overlay.
    push_key(&app, Key::Escape, true);
    run_frame(&mut app, &mut s, draw_unwind_scene);
    s.popup
        .assert_dismissed_scope(dialog_scope, ElementId::INVALID);
}
