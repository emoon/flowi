use std::sync::Mutex;

use flowi::{
    col, element_state, grow, Application, Button, ButtonConfig, Color, EmbeddedSettings,
    InputEvent, LayoutId, MouseButton, MouseButtonData, MouseEventKind, MouseMoveData, Popup,
    SafeMouseEvent, Theme, TooltipAnchor, TooltipConfig, Vec2, WidgetConfig, WidgetVariant,
};

static APP_LOCK: Mutex<()> = Mutex::new(());

fn mouse_move(x: f32, y: f32, timestamp: u64) -> InputEvent<'static> {
    InputEvent::Mouse(SafeMouseEvent {
        kind: MouseEventKind::Move(MouseMoveData {
            x,
            y,
            delta_x: 0.0,
            delta_y: 0.0,
        }),
        timestamp,
    })
}

fn mouse_btn(down: bool, x: f32, y: f32, timestamp: u64) -> InputEvent<'static> {
    let data = MouseButtonData {
        button: MouseButton::Left,
        x,
        y,
        click_count: 1,
    };
    InputEvent::Mouse(SafeMouseEvent {
        kind: if down {
            MouseEventKind::ButtonDown(data)
        } else {
            MouseEventKind::ButtonUp(data)
        },
        timestamp,
    })
}

fn capture_pixels(app: &mut Application) -> Vec<u8> {
    app.pixels()
        .expect("rendered pixels")
        .rows()
        .flatten()
        .copied()
        .collect()
}

#[test]
fn cursor_and_point_tooltips_render_immediately_and_clamp_at_edges() {
    let _guard = APP_LOCK
        .lock()
        .unwrap_or_else(std::sync::PoisonError::into_inner);
    let mut app =
        Application::embedded(EmbeddedSettings::new(400, 300)).expect("embedded flowi app");

    app.begin_frame(1.0 / 60.0);
    col! { width: grow!(), height: grow!() {} }
    app.end_frame();
    let baseline = capture_pixels(&mut app);

    app.push_input(mouse_move(396.0, 296.0, 1));
    app.begin_frame(1.0 / 60.0);
    col! { width: grow!(), height: grow!() {
        Popup::tooltip(
            LayoutId::from("edge_cursor_tip"),
            "Edge Cursor Tooltip\nSecond Line",
            TooltipConfig {
                anchor: TooltipAnchor::Cursor,
                ..TooltipConfig::default()
            },
        );
    }}
    app.end_frame();
    assert_ne!(
        baseline,
        capture_pixels(&mut app),
        "cursor-anchored tooltip near bottom-right corner must flip inside viewport and render"
    );

    app.begin_frame(1.0 / 60.0);
    col! { width: grow!(), height: grow!() {
        Popup::tooltip(
            LayoutId::from("point_tip"),
            "Point Tooltip",
            TooltipConfig {
                anchor: TooltipAnchor::Point,
                point: Vec2::new(60.0, 60.0),
                ..TooltipConfig::default()
            },
        );
    }}
    app.end_frame();
    assert_ne!(
        baseline,
        capture_pixels(&mut app),
        "point-anchored tooltip must render immediately"
    );
}

#[test]
fn styled_button_supports_compact_selected_and_disabled() {
    let _guard = APP_LOCK
        .lock()
        .unwrap_or_else(std::sync::PoisonError::into_inner);
    let mut app =
        Application::embedded(EmbeddedSettings::new(320, 200)).expect("embedded flowi app");

    let run_buttons = |app: &mut Application, selected: bool| {
        let toggle_clicked;
        let disabled_clicked;
        app.begin_frame(1.0 / 60.0);
        let theme = Theme::colors();
        col! { width: grow!(), height: grow!() {
            let toggle = Button::styled(
                "Grid",
                ButtonConfig {
                    height: 21.0,
                    padding_h: 7.0,
                    padding_v: 1.0,
                    corner_radius: 2.0,
                    border_width: 1.0,
                    border_color: theme.border.default_color,
                    selected,
                    widget: WidgetConfig {
                        id_override: "compact_toggle",
                        color: theme.surface.overlay,
                        text_color: theme.text.primary,
                        variant: WidgetVariant::Outline,
                        ..WidgetConfig::default()
                    },
                    ..ButtonConfig::default()
                },
            );
            toggle_clicked = toggle.clicked;

            let disabled = Button::styled(
                "Step",
                ButtonConfig {
                    height: 21.0,
                    padding_h: 6.0,
                    padding_v: 1.0,
                    corner_radius: 2.0,
                    border_width: 1.0,
                    accent_color: Color::rgb(80, 180, 120),
                    disabled: true,
                    widget: WidgetConfig {
                        id_override: "disabled_step",
                        text_color: theme.text.primary,
                        variant: WidgetVariant::Ghost,
                        ..WidgetConfig::default()
                    },
                    ..ButtonConfig::default()
                },
            );
            disabled_clicked = disabled.clicked;
        }}
        let toggle_el = element_state(LayoutId::from("compact_toggle"));
        let disabled_el = element_state(LayoutId::from("disabled_step"));
        app.end_frame();
        (toggle_clicked, disabled_clicked, toggle_el, disabled_el)
    };

    run_buttons(&mut app, false);
    let unselected_px = capture_pixels(&mut app);
    let (_, _, toggle_el, disabled_el) = run_buttons(&mut app, true);
    let selected_px = capture_pixels(&mut app);
    assert_ne!(
        unselected_px, selected_px,
        "selected styled button must change rendered pixels"
    );
    assert!(toggle_el.found && disabled_el.found);
    assert!((toggle_el.size.y - 21.0).abs() <= 1.0);

    let tx = toggle_el.pos.x + toggle_el.size.x * 0.5;
    let ty = toggle_el.pos.y + toggle_el.size.y * 0.5;
    app.push_input(mouse_move(tx, ty, 10));
    run_buttons(&mut app, true);
    app.push_input(mouse_btn(true, tx, ty, 11));
    run_buttons(&mut app, true);
    app.push_input(mouse_btn(false, tx, ty, 12));
    let (clicked, _, _, _) = run_buttons(&mut app, true);
    assert!(clicked, "clicking styled compact button must fire clicked");

    let dx = disabled_el.pos.x + disabled_el.size.x * 0.5;
    let dy = disabled_el.pos.y + disabled_el.size.y * 0.5;
    app.push_input(mouse_move(dx, dy, 20));
    run_buttons(&mut app, true);
    app.push_input(mouse_btn(true, dx, dy, 21));
    run_buttons(&mut app, true);
    app.push_input(mouse_btn(false, dx, dy, 22));
    let (_, dis_clicked, _, dis_after) = run_buttons(&mut app, true);
    assert!(
        !dis_clicked && !dis_after.focused,
        "disabled styled button must ignore clicks and never take focus"
    );
}

#[test]
#[should_panic(expected = "requires an active UI frame")]
fn styled_button_panics_without_active_frame() {
    let _guard = APP_LOCK
        .lock()
        .unwrap_or_else(std::sync::PoisonError::into_inner);
    let _ = Button::styled("NoApp", ButtonConfig::default());
}

#[test]
#[should_panic(expected = "requires an active UI frame")]
fn styled_button_panics_between_frames() {
    let _guard = APP_LOCK
        .lock()
        .unwrap_or_else(std::sync::PoisonError::into_inner);
    let _app = Application::embedded(EmbeddedSettings::new(320, 200)).expect("embedded flowi app");
    let _ = Button::styled("BetweenFrames", ButtonConfig::default());
}

#[test]
fn styled_button_rejects_worker_thread_during_open_frame() {
    let _guard = APP_LOCK
        .lock()
        .unwrap_or_else(std::sync::PoisonError::into_inner);
    let mut app =
        Application::embedded(EmbeddedSettings::new(320, 200)).expect("embedded flowi app");
    app.begin_frame(1.0 / 60.0);
    let worker = std::thread::spawn(|| {
        let _ = Button::styled("WorkerThread", ButtonConfig::default());
    });
    assert!(
        worker.join().is_err(),
        "Button::styled on a worker thread must panic"
    );
    app.end_frame();
}
