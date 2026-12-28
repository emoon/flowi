//! Headless integration tests for autocomplete support on `TextInput`:
//! `cursor_byte_offset`, `selection_byte_range`, `set_text_with_cursor`,
//! `TextInputConfig::retain_focus_on_nav`, and single-frame `blurred` (including
//! anchored floating overlay click deferral and omitting the field on the next frame).

use flowi::{
    col, element_id, element_state, fixed, floating, grow, Application, Button, ElementState,
    FloatingAttachPoint, FloatingAttachTo, FloatingPointerCapture, Key, MouseButton, Signal,
    TextInput, TextInputConfig, TextInputSelection, UiInput, WidgetConfig,
};
use std::sync::Mutex;

mod common;

static APP_LOCK: Mutex<()> = Mutex::new(());

const INPUT_LABEL: &str = "ac_rs_input";
const ABOVE_LABEL: &str = "ac_rs_above";
const BELOW_LABEL: &str = "ac_rs_below";
const OVERLAY_BTN_LABEL: &str = "ac_rs_suggestion";

const NAV_KEYS: [Key; 5] = [Key::Tab, Key::Up, Key::Down, Key::Page_Up, Key::Page_Down];

struct Probe {
    input: TextInput,
    above: TextInput,
    below: TextInput,
    show_input: bool,
    show_siblings: bool,
    attach_overlay: bool,
    retain_focus_on_nav: bool,
    signal: Option<Signal>,
    above_signal: Option<Signal>,
    below_signal: Option<Signal>,
    overlay_btn_signal: Option<Signal>,
    input_elem: ElementState,
    overlay_btn_elem: ElementState,
    blurred_in_frame: bool,
    nav_pressed: [bool; 5],
}

impl Probe {
    fn new() -> Self {
        Self {
            input: TextInput::new(),
            above: TextInput::new(),
            below: TextInput::new(),
            show_input: true,
            show_siblings: false,
            attach_overlay: false,
            retain_focus_on_nav: false,
            signal: None,
            above_signal: None,
            below_signal: None,
            overlay_btn_signal: None,
            input_elem: ElementState::default(),
            overlay_btn_elem: ElementState::default(),
            blurred_in_frame: false,
            nav_pressed: [false; 5],
        }
    }

    fn sig(&self) -> Signal {
        self.signal.expect("input should have been shown")
    }
}

fn frame(p: &mut Probe) {
    col! { width: grow!(), height: grow!(), gap: 12 {
        if p.show_siblings {
            p.above_signal = Some(p.above.show(ABOVE_LABEL, TextInputConfig::default()));
        }

        if p.show_input {
            p.signal = Some(p.input.show(
                INPUT_LABEL,
                TextInputConfig {
                    min_width: 240.0,
                    revert_on_cancel: true,
                    retain_focus_on_nav: p.retain_focus_on_nav,
                    ..Default::default()
                },
            ));
            p.input_elem = element_state(INPUT_LABEL);
        }

        p.blurred_in_frame = p.input.blurred();

        if p.attach_overlay && p.show_input {
            let parent = element_id(INPUT_LABEL, 0);
            floating! { "ac_rs_overlay",
                        width: fixed!(200.0),
                        height: fixed!(60.0),
                        attach: FloatingAttachTo::Element,
                        parent_id: parent,
                        element_attach: FloatingAttachPoint::LeftTop,
                        parent_attach: FloatingAttachPoint::LeftBottom,
                        pointer_capture: FloatingPointerCapture::Capture,
                        z_index: 20 {
                p.overlay_btn_signal = Some(Button::new(OVERLAY_BTN_LABEL, WidgetConfig::default()));
                p.overlay_btn_elem = element_state(OVERLAY_BTN_LABEL);
            }}
        }

        if p.show_siblings {
            p.below_signal = Some(p.below.show(BELOW_LABEL, TextInputConfig::default()));
        }
    }}

    for (i, key) in NAV_KEYS.iter().enumerate() {
        p.nav_pressed[i] = UiInput::key_pressed(*key);
    }
}

fn focus(app: &mut Application, probe: &mut Probe) {
    probe.input.request_focus(false);
    common::tick_n(app, probe, frame, 3, "focus");
    assert!(probe.sig().focused, "input should hold focus");
}

fn tap_key(app: &mut Application, probe: &mut Probe, key: Key) {
    app.inject_key(key, true);
    assert!(app.tick(probe, frame), "key press tick");
    app.inject_key(key, false);
    assert!(app.tick(probe, frame), "key release tick");
}

fn assert_focused_no_blur(probe: &Probe, context: &str) {
    assert!(probe.sig().focused, "{context}: input must hold focus");
    assert!(!probe.blurred_in_frame, "{context}: input must not blur");
}

fn assert_siblings_unfocused(probe: &Probe) {
    assert!(probe.sig().focused, "input must keep focus");
    assert!(!probe.above_signal.unwrap().focused);
    assert!(!probe.below_signal.unwrap().focused);
}

fn assert_blurred_now(probe: &Probe) {
    assert!(!probe.sig().focused, "input must lose focus on blur");
    assert!(probe.blurred_in_frame && probe.input.blurred());
}

#[test]
fn caret_selection_and_set_text_with_cursor_preserve_utf8_focus_and_snapshot() {
    let _guard = APP_LOCK.lock().unwrap_or_else(|e| e.into_inner());
    let mut app = Application::new(400, 240, true);
    let mut probe = Probe::new();

    probe.input.set_text("orig");
    focus(&mut app, &mut probe);
    assert_eq!(probe.input.cursor_byte_offset(), 4);

    // Replace with multi-byte UTF-8 and splice cursor into the middle of 'é' (byte 2 -> byte 1).
    probe.input.set_text_with_cursor("aé+1", 2);
    let sel: TextInputSelection = probe.input.selection_byte_range();
    assert_eq!(probe.input.text(), "aé+1");
    assert_eq!(probe.input.cursor_byte_offset(), 1);
    assert_eq!((sel.start, sel.end), (1, 1));

    // Out-of-range byte offset clamps to text length.
    probe.input.set_text_with_cursor("aé+1", 999);
    assert_eq!(probe.input.cursor_byte_offset(), "aé+1".len() as u32);

    // Move left across '1', '+', and 2-byte 'é', then Shift+Right to select 'é' (bytes 1..3).
    tap_key(&mut app, &mut probe, Key::Left);
    assert_eq!(probe.input.cursor_byte_offset(), 4);
    tap_key(&mut app, &mut probe, Key::Left);
    assert_eq!(probe.input.cursor_byte_offset(), 3);
    tap_key(&mut app, &mut probe, Key::Left);
    assert_eq!(probe.input.cursor_byte_offset(), 1);

    app.inject_key(Key::Left_Shift, true);
    tap_key(&mut app, &mut probe, Key::Right);
    app.inject_key(Key::Left_Shift, false);
    assert!(app.tick(&mut probe, frame), "shift release tick");
    let sel = probe.input.selection_byte_range();
    assert_eq!((sel.start, sel.end), (1, 3));

    // Home and End move across the full buffer.
    tap_key(&mut app, &mut probe, Key::Home);
    assert_eq!(probe.input.cursor_byte_offset(), 0);
    tap_key(&mut app, &mut probe, Key::End);
    assert_eq!(probe.input.cursor_byte_offset(), 5);

    // Mouse click near the left edge of the input moves the caret back to byte 0.
    assert!(probe.input_elem.found);
    let click_x = (probe.input_elem.pos.x + 2.0) as i32;
    let click_y = common::center(probe.input_elem).1;
    common::click_at(&mut app, &mut probe, frame, click_x, click_y);
    assert_eq!(probe.input.cursor_byte_offset(), 0);

    // Programmatic token splice keeps focus and preserves the Escape revert snapshot ("orig").
    probe.input.set_text_with_cursor("s_chunky_buf + 0x40", 12);
    assert!(app.tick(&mut probe, frame), "post-splice tick");
    assert_focused_no_blur(&probe, "post-splice");
    assert_eq!(probe.input.cursor_byte_offset(), 12);

    app.inject_key(Key::Escape, true);
    assert!(app.tick(&mut probe, frame), "escape press");
    assert!(probe.sig().cancelled);
    assert_blurred_now(&probe);
    assert_eq!(probe.input.text(), "orig");

    // Hiding the field on the following frame must still clear blurred().
    probe.show_input = false;
    app.inject_key(Key::Escape, false);
    assert!(app.tick(&mut probe, frame), "omitted-field tick");
    assert!(!probe.blurred_in_frame && !probe.input.blurred());
}

#[test]
fn retain_focus_on_nav_and_overlay_blur_deferral() {
    let _guard = APP_LOCK.lock().unwrap_or_else(|e| e.into_inner());
    let mut app = Application::new(400, 320, true);
    let mut probe = Probe::new();
    probe.show_siblings = true;
    probe.attach_overlay = true;
    probe.retain_focus_on_nav = true;

    focus(&mut app, &mut probe);

    for (i, key) in NAV_KEYS.iter().enumerate() {
        app.inject_key(*key, true);
        assert!(app.tick(&mut probe, frame), "nav press");
        assert_focused_no_blur(&probe, "nav press");
        assert!(
            probe.nav_pressed[i],
            "UiInput::key_pressed({key:?}) must remain readable"
        );

        app.inject_key(*key, false);
        assert!(app.tick(&mut probe, frame), "nav release");
        assert_siblings_unfocused(&probe);
    }

    // Shift+Tab also keeps focus on the input.
    app.inject_key(Key::Left_Shift, true);
    app.inject_key(Key::Tab, true);
    assert!(app.tick(&mut probe, frame), "shift-tab press");
    assert_focused_no_blur(&probe, "shift-tab");
    assert!(probe.nav_pressed[0]);
    app.inject_key(Key::Tab, false);
    app.inject_key(Key::Left_Shift, false);
    assert!(app.tick(&mut probe, frame), "shift-tab release");
    assert_siblings_unfocused(&probe);

    // Clicking inside the attached Floating overlay does not blur and delivers the click to the button.
    assert!(probe.overlay_btn_elem.found);
    let (ox, oy) = common::center(probe.overlay_btn_elem);
    app.inject_mouse_move(ox, oy);
    common::tick_n(&mut app, &mut probe, frame, 2, "hover overlay");
    app.inject_mouse_button(MouseButton::Left, true);
    assert!(app.tick(&mut probe, frame), "overlay press");
    assert_focused_no_blur(&probe, "overlay press");
    app.inject_mouse_button(MouseButton::Left, false);
    assert!(app.tick(&mut probe, frame), "overlay release");
    assert_focused_no_blur(&probe, "overlay release");
    assert!(probe.overlay_btn_signal.unwrap().clicked);

    // Clicking outside both input and overlay blurs for exactly one frame.
    app.inject_mouse_move(380, 300);
    assert!(app.tick(&mut probe, frame), "move outside");
    app.inject_mouse_button(MouseButton::Left, true);
    assert!(app.tick(&mut probe, frame), "outside press");
    assert_blurred_now(&probe);

    // Omitting the field on the next frame clears blurred() cleanly.
    probe.show_input = false;
    app.inject_mouse_button(MouseButton::Left, false);
    assert!(app.tick(&mut probe, frame), "outside release omitted");
    assert!(!probe.blurred_in_frame && !probe.input.blurred());
}

#[test]
fn tab_without_retain_focus_blurs_immediately_for_one_frame() {
    let _guard = APP_LOCK.lock().unwrap_or_else(|e| e.into_inner());
    let mut app = Application::new(400, 320, true);
    let mut probe = Probe::new();
    probe.show_siblings = true;
    probe.retain_focus_on_nav = false;

    probe.input.set_text("init");
    focus(&mut app, &mut probe);

    app.inject_key(Key::Tab, true);
    assert!(app.tick(&mut probe, frame), "tab press");
    app.inject_key(Key::Tab, false);
    app.inject_key(Key::Backspace, true);
    assert!(app.tick(&mut probe, frame), "post-tab tick");
    assert_blurred_now(&probe);
    assert_eq!(probe.input.text(), "init");

    app.inject_key(Key::Backspace, false);
    assert!(app.tick(&mut probe, frame), "settled sibling tick");
    assert!(!probe.blurred_in_frame && !probe.input.blurred());
    assert!(probe.below_signal.unwrap().focused);
}

#[test]
#[should_panic(expected = "TextInput::blurred")]
fn blurred_panics_after_application_teardown() {
    let _guard = APP_LOCK.lock().unwrap_or_else(|e| e.into_inner());
    let mut probe = Probe::new();
    {
        let mut app = Application::new(400, 240, true);
        focus(&mut app, &mut probe);
        app.inject_key(Key::Escape, true);
        assert!(app.tick(&mut probe, frame), "escape press");
        assert!(probe.input.blurred());
    }
    let _ = probe.input.blurred();
}
