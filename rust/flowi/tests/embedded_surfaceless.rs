//! A zero render size opens no surface and no UI context, so there is no frame to prime.

#![forbid(unsafe_code)]

mod common;

use flowi::{
    Application, BackgroundMode, Dock, EmbeddedSettings, Font, FontId, InputEvent, Key, KeyEvent,
    KeyEventType, KeyModifier, SafeTextInputEvent, UiInput,
};

fn assert_surfaceless_guards(app: &mut Application) {
    assert!(
        common::panics("surfaceless", || app.begin_frame(1.0 / 60.0)),
        "begin_frame must panic on a surfaceless embedded app"
    );
    assert!(
        common::panics("surfaceless", || app.end_frame()),
        "end_frame must panic on a surfaceless embedded app"
    );
    assert!(
        common::panics("surfaceless", || {
            app.push_input(InputEvent::Key(KeyEvent {
                r#type: KeyEventType::Down,
                key: Key::A,
                modifiers: KeyModifier::NONE,
                repeat: false,
                timestamp: 0,
            }))
        }),
        "push_input(Key) must panic on a surfaceless embedded app"
    );
    assert!(
        common::panics("surfaceless", || {
            app.push_input(InputEvent::TextInput(SafeTextInputEvent {
                text: "x",
                timestamp: 0,
            }))
        }),
        "push_input(TextInput) must panic on a surfaceless embedded app"
    );
    assert!(
        common::panics("requires", || Font::get_size(FontId(0))),
        "Font::get_size must panic when the embedded application has no UI context"
    );
    assert!(
        common::panics("requires", || Font::is_fixed_pitch(FontId(0))),
        "Font::is_fixed_pitch must panic when the embedded application has no UI context"
    );
    assert!(
        common::panics("requires", Dock::is_dragging),
        "Dock::is_dragging must panic when the embedded application has no UI context"
    );
    common::assert_safe_resource_calls_panic("requires");
    common::assert_mount_resource_calls_panic("requires", BackgroundMode::Tint);
}

#[test]
fn a_surfaceless_embedded_application_comes_up_and_reads_back_nothing() {
    let mut app = Application::embedded(EmbeddedSettings::new(0, 0))
        .expect("a surfaceless embedded application should come up");

    assert!(
        app.pixels().is_none(),
        "an application with no render surface has nothing to read back"
    );
    assert!(
        app.read_pixels().is_none(),
        "an application with no render surface has no pixel copy to take"
    );
    assert!(
        (UiInput::get_text_scale() - 1.0).abs() < 1e-4,
        "text scale without a UI context should fall back to 1.0"
    );
    assert_surfaceless_guards(&mut app);
    drop(app);

    // Dimensions > i32::MAX wrap negative when cast to i32, so C skips UI context creation too.
    let mut wrapped = Application::embedded(EmbeddedSettings::new(i32::MAX as u32 + 1, 1))
        .expect("a wrapped-dimension embedded application should come up surfaceless");
    assert_surfaceless_guards(&mut wrapped);
    drop(wrapped);
}
