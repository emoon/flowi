//! Anisotropic CRT scaling (`pixel_aspect != 1.0`), `hot_scroll_target_id` wheel routing over
//! nested clickable children, and `ScrollArea` wheel speed scaling.

use flowi::layout_ext::container;
use flowi::{
    element_id, element_state_id, fixed, text_styled, Application, Button, Color,
    EmbeddedSettings, InputEvent, LayoutConfig, LayoutDirection, LayoutSizing, MouseEventKind,
    MouseMoveData, MouseWheelData, SafeMouseEvent, Scroll, ScrollAreaConfig, ScrollEndGuard,
    TextConfig, UiInput, WidgetConfig,
};

fn push_move(app: &mut Application, x: f32, y: f32, ts: u64) {
    app.push_input(InputEvent::Mouse(SafeMouseEvent {
        kind: MouseEventKind::Move(MouseMoveData {
            x,
            y,
            delta_x: 0.0,
            delta_y: 0.0,
        }),
        timestamp: ts,
    }));
}

fn push_wheel(app: &mut Application, y: f32, ts: u64) {
    app.push_input(InputEvent::Mouse(SafeMouseEvent {
        kind: MouseEventKind::Wheel(MouseWheelData { x: 0.0, y }),
        timestamp: ts,
    }));
}

#[test]
fn anisotropic_scale_layout_mouse_position_and_scroll_target_over_children() {
    let settings = EmbeddedSettings::new(640, 240).with_scale(0.25, 0.3375, 2.0);
    let mut app = Application::embedded(settings).expect("embedded flowi");

    let run_frame = |app: &mut Application| -> (f32, flowi::Vec2) {
        let mut wheel_seen = 0.0f32;
        let mut mouse_local = flowi::Vec2 { x: 0.0, y: 0.0 };
        app.begin_frame(1.0 / 60.0);
        assert!((UiInput::get_scale() - 0.25).abs() < 1e-4);
        assert!((UiInput::get_pixel_aspect() - 2.0).abs() < 1e-4);
        container(
            "root",
            LayoutConfig {
                sizing: LayoutSizing::new(fixed!(400.0), fixed!(200.0)),
                direction: LayoutDirection::TopToBottom,
                color: Color::rgb(20, 20, 20),
                ..Default::default()
            },
            || {
                UiInput::scroll_target("root");
                wheel_seen = UiInput::mouse_wheel_delta("root").y;
                mouse_local = UiInput::mouse_position("root");
                let _ = Button::new(
                    "Row 0",
                    WidgetConfig {
                        id_override: "row_0",
                        ..Default::default()
                    },
                );
                text_styled(
                    "Small 14px text",
                    TextConfig {
                        font_size: 14,
                        color: Color::rgb(255, 255, 255),
                        ..Default::default()
                    },
                );
            },
        );
        app.end_frame();
        (wheel_seen, mouse_local)
    };

    let _ = run_frame(&mut app);
    let root = element_state_id(element_id("root", 0));
    assert!((root.size.x - 400.0).abs() < 1.0 && (root.size.y - 200.0).abs() < 1.0);

    // Move mouse over the nested clickable Button ("row_0") in physical coords:
    // logical (100, 20) -> physical (100 * 0.5 = 50, 20 * 0.25 = 5).
    push_move(&mut app, 50.0, 5.0, 1);
    let _ = run_frame(&mut app);
    let (_, mouse_local) = run_frame(&mut app);
    assert!((mouse_local.x - 100.0).abs() < 2.0 && (mouse_local.y - 20.0).abs() < 4.0);

    // Wheel over the nested clickable Button must still route to ancestor scroll target "root".
    push_wheel(&mut app, -2.0, 2);
    let (wheel_seen, _) = run_frame(&mut app);
    assert!((wheel_seen - -2.0).abs() < 1e-3);

    // 8px physical font floor keeps small text visible at 640x240.
    let pixels = app.pixels().expect("pixels");
    assert!(pixels.rows().flatten().any(|&b| b > 128));
}

#[test]
fn scroll_area_wheel_speed_scales_with_ui_scale() {
    let settings = EmbeddedSettings::new(640, 240).with_scale(0.25, 0.3375, 2.0);
    let mut app = Application::embedded(settings).expect("embedded flowi");

    let run_frame = |app: &mut Application| {
        app.begin_frame(1.0 / 60.0);
        {
            Scroll::area_begin(
                "area",
                ScrollAreaConfig {
                    sizing: LayoutSizing::new(fixed!(400.0), fixed!(200.0)),
                    direction: LayoutDirection::TopToBottom,
                    smooth_scroll: false,
                    scroll_speed: 40.0,
                    ..Default::default()
                },
            );
            let _end = ScrollEndGuard::new();
            for i in 0..20 {
                let id = format!("item_{i}");
                let _ = Button::new(
                    &id,
                    WidgetConfig {
                        id_override: &id,
                        ..Default::default()
                    },
                );
            }
        }
        app.end_frame();
    };

    run_frame(&mut app);
    run_frame(&mut app);
    let before_y = element_state_id(element_id("item_0", 0)).pos.y;

    push_move(&mut app, 50.0, 20.0, 1);
    run_frame(&mut app);
    push_wheel(&mut app, -1.0, 2);
    run_frame(&mut app);
    run_frame(&mut app);
    let after_y = element_state_id(element_id("item_0", 0)).pos.y;
    let delta = before_y - after_y;
    assert!(
        (delta - 40.0).abs() < 4.0,
        "expected ~40 logical px for 1 wheel tick at ui_scale=0.25, got {delta}"
    );
}
