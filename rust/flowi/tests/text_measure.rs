//! Text, font, and text-scale queries across the default font, a proportional TTF, and a failed load.

use flowi::{Application, EmbeddedSettings, Font, FontId, Text, TextStyle, UiInput};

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
    assert!(
        (fm.advance - 16.0).abs() < TOLERANCE,
        "font id 0 resolves to the built-in cell advance, got {}",
        fm.advance
    );
    assert_eq!(Font::get_size(FontId(0)), 16);
    assert!(Font::is_fixed_pitch(FontId(0)));
    assert_eq!(Font::get_size(FontId(9999)), 0);
    assert!(!Font::is_fixed_pitch(FontId(9999)));
    let unknown_fm = Font::metrics(FontId(9999), 0.0);
    assert_eq!(
        (
            unknown_fm.ascent,
            unknown_fm.descent,
            unknown_fm.line_height,
            unknown_fm.advance
        ),
        (0.0, 0.0, 0.0, 0.0),
        "unknown font returns zeroed FontMetrics"
    );
}

fn assert_loaded_and_missing_fonts(prop: FontId, builtin: FontId, missing: FontId) {
    assert_eq!(Font::get_size(prop), 20);
    assert!(!Font::is_fixed_pitch(prop));
    let prop_fm = Font::metrics(prop, 0.0);
    assert!(prop_fm.line_height > 0.0);
    assert_eq!(
        prop_fm.advance, 0.0,
        "proportional font reports zero advance"
    );
    assert_eq!(Font::get_size(builtin), 24);
    assert!(Font::is_fixed_pitch(builtin));
    let builtin_fm = Font::metrics(builtin, 0.0);
    assert!((builtin_fm.line_height - 24.0).abs() < TOLERANCE);
    assert!((builtin_fm.advance - 24.0).abs() < TOLERANCE);

    Font::set(prop);
    assert_eq!(Font::get_size(FontId(0)), 20);
    assert!(!Font::is_fixed_pitch(FontId(0)));
    assert_eq!(Font::metrics(FontId(0), 0.0).advance, 0.0);

    Font::set(builtin);
    assert_eq!(Font::get_size(FontId(0)), 24);
    assert!(Font::is_fixed_pitch(FontId(0)));
    assert!((Font::metrics(FontId(0), 0.0).advance - 24.0).abs() < TOLERANCE);

    assert_ne!(missing, FontId(0));
    assert_eq!(Font::get_size(missing), 0);
    assert!(!Font::is_fixed_pitch(missing));
    let missing_fm = Font::metrics(missing, 0.0);
    assert_eq!(
        (
            missing_fm.ascent,
            missing_fm.descent,
            missing_fm.line_height,
            missing_fm.advance
        ),
        (0.0, 0.0, 0.0, 0.0),
        "failed font returns zeroed FontMetrics"
    );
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
    drop(app);
    assert_logical_scale_contract();
}

fn measure_scale_case(ui_scale: f32, text_scale: f32, pixel_aspect: f32) -> (f32, f32) {
    let settings = EmbeddedSettings::new(256, 128)
        .with_working_directory()
        .with_scale(ui_scale, text_scale, pixel_aspect);
    let mut app = Application::embedded(settings).expect("embedded flowi");

    let font = Font::load(ROBOTO_PATH, 20);
    assert!(Font::ensure_loaded());

    app.begin_frame(1.0 / 60.0);
    let style_plain = TextStyle {
        font_id: font.0,
        font_size: 12.5,
        letter_spacing: 0.0,
        tab_width: 0.0,
    };
    let style_spaced = TextStyle {
        letter_spacing: 2.0,
        ..style_plain
    };
    let text = "ABCD";
    let m_plain = Text::measure(text, style_plain);
    let m_spaced = Text::measure(text, style_spaced);
    let fm = Font::metrics(font, 12.5);

    assert!(
        (m_plain.height - fm.line_height).abs() < 1e-3
            && (m_plain.ascent - fm.ascent).abs() < 1e-3
            && (m_plain.descent - fm.descent).abs() < 1e-3
            && fm.advance == 0.0,
        "Text::measure vertical metrics must match Font::metrics at ({ui_scale}, {text_scale}, {pixel_aspect})"
    );

    let expected_gap = 3.0 * 2.0 * (text_scale / ui_scale);
    assert!(
        ((m_spaced.width - m_plain.width) - expected_gap).abs() < 1e-3,
        "letter spacing must scale by text_scale / ui_scale at ({ui_scale}, {text_scale}, {pixel_aspect}): got {}, expected {}",
        m_spaced.width - m_plain.width,
        expected_gap
    );

    assert!(Text::offset_to_x(text, style_spaced, 0).abs() < 1e-4);
    assert!(
        (Text::offset_to_x(text, style_spaced, text.len() as u32) - m_spaced.width).abs() < 1e-3
    );
    for offset in 0..=text.len() as u32 {
        let x = Text::offset_to_x(text, style_spaced, offset);
        assert_eq!(Text::x_to_offset(text, style_spaced, x), offset);
    }
    assert_eq!(Text::x_to_offset(text, style_spaced, -1.0), 0);
    assert_eq!(
        Text::x_to_offset(text, style_spaced, m_spaced.width + 1.0),
        text.len() as u32
    );
    app.end_frame();
    (m_plain.width, m_plain.height)
}

fn assert_logical_scale_contract() {
    let (base_width, base_height) = measure_scale_case(1.0, 1.0, 1.0);
    let scales = [
        (2.0f32, 2.0f32, 1.0f32),
        (1.0f32, 1.5f32, 1.0f32),
        (1.0f32, 1.0f32, 2.0f32),
        (1.3f32, 1.0f32, 1.0f32),
    ];
    for (ui_scale, text_scale, pixel_aspect) in scales {
        let (width, height) = measure_scale_case(ui_scale, text_scale, pixel_aspect);
        let ratio = text_scale / ui_scale;
        assert!(
            (width - base_width * ratio).abs() < 2.0,
            "logical width should track text_scale/ui_scale at ({ui_scale}, {text_scale}, {pixel_aspect}): got {width}, expected ~{}",
            base_width * ratio
        );
        assert!(
            (height - base_height * ratio).abs() < 2.0,
            "logical height should track text_scale/ui_scale at ({ui_scale}, {text_scale}, {pixel_aspect}): got {height}, expected ~{}",
            base_height * ratio
        );
    }
}
