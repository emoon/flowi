//! Headless integration tests for `DragInt` and `DragIntConfig`.

use std::sync::Mutex;

use flowi::{
    col, element_state, grow, set_focus, Application, Color, DragInt, DragIntConfig, DragIntResult,
    ElementState, EmbeddedSettings, InputEvent, Key, KeyEvent, KeyEventType, KeyModifier, LayoutId,
    MouseButton, MouseButtonData, MouseEventKind, MouseMoveData, RawStr, SafeMouseEvent,
    TextInputEvent, Vec2, WidgetConfig,
};

mod common;

static APP_LOCK: Mutex<()> = Mutex::new(());

const FIELD_ID: &str = "drag_int_field";

struct Probe {
    value: i32,
    min: i32,
    max: i32,
    step: i32,
    show_fill: bool,
    disabled: bool,
    visible: bool,
    set_focus: bool,
    last: Option<DragIntResult>,
    rect: ElementState,
}

impl Probe {
    fn new(value: i32, min: i32, max: i32) -> Self {
        Self {
            value,
            min,
            max,
            step: 1,
            show_fill: false,
            disabled: false,
            visible: true,
            set_focus: false,
            last: None,
            rect: ElementState::default(),
        }
    }

    fn res(&self) -> DragIntResult {
        self.last.expect("DragInt should have run")
    }
}

fn frame(p: &mut Probe) {
    if p.set_focus {
        set_focus(LayoutId::from(FIELD_ID));
        p.set_focus = false;
    }
    col! { width: grow!(), height: grow!(), color: [0, 0, 0] {
        if p.visible {
            p.last = Some(DragInt::new(
                "Tempo",
                &mut p.value,
                p.min,
                p.max,
                DragIntConfig {
                    format: "%d bpm",
                    step: p.step,
                    show_fill: p.show_fill,
                    disabled: p.disabled,
                    width: 200.0,
                    height: 32.0,
                    fill_color: Color { r: 40, g: 160, b: 90, a: 255 },
                    widget: WidgetConfig {
                        id_override: FIELD_ID,
                        ..Default::default()
                    },
                    ..Default::default()
                },
            ));
        }
    }}
    p.rect = element_state(FIELD_ID);
}

struct DragGesture {
    pos: (i32, i32),
    dx: f32,
}

fn begin_drag(app: &mut Application, p: &mut Probe, gesture: DragGesture) {
    app.inject_mouse_move(gesture.pos.0, gesture.pos.1);
    common::tick_n(app, p, frame, 3, "hover");
    app.inject_mouse_button(MouseButton::Left, true);
    assert!(app.tick(p, frame), "drag press tick");
    app.inject_mouse_delta(gesture.dx, 0.0);
    assert!(app.tick(p, frame), "drag latch tick");
}

#[test]
fn drag_scrubbing_shift_scaling_and_commit_cancel_signals() {
    let _guard = APP_LOCK.lock().unwrap_or_else(|e| e.into_inner());
    let mut app = Application::new(320, 160, true);
    let mut p = Probe::new(100, 40, 240);

    common::tick_n(&mut app, &mut p, frame, 2, "settle");
    let (cx, cy) = common::center(p.rect);

    begin_drag(
        &mut app,
        &mut p,
        DragGesture {
            pos: (cx, cy),
            dx: 10.0,
        },
    );
    assert_eq!(p.value, 110);
    assert!(p.res().changed && !p.res().committed && p.res().signal.dragging);
    assert!(app.headless_relative_mouse_mode());

    // Shift default 0.1x fine scrub.
    app.inject_key(Key::Left_Shift, true);
    app.inject_mouse_delta(30.0, 0.0);
    assert!(app.tick(&mut p, frame), "fine scrub tick");
    assert_eq!(p.value, 113);
    app.inject_key(Key::Left_Shift, false);

    // Release commits and warps back to press point.
    app.inject_mouse_button(MouseButton::Left, false);
    assert!(app.tick(&mut p, frame), "release tick");
    assert!(p.res().committed && !p.res().cancelled && !p.res().signal.dragging);
    assert!(!p.res().signal.submitted);
    assert!(!app.headless_relative_mouse_mode());
    let warp = app.headless_last_warp();
    assert!((warp.x - cx as f32).abs() < 1e-3);
    assert!((warp.y - cy as f32).abs() < 1e-3);

    // Escape during drag reverts value and sets cancelled.
    begin_drag(
        &mut app,
        &mut p,
        DragGesture {
            pos: (cx, cy),
            dx: 20.0,
        },
    );
    assert_eq!(p.value, 133);
    app.inject_key(Key::Escape, true);
    assert!(app.tick(&mut p, frame), "drag cancel tick");
    assert_eq!(p.value, 113);
    assert!(p.res().cancelled && !p.res().committed && !p.res().signal.cancelled);
    assert!(!app.headless_relative_mouse_mode());
    app.inject_key(Key::Escape, false);
    app.inject_mouse_button(MouseButton::Left, false);
    assert!(app.tick(&mut p, frame), "post cancel tick");
}

#[test]
fn steppers_keyboard_stepping_and_clamping() {
    let _guard = APP_LOCK.lock().unwrap_or_else(|e| e.into_inner());
    let mut app = Application::new(320, 160, true);
    let mut p = Probe::new(250, 90, 110);
    p.step = 5;
    p.show_fill = true;

    // First-frame initial clamp reports changed; following unchanged frame does not.
    assert!(app.tick(&mut p, frame), "initial clamp tick");
    assert_eq!(p.value, 110);
    assert!(p.res().changed, "initial clamp must report changed");
    assert!(app.tick(&mut p, frame), "post clamp tick");
    assert!(!p.res().changed, "unchanged frame must not report changed");

    p.value = 100;
    assert!(app.tick(&mut p, frame), "reset settle tick");
    let cy = common::center(p.rect).1;
    let left_x = (p.rect.pos.x + 8.0) as i32;
    let right_x = (p.rect.pos.x + p.rect.size.x - 8.0) as i32;

    common::click_at(&mut app, &mut p, frame, left_x, cy);
    assert_eq!(p.value, 95);
    assert!(p.res().changed && p.res().committed && !p.res().editing);

    common::click_at(&mut app, &mut p, frame, right_x, cy);
    assert_eq!(p.value, 100);
    assert!(p.res().changed && p.res().committed);

    // Focus and step with Up/Down, clamped to [90, 110].
    p.set_focus = true;
    common::tick_n(&mut app, &mut p, frame, 3, "focus");
    assert!(p.res().signal.focused);

    app.inject_key(Key::Up, true);
    assert!(app.tick(&mut p, frame), "up tick");
    assert_eq!(p.value, 105);
    assert!(p.res().changed && p.res().committed);
    app.inject_key(Key::Up, false);
    assert!(app.tick(&mut p, frame), "up release");

    app.inject_key(Key::Left_Shift, true);
    app.inject_key(Key::Up, true);
    assert!(app.tick(&mut p, frame), "shift up clamp tick");
    assert_eq!(p.value, 110, "Shift+Up must clamp to max");
    app.inject_key(Key::Up, false);
    app.inject_key(Key::Left_Shift, false);
    assert!(app.tick(&mut p, frame), "shift up release");

    app.inject_key(Key::Down, true);
    assert!(app.tick(&mut p, frame), "down tick");
    assert_eq!(p.value, 105);
    app.inject_key(Key::Down, false);
    assert!(app.tick(&mut p, frame), "down release");
}

fn emb_mouse_move(pos: Vec2) -> InputEvent<'static> {
    InputEvent::Mouse(SafeMouseEvent {
        kind: MouseEventKind::Move(MouseMoveData {
            x: pos.x,
            y: pos.y,
            delta_x: 0.0,
            delta_y: 0.0,
        }),
        timestamp: 0,
    })
}

fn emb_mouse_btn(kind: MouseEventKind) -> InputEvent<'static> {
    InputEvent::Mouse(SafeMouseEvent { kind, timestamp: 0 })
}

fn emb_btn_data(pos: Vec2) -> MouseButtonData {
    MouseButtonData {
        button: MouseButton::Left,
        x: pos.x,
        y: pos.y,
        click_count: 1,
    }
}

fn emb_key(key: Key, event_type: KeyEventType) -> InputEvent<'static> {
    InputEvent::Key(KeyEvent {
        r#type: event_type,
        key,
        modifiers: KeyModifier::empty(),
        repeat: false,
        timestamp: 0,
    })
}

fn emb_tick(app: &mut Application, p: &mut Probe) {
    app.begin_frame(1.0 / 60.0);
    frame(p);
    app.end_frame();
}

fn emb_click(app: &mut Application, p: &mut Probe, pos: Vec2) {
    app.push_input(emb_mouse_move(pos));
    for _ in 0..3 {
        emb_tick(app, p);
    }
    app.push_input(emb_mouse_btn(MouseEventKind::ButtonDown(emb_btn_data(pos))));
    emb_tick(app, p);
    app.push_input(emb_mouse_btn(MouseEventKind::ButtonUp(emb_btn_data(pos))));
    emb_tick(app, p);
}

#[test]
fn inline_edit_commit_and_escape_revert() {
    let _guard = APP_LOCK.lock().unwrap_or_else(|e| e.into_inner());
    let mut app =
        Application::embedded(EmbeddedSettings::new(320, 160)).expect("embedded flowi app");
    let mut p = Probe::new(100, 0, 200);
    p.step = 5;

    app.push_input(emb_mouse_move(Vec2::new(300.0, 140.0)));
    emb_tick(&mut app, &mut p);
    emb_tick(&mut app, &mut p);
    let center = Vec2::new(
        p.rect.pos.x + p.rect.size.x * 0.5,
        p.rect.pos.y + p.rect.size.y * 0.5,
    );

    // Click to edit -> type "142" -> Enter snaps to 140 and commits.
    emb_click(&mut app, &mut p, center);
    assert!(p.res().editing);
    emb_tick(&mut app, &mut p);

    app.push_input(InputEvent::TextInput(TextInputEvent {
        text: RawStr::borrow("142"),
        timestamp: 0,
    }));
    emb_tick(&mut app, &mut p);
    assert_eq!(p.value, 100, "value unchanged until commit");

    app.push_input(emb_key(Key::Enter, KeyEventType::Down));
    emb_tick(&mut app, &mut p);
    assert_eq!(p.value, 140);
    assert!(p.res().changed && p.res().committed && !p.res().editing);
    app.push_input(emb_key(Key::Enter, KeyEventType::Up));
    emb_tick(&mut app, &mut p);

    // Re-enter edit -> type "12" -> Escape reverts to 140 and cancels.
    emb_click(&mut app, &mut p, center);
    emb_tick(&mut app, &mut p);
    app.push_input(InputEvent::TextInput(TextInputEvent {
        text: RawStr::borrow("12"),
        timestamp: 0,
    }));
    emb_tick(&mut app, &mut p);

    app.push_input(emb_key(Key::Escape, KeyEventType::Down));
    emb_tick(&mut app, &mut p);
    assert_eq!(p.value, 140);
    assert!(p.res().cancelled && !p.res().committed && !p.res().changed && !p.res().editing);
    app.push_input(emb_key(Key::Escape, KeyEventType::Up));
    emb_tick(&mut app, &mut p);
}

#[test]
fn teardown_during_active_drag_cleans_up_capture_and_app_drop() {
    let _guard = APP_LOCK.lock().unwrap_or_else(|e| e.into_inner());
    {
        let mut app = Application::new(320, 160, true);
        let mut p = Probe::new(50, 0, 100);
        common::tick_n(&mut app, &mut p, frame, 2, "settle");
        let pos = common::center(p.rect);

        // Hide widget during active drag -> releases relative mode immediately.
        begin_drag(&mut app, &mut p, DragGesture { pos, dx: 10.0 });
        assert!(app.headless_relative_mouse_mode());
        p.visible = false;
        assert!(app.tick(&mut p, frame), "hidden widget tick");
        assert!(
            !app.headless_relative_mouse_mode(),
            "hiding widget mid-drag must release relative mouse mode"
        );

        app.inject_mouse_button(MouseButton::Left, false);
        p.visible = true;
        common::tick_n(&mut app, &mut p, frame, 2, "restore");

        // Drop Application directly while actively dragging.
        begin_drag(&mut app, &mut p, DragGesture { pos, dx: 10.0 });
        assert!(app.headless_relative_mouse_mode());
    }

    // Creating a fresh Application afterwards must work cleanly with relative mode off.
    let mut app2 = Application::new(320, 160, true);
    let mut p2 = Probe::new(10, 0, 100);
    assert!(app2.tick(&mut p2, frame), "fresh app tick after teardown");
    assert!(!app2.headless_relative_mouse_mode());
}

#[test]
#[should_panic(expected = "requires an active UI frame")]
fn drag_int_panics_without_active_frame() {
    let _guard = APP_LOCK.lock().unwrap_or_else(|e| e.into_inner());
    let mut v = 0;
    let _ = DragInt::new("NoApp", &mut v, 0, 10, DragIntConfig::default());
}

#[test]
#[should_panic(expected = "requires an active UI frame")]
fn drag_int_panics_between_frames() {
    let _guard = APP_LOCK.lock().unwrap_or_else(|e| e.into_inner());
    let _app = Application::embedded(EmbeddedSettings::new(320, 160)).expect("embedded flowi app");
    let mut v = 0;
    let _ = DragInt::new("BetweenFrames", &mut v, 0, 10, DragIntConfig::default());
}

#[test]
fn drag_int_rejects_worker_thread_during_open_frame() {
    let _guard = APP_LOCK.lock().unwrap_or_else(|e| e.into_inner());
    let mut app =
        Application::embedded(EmbeddedSettings::new(320, 160)).expect("embedded flowi app");
    app.begin_frame(1.0 / 60.0);
    let worker = std::thread::spawn(|| {
        let mut v = 0;
        let _ = DragInt::new("Worker", &mut v, 0, 10, DragIntConfig::default());
    });
    assert!(
        worker.join().is_err(),
        "DragInt::new on a worker thread must panic"
    );
    app.end_frame();
}

#[test]
fn disabled_suppresses_edits_and_releases_active_drag() {
    let _guard = APP_LOCK.lock().unwrap_or_else(|e| e.into_inner());
    let mut app = Application::new(320, 160, true);
    let mut p = Probe::new(50, 0, 100);
    p.step = 5;
    p.disabled = true;

    common::tick_n(&mut app, &mut p, frame, 2, "settle disabled");
    let pos = common::center(p.rect);
    let left_x = (p.rect.pos.x + 8.0) as i32;

    begin_drag(&mut app, &mut p, DragGesture { pos, dx: 20.0 });
    let r = p.res();
    assert_eq!(
        (
            p.value,
            r.changed,
            r.committed,
            r.signal.dragging,
            r.signal.hovered,
            app.headless_relative_mouse_mode(),
        ),
        (50, false, false, false, false, false),
    );
    app.inject_mouse_button(MouseButton::Left, false);
    assert!(app.tick(&mut p, frame), "disabled release tick");

    common::click_at(&mut app, &mut p, frame, left_x, pos.1);
    assert_eq!((p.value, p.res().editing), (50, false));

    p.set_focus = true;
    common::tick_n(&mut app, &mut p, frame, 2, "disabled focus attempt");
    app.inject_key(Key::Up, true);
    assert!(app.tick(&mut p, frame), "disabled up tick");
    app.inject_key(Key::Up, false);
    assert_eq!((p.value, p.res().signal.focused), (50, false));

    p.disabled = false;
    common::tick_n(&mut app, &mut p, frame, 2, "re-enable");
    begin_drag(&mut app, &mut p, DragGesture { pos, dx: 10.0 });
    assert_eq!((p.value, app.headless_relative_mouse_mode()), (60, true));

    p.disabled = true;
    app.inject_mouse_delta(15.0, 0.0);
    assert!(app.tick(&mut p, frame), "disable mid-drag tick");
    assert_eq!(
        (
            p.value,
            p.res().signal.dragging,
            app.headless_relative_mouse_mode()
        ),
        (60, false, false),
    );
    app.inject_mouse_button(MouseButton::Left, false);
    assert!(app.tick(&mut p, frame), "post-disable release tick");
}

fn emb_inline_submit(app: &mut Application, p: &mut Probe, pos: Vec2, text: &str) {
    emb_click(app, p, pos);
    emb_tick(app, p);
    app.push_input(InputEvent::TextInput(TextInputEvent {
        text: RawStr::borrow(text),
        timestamp: 0,
    }));
    emb_tick(app, p);
    app.push_input(emb_key(Key::Enter, KeyEventType::Down));
    emb_tick(app, p);
    app.push_input(emb_key(Key::Enter, KeyEventType::Up));
    emb_tick(app, p);
}

#[test]
fn off_grid_max_step_down_and_negative_midpoint_rounding() {
    let _guard = APP_LOCK.lock().unwrap_or_else(|e| e.into_inner());
    let mut app =
        Application::embedded(EmbeddedSettings::new(320, 160)).expect("embedded flowi app");
    let mut p = Probe::new(100, 0, 100);
    p.step = 16;

    app.push_input(emb_mouse_move(Vec2::new(300.0, 140.0)));
    emb_tick(&mut app, &mut p);
    emb_tick(&mut app, &mut p);

    let center = Vec2::new(
        p.rect.pos.x + p.rect.size.x * 0.5,
        p.rect.pos.y + p.rect.size.y * 0.5,
    );
    let left_stepper = Vec2::new(p.rect.pos.x + 8.0, center.y);

    emb_click(&mut app, &mut p, left_stepper);
    assert_eq!(p.value, 96, "step down from off-grid max 100 lands on 96");
    assert!(p.res().changed && p.res().committed);

    emb_click(&mut app, &mut p, left_stepper);
    assert_eq!(p.value, 80, "second step down lands on 80");

    p.min = -64;
    p.max = 64;
    p.step = 2;
    p.value = 0;
    emb_tick(&mut app, &mut p);

    emb_inline_submit(&mut app, &mut p, center, "-15");
    assert_eq!(p.value, -16, "-15 midpoint snaps away from zero to -16");

    emb_inline_submit(&mut app, &mut p, center, "15");
    assert_eq!(p.value, 16, "+15 midpoint snaps away from zero to +16");
}
