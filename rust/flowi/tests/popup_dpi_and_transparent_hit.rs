//! Regression tests for:
//! 1. Logical-pixel `PopupConfig` (`point` and `offset`) and `UiInput` (`mouse_window_position`,
//!    `viewport_size`, `mouse_delta`) across 1x and HiDPI scales.
//! 2. Transparent interactive element hit-testing (bounds, hover, click, z/tree precedence, and
//!    enclosing scissor clip enforcement).

use std::sync::Mutex;

use flowi::{
    element_state, fixed, Application, Color, EmbeddedSettings, InputEvent, Item, ItemFlags,
    Layout, LayoutClip, LayoutConfig, LayoutDirection, LayoutId, LayoutSizing, MouseButton,
    MouseButtonData, MouseEventKind, MouseMoveData, Popup, PopupAnchor, PopupConfig,
    SafeMouseEvent, UiInput, Vec2,
};

static APP_LOCK: Mutex<()> = Mutex::new(());

fn lock_app() -> std::sync::MutexGuard<'static, ()> {
    APP_LOCK.lock().unwrap_or_else(|e| e.into_inner())
}

fn move_mouse(x: f32, y: f32) -> InputEvent<'static> {
    InputEvent::Mouse(SafeMouseEvent {
        kind: MouseEventKind::Move(MouseMoveData {
            x,
            y,
            delta_x: 0.0,
            delta_y: 0.0,
        }),
        timestamp: 1,
    })
}

fn mouse_button(
    kind: fn(MouseButtonData) -> MouseEventKind,
    x: f32,
    y: f32,
) -> InputEvent<'static> {
    InputEvent::Mouse(SafeMouseEvent {
        kind: kind(MouseButtonData {
            button: MouseButton::Left,
            x,
            y,
            click_count: 1,
        }),
        timestamp: 1,
    })
}

fn assert_vec2_close(actual: Vec2, expected: (f32, f32), label: &str) {
    assert!(
        (actual.x - expected.0).abs() < 1e-2 && (actual.y - expected.1).abs() < 1e-2,
        "{label}: expected ({}, {}), got ({}, {})",
        expected.0,
        expected.1,
        actual.x,
        actual.y
    );
}

fn assert_popup_and_input_at_scale(ui_scale: f32, pixel_aspect: f32) {
    let phys_w = 800_u32;
    let phys_h = 600_u32;
    let scale_x = ui_scale * pixel_aspect;
    let scale_y = ui_scale;
    let mut app = Application::embedded(EmbeddedSettings::new(phys_w, phys_h).with_scale(
        ui_scale,
        ui_scale,
        pixel_aspect,
    ))
    .expect("embedded flowi");

    // Frame 1: seed pointer at physical (100, 80) and emit point + element popups.
    app.push_input(move_mouse(100.0, 80.0));
    app.begin_frame(1.0 / 60.0);
    assert_vec2_close(
        UiInput::viewport_size(),
        (phys_w as f32 / scale_x, phys_h as f32 / scale_y),
        "viewport_size",
    );
    assert_vec2_close(
        UiInput::mouse_window_position(),
        (100.0 / scale_x, 80.0 / scale_y),
        "mouse_window_position frame 1",
    );
    draw_scaled_popups();
    app.end_frame();

    // Frame 2: move pointer by physical (+40, +20) and verify logical delta and popup positions.
    app.push_input(move_mouse(140.0, 100.0));
    app.begin_frame(1.0 / 60.0);
    assert_vec2_close(
        UiInput::mouse_window_position(),
        (140.0 / scale_x, 100.0 / scale_y),
        "mouse_window_position frame 2",
    );
    assert_vec2_close(
        UiInput::mouse_delta(),
        (40.0 / scale_x, 20.0 / scale_y),
        "mouse_delta",
    );
    let point_card = element_state("point_popup_card");
    assert!(point_card.found, "point popup card must be found");
    assert_vec2_close(point_card.pos, (65.0, 48.0), "point popup pos");

    let anchored_card = element_state("anchored_popup_card");
    assert!(anchored_card.found, "anchored popup card must be found");
    assert_vec2_close(anchored_card.pos, (14.0, 36.0), "anchored popup pos");
    draw_scaled_popups();
    app.end_frame();
}

fn draw_scaled_popups() {
    Layout::start(LayoutId::from("anchor_btn"));
    Layout::configure(LayoutConfig {
        sizing: LayoutSizing::new(fixed!(80.0), fixed!(30.0)),
        color: Color::rgb(40, 40, 40),
        ..LayoutConfig::default()
    });
    Layout::end();

    {
        let _p = Popup::begin(
            "point_popup",
            PopupConfig {
                anchor: PopupAnchor::Point,
                point: Vec2::new(60.0, 40.0),
                offset: Vec2::new(5.0, 8.0),
                z_index: 100,
                capture_input: false,
                auto_close: false,
            },
        );
        let _ = Item::behavior("point_popup_card", ItemFlags::CLICKABLE);
        Layout::start(LayoutId::from("point_popup_card"));
        Layout::configure(LayoutConfig {
            sizing: LayoutSizing::new(fixed!(50.0), fixed!(20.0)),
            color: Color::rgb(60, 60, 60),
            ..LayoutConfig::default()
        });
        Layout::end();
    }

    {
        let _p = Popup::begin(
            "anchor_btn",
            PopupConfig {
                anchor: PopupAnchor::Element,
                point: Vec2::ZERO,
                offset: Vec2::new(14.0, 6.0),
                z_index: 100,
                capture_input: false,
                auto_close: false,
            },
        );
        let _ = Item::behavior("anchored_popup_card", ItemFlags::CLICKABLE);
        Layout::start(LayoutId::from("anchored_popup_card"));
        Layout::configure(LayoutConfig {
            sizing: LayoutSizing::new(fixed!(50.0), fixed!(20.0)),
            color: Color::rgb(60, 60, 60),
            ..LayoutConfig::default()
        });
        Layout::end();
    }
}

#[test]
fn popup_and_ui_input_are_logical_at_1x_and_hidpi() {
    let _guard = lock_app();
    assert_popup_and_input_at_scale(1.0, 1.0);
    assert_popup_and_input_at_scale(2.0, 1.0);
    assert_popup_and_input_at_scale(2.0, 1.25);
}

#[test]
fn transparent_interactive_element_receives_bounds_hover_and_click() {
    let _guard = lock_app();
    let mut app = Application::embedded(EmbeddedSettings::new(400, 300)).expect("embedded flowi");

    let draw_scene = || {
        let parent_sig = Item::behavior("transparent_parent", ItemFlags::CLICKABLE);
        Layout::start(LayoutId::from("transparent_parent"));
        Layout::configure(LayoutConfig {
            sizing: LayoutSizing::new(fixed!(200.0), fixed!(100.0)),
            direction: LayoutDirection::LeftToRight,
            color: Color::TRANSPARENT,
            ..LayoutConfig::default()
        });
        let child_sig = Item::behavior("opaque_child", ItemFlags::CLICKABLE);
        Layout::start(LayoutId::from("opaque_child"));
        Layout::configure(LayoutConfig {
            sizing: LayoutSizing::new(fixed!(60.0), fixed!(40.0)),
            color: Color::rgb(80, 80, 80),
            ..LayoutConfig::default()
        });
        Layout::end();
        Layout::end();
        (parent_sig, child_sig)
    };

    // Frame 1: lay out elements with cursor over transparent parent outside opaque child.
    app.push_input(move_mouse(120.0, 50.0));
    app.begin_frame(1.0 / 60.0);
    let _ = draw_scene();
    app.end_frame();

    // Frame 2: hot_id propagates into item->state.hot.
    app.begin_frame(1.0 / 60.0);
    let st = element_state("transparent_parent");
    assert!(st.found, "transparent parent must be found");
    assert_vec2_close(st.size, (200.0, 100.0), "transparent parent size");
    let _ = draw_scene();
    app.end_frame();

    // Frame 3: parent is hovered; press mouse.
    app.push_input(mouse_button(MouseEventKind::ButtonDown, 120.0, 50.0));
    app.begin_frame(1.0 / 60.0);
    let (parent_sig, child_sig) = draw_scene();
    assert!(parent_sig.hovered, "transparent parent should be hovered");
    assert!(!child_sig.hovered, "opaque child should not be hovered");
    app.end_frame();

    // Frame 4: release mouse -> click fires on transparent parent.
    app.push_input(mouse_button(MouseEventKind::ButtonUp, 120.0, 50.0));
    app.begin_frame(1.0 / 60.0);
    let (parent_sig, _) = draw_scene();
    assert!(
        parent_sig.clicked,
        "transparent parent should receive click"
    );
    app.end_frame();

    // Frame 5-6: move over opaque child inside transparent parent; child must win hover.
    app.push_input(move_mouse(20.0, 20.0));
    for _ in 0..2 {
        app.begin_frame(1.0 / 60.0);
        let _ = draw_scene();
        app.end_frame();
    }

    app.begin_frame(1.0 / 60.0);
    let (parent_sig, child_sig) = draw_scene();
    assert!(
        child_sig.hovered,
        "opaque child must win over transparent parent"
    );
    assert!(
        !parent_sig.hovered,
        "transparent parent must not steal hover from opaque child"
    );
    app.end_frame();
}

#[test]
fn clipped_transparent_element_respects_enclosing_scissor_clip() {
    let _guard = lock_app();
    let mut app = Application::embedded(EmbeddedSettings::new(400, 300)).expect("embedded flowi");

    let draw_clipped = || {
        // Clip container occupies y = [0, 50].
        Layout::start(LayoutId::from("clip_box"));
        Layout::configure(LayoutConfig {
            sizing: LayoutSizing::new(fixed!(200.0), fixed!(50.0)),
            direction: LayoutDirection::TopToBottom,
            clip: LayoutClip {
                horizontal: true,
                vertical: true,
                manual_scroll: true,
                scroll_pos: Vec2::ZERO,
            },
            ..LayoutConfig::default()
        });

        // Visible transparent item at y = [0, 30].
        let visible_sig = Item::behavior("visible_transparent", ItemFlags::CLICKABLE);
        Layout::start(LayoutId::from("visible_transparent"));
        Layout::configure(LayoutConfig {
            sizing: LayoutSizing::new(fixed!(200.0), fixed!(30.0)),
            color: Color::TRANSPARENT,
            ..LayoutConfig::default()
        });
        Layout::end();

        // Partially/mostly clipped transparent item at y = [30, 90] (clipped at y = 50).
        let clipped_sig = Item::behavior("clipped_transparent", ItemFlags::CLICKABLE);
        Layout::start(LayoutId::from("clipped_transparent"));
        Layout::configure(LayoutConfig {
            sizing: LayoutSizing::new(fixed!(200.0), fixed!(60.0)),
            color: Color::TRANSPARENT,
            ..LayoutConfig::default()
        });
        Layout::end();

        Layout::end();
        (visible_sig, clipped_sig)
    };

    // Cursor at y = 70 (inside clipped_transparent's unclipped box [30..90], but outside clip_box [0..50]).
    app.push_input(move_mouse(50.0, 70.0));
    for _ in 0..2 {
        app.begin_frame(1.0 / 60.0);
        let _ = draw_clipped();
        app.end_frame();
    }

    app.begin_frame(1.0 / 60.0);
    let (_, clipped_sig) = draw_clipped();
    assert!(
        !clipped_sig.hovered,
        "clipped transparent item must not steal hover outside enclosing scissor clip"
    );
    app.end_frame();

    // Cursor at y = 40 (inside both clipped_transparent [30..90] and clip_box [0..50]).
    app.push_input(move_mouse(50.0, 40.0));
    for _ in 0..2 {
        app.begin_frame(1.0 / 60.0);
        let _ = draw_clipped();
        app.end_frame();
    }

    app.begin_frame(1.0 / 60.0);
    let (_, clipped_sig) = draw_clipped();
    assert!(
        clipped_sig.hovered,
        "visible portion of clipped transparent item must still receive hover"
    );
    app.end_frame();
}
