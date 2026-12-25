//! Default and configurable Clay capacities handle over 8,192 layout elements / text spans and
//! over 1,024 clip containers (including cross-frame clip ID churn) without capacity errors or
//! silent truncation.

#![forbid(unsafe_code)]

mod common;

use common::Readback;
use flowi::{
    border, clip, col, element_state, fixed, grow, row, AppSettings, Application, Color,
    EmbeddedSettings, Text, TextConfig, UiInput,
};

const SENTINEL_F1: [u8; 3] = [220, 40, 200];
const SENTINEL_F2: [u8; 3] = [40, 210, 180];
const SENTINEL_EMBEDDED: [u8; 3] = [230, 180, 30];

fn emit_stress_frame(
    element_pairs: u32,
    clip_count: u32,
    clip_prefix: &'static str,
    sentinel_id: &'static str,
    sentinel_color: [u8; 3],
) {
    let text_cfg = TextConfig {
        color: Color::rgb(240, 240, 240),
        no_wrap: true,
        ..Default::default()
    };

    col! { "cap_root", width: grow!(), height: grow!() {
        col! { "cap_spans", width: fixed!(64.0), height: fixed!(16.0), clip: clip!(vertical) {
            for i in 0..element_pairs {
                col! { ("cap_span_box", i), width: fixed!(32.0), height: fixed!(12.0) {
                    Text::styled("tok", text_cfg);
                }}
            }
        }}

        col! { "cap_clips", width: fixed!(64.0), height: fixed!(16.0), clip: clip!(vertical) {
            for i in 0..clip_count {
                col! { (clip_prefix, i), width: fixed!(16.0), height: fixed!(4.0), clip: clip!(horizontal, vertical) {} }
            }
        }}

        col! { sentinel_id, width: fixed!(24.0), height: fixed!(24.0), color: Color::rgb(sentinel_color[0], sentinel_color[1], sentinel_color[2]) {
            UiInput::scroll_target(sentinel_id);
        }}
    }}
}

fn verify_default_app_capacity() {
    let settings = AppSettings::new(128, 128)
        .with_title("clay_capacity")
        .headless(true);
    let mut app = Application::with_settings(settings);

    // Frame 1: 4,500 container + Text::styled pairs (~9,000 layout elements) plus 1,200 clip
    // containers exceed Clay's upstream 8,192 element and 1,024 scroll-container limits.
    assert!(
        app.tick(&mut (), |_| {
            emit_stress_frame(4500, 1200, "clip_a", "sentinel_1", SENTINEL_F1);
        }),
        "frame 1 tick should keep running"
    );
    let rb1 = Readback::capture(&mut app);
    assert_eq!(
        rb1.px(12, 44),
        SENTINEL_F1,
        "trailing sentinel in frame 1 must render without silent truncation"
    );

    // Frame 2: query frame 1's sentinel state and swap in 1,200 distinct clip container IDs
    // so 2,400 entries coexist across Clay's two-frame scroll-container retention window.
    let mut prev_found = false;
    assert!(
        app.tick(&mut prev_found, |found| {
            *found = element_state("sentinel_1").found;
            emit_stress_frame(16, 1200, "clip_b", "sentinel_2", SENTINEL_F2);
        }),
        "frame 2 tick should keep running"
    );
    assert!(
        prev_found,
        "frame 1 sentinel must be tracked in Clay's element map"
    );
    let rb2 = Readback::capture(&mut app);
    assert_eq!(
        rb2.px(12, 44),
        SENTINEL_F2,
        "trailing sentinel in frame 2 must render after churning >1,024 clip containers"
    );
}

fn verify_embedded_overrides_and_headroom() {
    assert!(
        Application::embedded(EmbeddedSettings::new(64, 64).with_max_elements(1)).is_none(),
        "max_elements below minimum must fail creation"
    );
    assert!(
        Application::embedded(EmbeddedSettings::new(64, 64).with_max_elements(1_000_000)).is_none(),
        "max_elements above maximum must fail creation"
    );

    // With max_elements = 2048, 900 visible clipped+filled+bordered boxes emit ~3,600 render
    // commands, verifying 2x render-command headroom before the trailing sentinel renders.
    let settings = EmbeddedSettings::new(256, 256)
        .with_max_elements(2048)
        .with_max_text_cache_words(8192);
    let mut app = Application::embedded(settings).expect("embedded flowi with custom limits");

    app.begin_frame(1.0 / 60.0);
    col! { "emb_root", width: grow!(), height: grow!() {
        for r in 0..30u32 {
            row! { ("emb_row", r), width: grow!(), height: fixed!(7.0) {
                for c in 0..30u32 {
                    let idx = r * 30 + c;
                    col! {
                        ("emb_box", idx),
                        width: fixed!(7.0),
                        height: fixed!(7.0),
                        color: [60, 120, 200],
                        border: border!([200, 220, 80], 1),
                        clip: clip!(horizontal, vertical)
                    {} }
                }
            }}
        }
        col! { "emb_sentinel", width: fixed!(24.0), height: fixed!(24.0), color: Color::rgb(SENTINEL_EMBEDDED[0], SENTINEL_EMBEDDED[1], SENTINEL_EMBEDDED[2]) {} }
    }}
    app.end_frame();

    assert_eq!(
        Readback::capture(&mut app).px(12, 222),
        SENTINEL_EMBEDDED,
        "trailing sentinel after >max_elements render commands must render without truncation"
    );
}

fn verify_small_asymmetric_and_custom_churn() {
    let text_cfg = TextConfig {
        color: Color::rgb(240, 240, 240),
        no_wrap: true,
        ..Default::default()
    };

    for (max_el, max_words) in [(8, 8), (64, 4096)] {
        let settings = EmbeddedSettings::new(64, 64)
            .with_max_elements(max_el)
            .with_max_text_cache_words(max_words);
        let mut app =
            Application::embedded(settings).expect("embedded flowi with small/asym limits");
        app.begin_frame(1.0 / 60.0);
        col! { "sm_root", width: grow!(), height: grow!() {
            col! { "sm_box", width: fixed!(48.0), height: fixed!(16.0), color: [220, 40, 200] {
                Text::styled("ok", text_cfg);
            }}
        }}
        app.end_frame();
        assert_eq!(
            Readback::capture(&mut app).px(44, 12),
            SENTINEL_F1,
            "small/asymmetric text-cache limits ({max_el}, {max_words}) must render cleanly"
        );
    }

    // Custom max_elements = 3072 churning 1,200 + 1,200 distinct clip IDs across two frames.
    let settings = EmbeddedSettings::new(128, 128).with_max_elements(3072);
    let mut app = Application::embedded(settings).expect("embedded flowi with 3072 elements");
    app.begin_frame(1.0 / 60.0);
    emit_stress_frame(4, 1200, "emb_clip_a", "emb_s1", SENTINEL_F1);
    app.end_frame();
    app.begin_frame(1.0 / 60.0);
    emit_stress_frame(4, 1200, "emb_clip_b", "emb_s2", SENTINEL_F2);
    app.end_frame();
    assert_eq!(
        Readback::capture(&mut app).px(12, 44),
        SENTINEL_F2,
        "custom max_elements=3072 must sustain >1,024 churning clip IDs across two frames"
    );
}

fn verify_text_measure_cache_evicts_stale_entries() {
    const FONT_PATH: &str = concat!(env!("CARGO_MANIFEST_DIR"), "/tests/assets/test_font.ttf");
    let settings = AppSettings::new(512, 256)
        .with_title("clay_text_cache_evict")
        .headless(true)
        .with_max_elements(1024)
        .with_max_text_cache_words(256);
    let mut app = Application::with_settings(settings);
    let font = flowi::Font::load(FONT_PATH, 16);
    assert!(
        flowi::Font::ensure_loaded(),
        "test font must load synchronously before text cache test"
    );
    let line_h = flowi::Font::metrics(font, 0.0).line_height;
    assert!(
        line_h > 0.0,
        "test font must have non-zero line height so Clay caches measured words"
    );
    let text_cfg = TextConfig {
        font: Some(font),
        color: Color::rgb(240, 240, 240),
        no_wrap: true,
        ..Default::default()
    };
    let mut state = 0u32;
    let rows = 4u32;
    for tick in 0..40u32 {
        state = tick;
        app.tick(&mut state, |cur| {
            col! { "tc_root", width: grow!(), height: grow!() {
                for row in 0..rows {
                    let text = format!(
                        "Display: 752x576 Beam ({cur},{row}) Hover ({row},{cur}) gen {cur}"
                    );
                    Text::styled(&text, text_cfg);
                }
                col! { "tc_sentinel", width: fixed!(48.0), height: fixed!(16.0), color: [220, 40, 200] {} }
            }}
        });
    }
    let fb = Readback::capture(&mut app);
    let sentinel_y = ((rows as f32) * line_h + 8.0).round() as usize;
    assert_ne!(
        fb.px(24, 4),
        SENTINEL_F1,
        "text rows above sentinel must have measured non-zero height"
    );
    assert_eq!(
        fb.px(24, sentinel_y),
        SENTINEL_F1,
        "sentinel below 4 measured multi-word rows must sit at y={sentinel_y}"
    );
}

fn verify_text_measure_item_table_evicts_stale_entries() {
    const FONT_PATH: &str = concat!(env!("CARGO_MANIFEST_DIR"), "/tests/assets/test_font.ttf");
    let settings = AppSettings::new(256, 256)
        .with_title("clay_text_item_evict")
        .headless(true)
        .with_max_elements(16)
        .with_max_text_cache_words(4096);
    let mut app = Application::with_settings(settings);
    let font = flowi::Font::load(FONT_PATH, 16);
    assert!(
        flowi::Font::ensure_loaded(),
        "test font must load synchronously before item cache test"
    );
    let line_h = flowi::Font::metrics(font, 0.0).line_height;
    assert!(line_h > 0.0);
    let text_cfg = TextConfig {
        font: Some(font),
        color: Color::rgb(240, 240, 240),
        no_wrap: true,
        ..Default::default()
    };
    let mut state = 0u32;
    let rows = 3u32;
    for tick in 0..20u32 {
        state = tick;
        app.tick(&mut state, |cur| {
            col! { "ti_root", width: grow!(), height: grow!() {
                for row in 0..rows {
                    let text = format!("k{cur}_{row}");
                    Text::styled(&text, text_cfg);
                }
                col! { "ti_sentinel", width: fixed!(48.0), height: fixed!(16.0), color: [220, 40, 200] {} }
            }}
        });
    }
    let fb = Readback::capture(&mut app);
    let sentinel_y = ((rows as f32) * line_h + 8.0).round() as usize;
    assert_ne!(
        fb.px(24, 4),
        SENTINEL_F1,
        "single-word rows must measure non-zero height after item-table eviction"
    );
    assert_eq!(
        fb.px(24, sentinel_y),
        SENTINEL_F1,
        "sentinel below 3 measured rows must sit at y={sentinel_y}"
    );
}

#[test]
fn clay_capacities_handle_dense_frames_and_overrides() {
    verify_default_app_capacity();
    verify_embedded_overrides_and_headroom();
    verify_small_asymmetric_and_custom_churn();
    verify_text_measure_cache_evicts_stale_entries();
    verify_text_measure_item_table_evicts_stale_entries();
}
