//! Text, font, and text-scale queries across the default font, a proportional TTF, and a failed load.

use flowi::{Application, Font, FontId, Text, TextStyle, UiInput};

/// Metrics within this many px of the expected cell math count as a match.
const TOLERANCE: f32 = 0.5;
const ROBOTO_PATH: &str = concat!(
    env!("CARGO_MANIFEST_DIR"),
    "/../../examples/data/Roboto-Regular.ttf"
);

fn assert_no_app_guards() {
    assert!(
        (UiInput::get_text_scale() - 1.0).abs() < 1e-4,
        "text scale without a live Application should fall back to 1.0"
    );
    assert!(
        std::panic::catch_unwind(|| Font::get_size(FontId(0))).is_err(),
        "Font::get_size must panic without a live Application"
    );
    assert!(
        std::panic::catch_unwind(|| Font::is_fixed_pitch(FontId(0))).is_err(),
        "Font::is_fixed_pitch must panic without a live Application"
    );
}

fn assert_default_font_cells() {
    assert!(
        (UiInput::get_text_scale() - 1.0).abs() < 1e-4,
        "default text scale should be 1.0, got {}",
        UiInput::get_text_scale()
    );

    let m = Text::measure(
        String::from("AB"), // owned temporary
        TextStyle {
            font_id: 0,
            font_size: 0.0,
            letter_spacing: 2.0,
            tab_width: 0.0,
        },
    );
    assert!(
        (m.width - 34.0).abs() < TOLERANCE,
        "two 16px cells plus one spacing gap (n-1), got {}",
        m.width
    );
    assert!(
        (m.height - 16.0).abs() < TOLERANCE,
        "line height is the cell height, got {}",
        m.height
    );

    let fm = Font::metrics(FontId(0), 0.0);
    assert!(
        (fm.line_height - 16.0).abs() < TOLERANCE,
        "font id 0 resolves to the active font at its default size, got {}",
        fm.line_height
    );
    assert_eq!(Font::get_size(FontId(0)), 16);
    assert!(Font::is_fixed_pitch(FontId(0)));
    assert_eq!(Font::get_size(FontId(9999)), 0);
    assert!(!Font::is_fixed_pitch(FontId(9999)));
}

fn assert_loaded_and_missing_fonts(prop: FontId, builtin: FontId, missing: FontId) {
    assert_eq!(Font::get_size(prop), 20);
    assert!(!Font::is_fixed_pitch(prop));
    assert_eq!(Font::get_size(builtin), 24);
    assert!(Font::is_fixed_pitch(builtin));

    Font::set(prop);
    assert_eq!(Font::get_size(FontId(0)), 20);
    assert!(!Font::is_fixed_pitch(FontId(0)));

    Font::set(builtin);
    assert_eq!(Font::get_size(FontId(0)), 24);
    assert!(Font::is_fixed_pitch(FontId(0)));

    assert_ne!(missing, FontId(0));
    assert_eq!(Font::get_size(missing), 0);
    assert!(!Font::is_fixed_pitch(missing));
}

/// The built-in 8x8 default font (scale 2 → 16px cells) gives cell math: n cells wide plus n−1
/// letter-spacing gaps, cell-height line metrics, and font_id/size zeroes falling back to the active
/// font at its default size.
#[test]
fn text_measure_reports_default_font_cells() {
    assert_no_app_guards();

    let mut app = Application::new(64, 32, true);
    let mut state = ();
    assert!(
        app.tick(&mut state, |_: &mut ()| assert_default_font_cells()),
        "first tick should keep running"
    );

    let prop = Font::load(ROBOTO_PATH, 20);
    let builtin = Font::load_default(24);
    let missing = Font::load("/nonexistent_flowi_test_font.ttf", 30);
    assert!(!Font::ensure_loaded());

    assert!(
        app.tick(&mut state, |_: &mut ()| {
            assert_loaded_and_missing_fonts(prop, builtin, missing);
        }),
        "second tick should keep running"
    );
}
