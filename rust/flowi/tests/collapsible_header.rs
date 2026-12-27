use std::sync::Mutex;

use flowi::{
    col, grow, Application, CollapsibleHeader, CollapsibleHeaderConfig, EmbeddedSettings, Icon,
    ImageHandle, InputEvent, Key, KeyEvent, KeyEventType, KeyModifier, LayoutId, MouseButton,
    MouseButtonData, MouseEventKind, MouseMoveData, SafeMouseEvent, Signal, Vec2, WidgetConfig,
};

static APP_LOCK: Mutex<()> = Mutex::new(());

fn mouse_move(pos: Vec2) -> InputEvent<'static> {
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

fn mouse_btn(kind: MouseEventKind) -> InputEvent<'static> {
    InputEvent::Mouse(SafeMouseEvent { kind, timestamp: 0 })
}

fn btn_data(pos: Vec2) -> MouseButtonData {
    MouseButtonData {
        button: MouseButton::Left,
        x: pos.x,
        y: pos.y,
        click_count: 1,
    }
}

fn key_event(key: Key, event_type: KeyEventType) -> InputEvent<'static> {
    InputEvent::Key(KeyEvent {
        r#type: event_type,
        key,
        modifiers: KeyModifier::empty(),
        repeat: false,
        timestamp: 0,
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

struct HeaderStep {
    expanded: bool,
    set_focus: bool,
}

fn run_header(app: &mut Application, step: HeaderStep) -> Signal {
    let sig;
    app.begin_frame(1.0 / 60.0);
    if step.set_focus {
        flowi::set_focus(LayoutId::from("details_header"));
    }
    col! { width: grow!(), height: grow!() {
        sig = CollapsibleHeader::new(
            "Details",
            step.expanded,
            CollapsibleHeaderConfig {
                widget: WidgetConfig {
                    id_override: "details_header",
                    ..WidgetConfig::default()
                },
                ..CollapsibleHeaderConfig::default()
            },
        );
    }}
    app.end_frame();
    sig
}

#[test]
fn icon_chevron_right_is_exposed_alongside_chevron_down() {
    let _guard = APP_LOCK
        .lock()
        .unwrap_or_else(std::sync::PoisonError::into_inner);
    let mut app =
        Application::embedded(EmbeddedSettings::new(160, 120)).expect("embedded flowi app");

    assert_ne!(
        flowi::abi::Icon::ChevronRight,
        flowi::abi::Icon::ChevronDown,
        "ChevronRight must be a distinct built-in icon variant"
    );

    app.begin_frame(1.0 / 60.0);
    // Before Icon::load, both chevron icons return the invalid handle rather than panicking.
    assert_eq!(
        Icon::get(flowi::abi::Icon::ChevronRight),
        ImageHandle::INVALID
    );
    assert_eq!(
        Icon::get(flowi::abi::Icon::ChevronDown),
        ImageHandle::INVALID
    );
    col! { width: grow!(), height: grow!() {} }
    app.end_frame();
}

#[test]
fn collapsible_header_renders_chevron_states_and_toggles_by_click_and_keyboard() {
    let _guard = APP_LOCK
        .lock()
        .unwrap_or_else(std::sync::PoisonError::into_inner);
    let mut app =
        Application::embedded(EmbeddedSettings::new(320, 160)).expect("embedded flowi app");
    let away = Vec2::new(300.0, 140.0);
    let on_row = Vec2::new(24.0, 16.0);

    // Frame 1: collapsed at rest.
    app.push_input(mouse_move(away));
    let rest_sig = run_header(
        &mut app,
        HeaderStep {
            expanded: false,
            set_focus: false,
        },
    );
    assert!(!rest_sig.hovered && !rest_sig.clicked);
    let collapsed_pixels = capture_pixels(&mut app);

    // Frame 2: expanded at rest must render a different chevron.
    let _ = run_header(
        &mut app,
        HeaderStep {
            expanded: true,
            set_focus: false,
        },
    );
    let expanded_pixels = capture_pixels(&mut app);
    assert_ne!(
        collapsed_pixels, expanded_pixels,
        "collapsed and expanded chevron states must differ"
    );

    // Hover over the header row (hover -> hot_id -> state.hot propagates across 2 frames).
    let _ = run_header(
        &mut app,
        HeaderStep {
            expanded: false,
            set_focus: false,
        },
    );
    app.push_input(mouse_move(on_row));
    let _ = run_header(
        &mut app,
        HeaderStep {
            expanded: false,
            set_focus: false,
        },
    );
    let _ = run_header(
        &mut app,
        HeaderStep {
            expanded: false,
            set_focus: false,
        },
    );
    let hover_sig = run_header(
        &mut app,
        HeaderStep {
            expanded: false,
            set_focus: false,
        },
    );
    assert!(
        hover_sig.hovered,
        "moving pointer over header row must report hovered"
    );
    assert_ne!(
        collapsed_pixels,
        capture_pixels(&mut app),
        "hovered header row must show visual feedback"
    );

    // Click toggles collapsed -> expanded.
    let mut expanded = false;
    app.push_input(mouse_btn(MouseEventKind::ButtonDown(btn_data(on_row))));
    assert!(
        run_header(
            &mut app,
            HeaderStep {
                expanded,
                set_focus: false
            }
        )
        .pressed
    );

    app.push_input(mouse_btn(MouseEventKind::ButtonUp(btn_data(on_row))));
    let click_sig = run_header(
        &mut app,
        HeaderStep {
            expanded,
            set_focus: false,
        },
    );
    assert!(
        click_sig.clicked,
        "releasing pointer on header row must toggle it"
    );
    expanded = !expanded;

    // Move pointer away, focus the header, and toggle back with Space.
    app.push_input(mouse_move(away));
    let _ = run_header(
        &mut app,
        HeaderStep {
            expanded,
            set_focus: true,
        },
    );
    assert!(
        run_header(
            &mut app,
            HeaderStep {
                expanded,
                set_focus: false
            }
        )
        .focused
    );

    app.push_input(key_event(Key::Space, KeyEventType::Down));
    let kb_sig = run_header(
        &mut app,
        HeaderStep {
            expanded,
            set_focus: false,
        },
    );
    app.push_input(key_event(Key::Space, KeyEventType::Up));
    assert!(
        kb_sig.activated && kb_sig.clicked,
        "Space on focused header must activate and toggle it"
    );
}

#[test]
#[should_panic(expected = "requires an active UI frame")]
fn collapsible_header_panics_without_active_frame() {
    let _guard = APP_LOCK
        .lock()
        .unwrap_or_else(std::sync::PoisonError::into_inner);
    let _ = CollapsibleHeader::new("NoApp", false, CollapsibleHeaderConfig::default());
}

#[test]
#[should_panic(expected = "requires an active UI frame")]
fn collapsible_header_panics_between_frames() {
    let _guard = APP_LOCK
        .lock()
        .unwrap_or_else(std::sync::PoisonError::into_inner);
    let _app = Application::embedded(EmbeddedSettings::new(320, 160)).expect("embedded flowi app");
    let _ = CollapsibleHeader::new("BetweenFrames", false, CollapsibleHeaderConfig::default());
}

#[test]
fn collapsible_header_rejects_worker_thread_during_open_frame() {
    let _guard = APP_LOCK
        .lock()
        .unwrap_or_else(std::sync::PoisonError::into_inner);
    let mut app =
        Application::embedded(EmbeddedSettings::new(320, 160)).expect("embedded flowi app");
    app.begin_frame(1.0 / 60.0);
    let worker = std::thread::spawn(|| {
        let _ = CollapsibleHeader::new("WorkerThread", false, CollapsibleHeaderConfig::default());
    });
    assert!(
        worker.join().is_err(),
        "CollapsibleHeader::new on a worker thread must panic"
    );
    app.end_frame();
}
