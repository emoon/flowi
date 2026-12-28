//! `UiInput::typed_text` exposes the composed UTF-8 text received on the current frame and clears automatically
//! on the next frame. Like the key queries, it is global and stays readable alongside `UiInput::text_input_active`.

use flowi::{
    col, grow, set_focus, Application, EmbeddedSettings, InputEvent, SafeTextInputEvent, TextInput,
    TextInputConfig, UiInput,
};

const FIELD_LABEL: &str = "typed_text_field";

struct Probe {
    input: TextInput,
    show_focused_input: bool,
    typed: String,
    text_input_active: bool,
}

impl Probe {
    fn new() -> Self {
        Self {
            input: TextInput::new(),
            show_focused_input: false,
            typed: String::new(),
            text_input_active: false,
        }
    }
}

fn tick(app: &mut Application, probe: &mut Probe) {
    app.begin_frame(1.0 / 60.0);
    probe.typed = UiInput::typed_text();
    probe.text_input_active = UiInput::text_input_active();
    if probe.show_focused_input {
        set_focus(FIELD_LABEL);
        col! { width: grow!(), height: grow!() {
            let _ = probe.input.show(FIELD_LABEL, TextInputConfig::default());
        }}
    }
    app.end_frame();
}

fn push_text(app: &Application, text: &str) {
    app.push_input(InputEvent::TextInput(SafeTextInputEvent {
        text,
        timestamp: 0,
    }));
}

#[test]
fn headless_typed_text() {
    let mut app =
        Application::embedded(EmbeddedSettings::new(320, 120)).expect("embedded flowi app");
    let mut probe = Probe::new();

    // Idle frames report empty text and no active text input.
    tick(&mut app, &mut probe);
    tick(&mut app, &mut probe);
    assert_eq!(probe.typed, "");
    assert!(!probe.text_input_active);

    // Single ASCII character appears on the pushed frame and clears on the next frame.
    push_text(&app, "a");
    tick(&mut app, &mut probe);
    assert_eq!(probe.typed, "a");
    assert!(!probe.text_input_active);

    tick(&mut app, &mut probe);
    assert_eq!(probe.typed, "");

    // Multi-character UTF-8 text is preserved intact and clears on the next frame.
    let utf8 = "héllo €𝄞";
    push_text(&app, utf8);
    tick(&mut app, &mut probe);
    assert_eq!(probe.typed, utf8);

    tick(&mut app, &mut probe);
    assert_eq!(probe.typed, "");

    // Multiple events pushed before one frame arrive concatenated in delivery order.
    push_text(&app, "ab");
    push_text(&app, "cd");
    tick(&mut app, &mut probe);
    assert_eq!(probe.typed, "abcd");

    tick(&mut app, &mut probe);
    assert_eq!(probe.typed, "");

    // While a TextInput holds focus, text_input_active() is true while typed_text() still reports the frame's text.
    probe.show_focused_input = true;
    for _ in 0..4 {
        tick(&mut app, &mut probe);
    }
    assert!(probe.text_input_active);

    push_text(&app, "z");
    tick(&mut app, &mut probe);
    assert!(probe.text_input_active);
    assert_eq!(probe.typed, "z");
    assert_eq!(probe.input.text(), "z");

    tick(&mut app, &mut probe);
    assert!(probe.text_input_active);
    assert_eq!(probe.typed, "");
}
