//! Regression tests for slider precision, endpoint snapping, and non-finite/wide-span guards.

use std::sync::Mutex;

use flowi::{
    col, element_state, grow, slider_float_with, slider_int_with, Application, EmbeddedSettings,
    InputEvent, Key, MouseButton, MouseButtonData, MouseEventKind, MouseMoveData, SafeMouseEvent,
    SliderConfig, Vec2, WidgetConfig,
};

mod common;

static APP_LOCK: Mutex<()> = Mutex::new(());

trait BoundValue: Copy {
    fn emit(label: &str, value: &mut Self, min: Self, max: Self, cfg: SliderConfig);
}

impl BoundValue for f32 {
    fn emit(label: &str, value: &mut f32, min: f32, max: f32, cfg: SliderConfig) {
        slider_float_with(label, value, min, max, cfg);
    }
}

impl BoundValue for i32 {
    fn emit(label: &str, value: &mut i32, min: i32, max: i32, cfg: SliderConfig) {
        slider_int_with(label, value, min, max, cfg);
    }
}

struct SliderState<V: BoundValue> {
    id: &'static str,
    value: V,
    min: V,
    max: V,
    step: f32,
    logarithmic: bool,
    auto_focus: bool,
    row_x: f32,
    row_y: f32,
    row_w: f32,
    row_h: f32,
}

fn slider_frame<V: BoundValue>(s: &mut SliderState<V>) {
    col! { width: grow!(), height: grow!() {
        V::emit(
            "Slider",
            &mut s.value,
            s.min,
            s.max,
            SliderConfig {
                step: s.step,
                logarithmic: s.logarithmic,
                widget: WidgetConfig {
                    id_override: s.id,
                    auto_focus: s.auto_focus,
                    ..Default::default()
                },
                ..Default::default()
            },
        );
        let st = element_state(s.id);
        s.row_x = st.pos.x;
        s.row_y = st.pos.y;
        s.row_w = st.size.x;
        s.row_h = st.size.y;
    }}
}

fn press_key<V: BoundValue>(app: &mut Application, state: &mut SliderState<V>, key: Key) {
    app.inject_key(key, true);
    assert!(app.tick(state, slider_frame), "{key:?} down");
    app.inject_key(key, false);
    assert!(app.tick(state, slider_frame), "{key:?} up");
}

fn check_int_full_range(app: &mut Application) {
    let mut state = SliderState {
        id: "slider_bounds_int_full",
        value: 2_000_000_001_i32,
        min: i32::MIN,
        max: i32::MAX,
        step: 1.0,
        logarithmic: false,
        auto_focus: true,
        row_x: 0.0,
        row_y: 0.0,
        row_w: 0.0,
        row_h: 0.0,
    };

    common::tick_n(app, &mut state, slider_frame, 3, "untouched");
    assert_eq!(
        state.value, 2_000_000_001,
        "untouched int > 2^24 must not drift"
    );

    press_key(app, &mut state, Key::End);
    assert_eq!(
        state.value,
        i32::MAX,
        "End on i32::MIN..=i32::MAX must reach i32::MAX without overflowing"
    );

    press_key(app, &mut state, Key::Home);
    assert_eq!(
        state.value,
        i32::MIN,
        "Home on i32::MIN..=i32::MAX must reach i32::MIN"
    );

    let mut log_int = SliderState {
        id: "slider_bounds_int_log_asym",
        value: 1_000_i32,
        min: -100,
        max: i32::MAX,
        step: 1.0,
        logarithmic: true,
        auto_focus: true,
        row_x: 0.0,
        row_y: 0.0,
        row_w: 0.0,
        row_h: 0.0,
    };
    common::tick_n(app, &mut log_int, slider_frame, 3, "log_int_settle");
    press_key(app, &mut log_int, Key::End);
    assert_eq!(
        log_int.value,
        i32::MAX,
        "logarithmic asymmetric int End must snap to i32::MAX"
    );
    press_key(app, &mut log_int, Key::Home);
    assert_eq!(
        log_int.value, -100,
        "logarithmic asymmetric int Home must snap to min"
    );
}

fn check_float_endpoints(
    app: &mut Application,
    id: &'static str,
    min: f32,
    max: f32,
    logarithmic: bool,
) {
    let mid = (min as f64 + (max as f64 - min as f64) * 0.5) as f32;
    let mut state = SliderState {
        id,
        value: mid,
        min,
        max,
        step: 0.0,
        logarithmic,
        auto_focus: true,
        row_x: 0.0,
        row_y: 0.0,
        row_w: 0.0,
        row_h: 0.0,
    };
    common::tick_n(app, &mut state, slider_frame, 3, "settle");

    press_key(app, &mut state, Key::End);
    assert_eq!(
        state.value.to_bits(),
        max.to_bits(),
        "End must snap to exact max {max} for [{min}, {max}] (log={logarithmic}), got {}",
        state.value
    );

    press_key(app, &mut state, Key::Home);
    assert_eq!(
        state.value.to_bits(),
        min.to_bits(),
        "Home must snap to exact min {min} for [{min}, {max}] (log={logarithmic}), got {}",
        state.value
    );

    let cx = (state.row_x + state.row_w * 0.5) as i32;
    let cy = (state.row_y + state.row_h * 0.5) as i32;
    let right = (state.row_x + state.row_w + 100.0) as i32;
    let left = (state.row_x - 100.0) as i32;
    app.inject_mouse_move(cx, cy);
    common::tick_n(app, &mut state, slider_frame, 2, "hover");
    app.inject_mouse_button(MouseButton::Left, true);
    assert!(app.tick(&mut state, slider_frame), "press");
    app.inject_mouse_move(right, cy);
    assert!(app.tick(&mut state, slider_frame), "drag right");
    assert_eq!(
        state.value.to_bits(),
        max.to_bits(),
        "dragging past right edge must snap to exact max {max}"
    );
    app.inject_mouse_move(left, cy);
    assert!(app.tick(&mut state, slider_frame), "drag left");
    assert_eq!(
        state.value.to_bits(),
        min.to_bits(),
        "dragging past left edge must snap to exact min {min}"
    );
    app.inject_mouse_button(MouseButton::Left, false);
    assert!(app.tick(&mut state, slider_frame), "release");
}

fn check_wide_span_steps(app: &mut Application) {
    let mut unit_step = SliderState {
        id: "wide_unit_step",
        value: 1.0_f32,
        min: -f32::MAX,
        max: f32::MAX,
        step: 1.0,
        logarithmic: false,
        auto_focus: true,
        row_x: 0.0,
        row_y: 0.0,
        row_w: 0.0,
        row_h: 0.0,
    };
    common::tick_n(app, &mut unit_step, slider_frame, 3, "wide_unit_settle");
    press_key(app, &mut unit_step, Key::Right);
    assert_eq!(
        unit_step.value.to_bits(),
        2.0_f32.to_bits(),
        "Right step of 1 on [-f32::MAX, f32::MAX] must advance 1.0 to 2.0, got {}",
        unit_step.value
    );

    let mut default_step = SliderState {
        id: "wide_default_step",
        value: 0.0_f32,
        min: -f32::MAX,
        max: f32::MAX,
        step: 0.0,
        logarithmic: false,
        auto_focus: true,
        row_x: 0.0,
        row_y: 0.0,
        row_w: 0.0,
        row_h: 0.0,
    };
    common::tick_n(
        app,
        &mut default_step,
        slider_frame,
        3,
        "wide_default_settle",
    );
    press_key(app, &mut default_step, Key::Right);
    assert!(
        default_step.value.is_finite() && default_step.value > 0.0,
        "default step on [-f32::MAX, f32::MAX] must advance finitely, got {}",
        default_step.value
    );
}

fn check_non_finite_inputs(app: &mut Application) {
    let cases: [(&'static str, f32, f32, f32, f32, f32); 7] = [
        ("nf_val_nan", f32::NAN, 1.0, 5.0, 0.0, 1.0),
        ("nf_val_inf", f32::INFINITY, 1.0, 5.0, 0.0, 1.0),
        ("nf_min_nan", 2.5, f32::NAN, 5.0, 0.0, 2.5),
        ("nf_max_nan", 2.5, 1.0, f32::NAN, 0.0, 2.5),
        ("nf_max_inf", 2.5, 1.0, f32::INFINITY, 0.0, 2.5),
        ("nf_eq", 7.0, 3.0, 3.0, 0.0, 3.0),
        ("nf_inv", 5.0, 10.0, 0.0, 0.0, 5.0),
    ];
    for (id, initial, min, max, step, expected) in cases {
        let mut state = SliderState {
            id,
            value: initial,
            min,
            max,
            step,
            logarithmic: false,
            auto_focus: false,
            row_x: 0.0,
            row_y: 0.0,
            row_w: 0.0,
            row_h: 0.0,
        };
        common::tick_n(app, &mut state, slider_frame, 2, "non_finite");
        assert!(state.value.is_finite(), "slider value must stay finite");
        assert_eq!(
            state.value.to_bits(),
            expected.to_bits(),
            "case {id} ({initial}, {min}, {max}, {step}) expected {expected}, got {}",
            state.value
        );
    }

    for (id, step) in [
        ("nf_step_nan", f32::NAN),
        ("nf_step_inf", f32::INFINITY),
        ("nf_step_neg", -1.0),
    ] {
        let mut state = SliderState {
            id,
            value: 5.0_f32,
            min: 0.0,
            max: 10.0,
            step,
            logarithmic: false,
            auto_focus: true,
            row_x: 0.0,
            row_y: 0.0,
            row_w: 0.0,
            row_h: 0.0,
        };
        common::tick_n(app, &mut state, slider_frame, 3, "invalid_step_settle");
        press_key(app, &mut state, Key::Right);
        assert!(
            state.value.is_finite() && (state.value - 5.1).abs() < 1e-4,
            "case {id} (step={step}) must fall back to 1% step, got {}",
            state.value
        );
    }
}

#[test]
fn headless_slider_precision_endpoints_and_guards() {
    let _guard = APP_LOCK.lock().unwrap_or_else(|e| e.into_inner());
    let mut app = Application::new(400, 200, true);
    check_int_full_range(&mut app);
    check_float_endpoints(&mut app, "ep_lin_asym", -0.3, 1.7, false);
    check_float_endpoints(&mut app, "ep_lin_wide", -f32::MAX, f32::MAX, false);
    check_float_endpoints(&mut app, "ep_log_pos", 20.0, 20_000.0, true);
    check_float_endpoints(&mut app, "ep_log_asym", -10.0, 100.0, true);
    check_wide_span_steps(&mut app);
    check_non_finite_inputs(&mut app);
}

struct HiDpiSliderCase {
    id: &'static str,
    ui_scale: f32,
    pixel_aspect: f32,
}

fn embedded_frame(app: &mut Application, state: &mut SliderState<f32>) {
    app.begin_frame(1.0 / 60.0);
    slider_frame(state);
    app.end_frame();
}

fn push_mouse_event(app: &mut Application, kind: MouseEventKind, ts: u64) {
    app.push_input(InputEvent::Mouse(SafeMouseEvent {
        kind,
        timestamp: ts,
    }));
}

fn drag_to_pos(app: &mut Application, state: &mut SliderState<f32>, pos: Vec2, ts: u64) {
    push_mouse_event(
        app,
        MouseEventKind::Move(MouseMoveData {
            x: pos.x,
            y: pos.y,
            delta_x: 0.0,
            delta_y: 0.0,
        }),
        ts,
    );
    embedded_frame(app, state);
}

fn button_at_pos(
    app: &mut Application,
    state: &mut SliderState<f32>,
    pos: Vec2,
    down: bool,
    ts: u64,
) {
    let data = MouseButtonData {
        button: MouseButton::Left,
        x: pos.x,
        y: pos.y,
        click_count: 1,
    };
    let kind = if down {
        MouseEventKind::ButtonDown(data)
    } else {
        MouseEventKind::ButtonUp(data)
    };
    push_mouse_event(app, kind, ts);
    embedded_frame(app, state);
}

fn check_embedded_hidpi_slider(case: HiDpiSliderCase) {
    let scale_x = case.ui_scale * case.pixel_aspect;
    let scale_y = case.ui_scale;
    let settings =
        EmbeddedSettings::new(900, 300).with_scale(case.ui_scale, case.ui_scale, case.pixel_aspect);
    let mut app = Application::embedded(settings).expect("embedded flowi");

    let mut state = SliderState {
        id: case.id,
        value: 50.0_f32,
        min: 0.0,
        max: 100.0,
        step: 0.0,
        logarithmic: false,
        auto_focus: false,
        row_x: 0.0,
        row_y: 0.0,
        row_w: 0.0,
        row_h: 0.0,
    };
    for _ in 0..3 {
        embedded_frame(&mut app, &mut state);
    }
    assert!(
        state.row_w > 100.0,
        "expected laid-out slider row, got w={}",
        state.row_w
    );

    let half_thumb = 12.0;
    let usable = state.row_w - 24.0;
    let cy = (state.row_y + state.row_h * 0.5) * scale_y;
    let center = Vec2 {
        x: (state.row_x + state.row_w * 0.5) * scale_x,
        y: cy,
    };
    let target_25 = Vec2 {
        x: (state.row_x + half_thumb + usable * 0.25) * scale_x,
        y: cy,
    };
    let target_75 = Vec2 {
        x: (state.row_x + half_thumb + usable * 0.75) * scale_x,
        y: cy,
    };

    drag_to_pos(&mut app, &mut state, center, 1);
    drag_to_pos(&mut app, &mut state, center, 2);
    button_at_pos(&mut app, &mut state, center, true, 3);

    drag_to_pos(&mut app, &mut state, target_25, 4);
    assert!(
        (state.value - 25.0).abs() < 0.5,
        "ui_scale={} pixel_aspect={} drag to 25% got {}",
        case.ui_scale,
        case.pixel_aspect,
        state.value
    );

    drag_to_pos(&mut app, &mut state, target_75, 5);
    assert!(
        (state.value - 75.0).abs() < 0.5,
        "ui_scale={} pixel_aspect={} drag to 75% got {}",
        case.ui_scale,
        case.pixel_aspect,
        state.value
    );

    button_at_pos(&mut app, &mut state, target_75, false, 6);
}

#[test]
fn embedded_slider_hidpi_and_pixel_aspect_pointer_mapping() {
    let _guard = APP_LOCK.lock().unwrap_or_else(|e| e.into_inner());
    check_embedded_hidpi_slider(HiDpiSliderCase {
        id: "hidpi_slider_2x",
        ui_scale: 2.0,
        pixel_aspect: 1.0,
    });
    check_embedded_hidpi_slider(HiDpiSliderCase {
        id: "hidpi_slider_2x_aspect",
        ui_scale: 2.0,
        pixel_aspect: 1.5,
    });
}
