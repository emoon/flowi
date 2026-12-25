//! A zero render size opens no surface and no UI context, so there is no frame to prime.

#![forbid(unsafe_code)]

use flowi::{Application, Dock, EmbeddedSettings, Font, FontId, UiInput};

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
    assert!(
        std::panic::catch_unwind(|| Font::get_size(FontId(0))).is_err(),
        "Font::get_size must panic when the embedded application has no UI context"
    );
    assert!(
        std::panic::catch_unwind(|| Font::is_fixed_pitch(FontId(0))).is_err(),
        "Font::is_fixed_pitch must panic when the embedded application has no UI context"
    );
    assert!(
        std::panic::catch_unwind(Dock::is_dragging).is_err(),
        "Dock::is_dragging must panic when the embedded application has no UI context"
    );
    drop(app);

    // Dimensions > i32::MAX wrap negative when cast to i32, so C skips UI context creation too.
    let wrapped = Application::embedded(EmbeddedSettings::new(i32::MAX as u32 + 1, 1))
        .expect("a wrapped-dimension embedded application should come up surfaceless");
    assert!(
        std::panic::catch_unwind(|| Font::get_size(FontId(0))).is_err(),
        "Font::get_size must panic when wrapped dimensions skip UI context creation"
    );
    assert!(
        std::panic::catch_unwind(|| Font::is_fixed_pitch(FontId(0))).is_err(),
        "Font::is_fixed_pitch must panic when wrapped dimensions skip UI context creation"
    );
    assert!(
        std::panic::catch_unwind(Dock::is_dragging).is_err(),
        "Dock::is_dragging must panic when wrapped dimensions skip UI context creation"
    );
    drop(wrapped);
}
