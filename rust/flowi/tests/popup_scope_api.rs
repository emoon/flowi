//! Regression tests for `Popup::active_scope_id`, `Popup::closed_scope_id`, `Popup::close_scope`,
//! and `UiInput::viewport_size`.

use std::panic::catch_unwind;
use std::sync::Mutex;

use flowi::{
    col, element_id, element_state, fixed, Application, Button, ElementId, EmbeddedSettings,
    InputEvent, Menu, MenuConfig, Modal, ModalScope, MouseButton, MouseButtonData, MouseEventKind,
    MouseMoveData, Popup, PopupConfig, SafeMouseEvent, UiInput, WidgetConfig,
};

static APP_LOCK: Mutex<()> = Mutex::new(());

fn lock_app() -> std::sync::MutexGuard<'static, ()> {
    APP_LOCK.lock().unwrap_or_else(|e| e.into_inner())
}

#[test]
fn popup_close_scope_handles_match_mismatch_and_reset() {
    let _guard = lock_app();
    let mut app = Application::embedded(EmbeddedSettings::new(640, 360).with_scale(2.0, 2.0, 1.0))
        .expect("embedded flowi");

    // Frame 1: viewport size (logical px at 2x scale) and open popup.
    app.begin_frame(1.0 / 60.0);
    let vp = UiInput::viewport_size();
    assert!(
        (vp.x - 320.0).abs() < 1e-3 && (vp.y - 180.0).abs() < 1e-3,
        "expected logical viewport_size (320, 180), got ({}, {})",
        vp.x,
        vp.y
    );
    assert_eq!(Popup::active_scope_id().0, 0);
    assert_eq!(Popup::closed_scope_id().0, 0);
    let anchor = element_id("test_anchor", 0);
    col! { "test_anchor", width: fixed!(40.0), height: fixed!(20.0) {} }
    {
        let _scope = Popup::begin("test_anchor", PopupConfig::default());
        assert_eq!(Popup::active_scope_id().0, anchor.0);
        // Mismatched id must not close the active popup.
        Popup::close_scope("wrong_anchor");
        assert_eq!(Popup::active_scope_id().0, anchor.0);
        assert!(!Popup::was_closed());
    }
    app.end_frame();

    // Frame 2: matching close_scope closes the popup and reports its scope id.
    app.begin_frame(1.0 / 60.0);
    Popup::close_scope("test_anchor");
    assert!(Popup::was_closed());
    assert_eq!(Popup::closed_scope_id().0, anchor.0);
    assert_eq!(Popup::active_scope_id().0, 0);
    app.end_frame();

    // Between frames: close_scope must remain safe without touching the frame arena.
    Popup::close_scope("test_anchor");

    // Frame 3: closed_scope_id resets at the start of the next frame.
    app.begin_frame(1.0 / 60.0);
    assert!(!Popup::was_closed());
    assert_eq!(Popup::closed_scope_id().0, 0);
    app.end_frame();
}

#[test]
fn popup_close_scope_closes_active_menu_cleanly() {
    let _guard = lock_app();
    let mut app = Application::embedded(EmbeddedSettings::new(640, 360)).expect("embedded flowi");

    let menu_scope = element_id("ctx_menu", 0);

    // Frame 1: open menu.
    app.begin_frame(1.0 / 60.0);
    Menu::open("ctx_menu", flowi::Vec2 { x: 10.0, y: 10.0 });
    if Menu::begin("ctx_menu", MenuConfig::default()) {
        let _ = UiInput::get_scale();
        Menu::end();
    }
    assert!(Menu::is_open("ctx_menu"));
    assert_eq!(Popup::active_scope_id().0, menu_scope.0);
    app.end_frame();

    // Frame 2: close via Popup::close_scope and ensure the menu chain is actually closed.
    app.begin_frame(1.0 / 60.0);
    Popup::close_scope("ctx_menu");
    assert!(Popup::was_closed());
    assert_eq!(Popup::closed_scope_id().0, menu_scope.0);
    assert_eq!(Popup::active_scope_id().0, 0);
    assert!(!Menu::is_open("ctx_menu"));
    app.end_frame();

    // Frame 3: closed_scope_id resets.
    app.begin_frame(1.0 / 60.0);
    assert_eq!(Popup::closed_scope_id().0, 0);
    assert!(!Menu::is_open("ctx_menu"));
    app.end_frame();
}

#[test]
fn modal_layout_id_and_raii_scope_guard() {
    let _guard = lock_app();
    let mut app = Application::embedded(EmbeddedSettings::new(320, 240)).expect("embedded flowi");

    // Empty LayoutId with zero seed is a no-op.
    app.begin_frame(1.0 / 60.0);
    Modal::begin_frame("");
    {
        let _noop: ModalScope = Modal::begin("");
        assert_eq!(Popup::active_scope_id(), ElementId::INVALID);
    }
    assert_eq!(Popup::active_scope_id(), ElementId::INVALID);
    app.end_frame();

    // Seeded LayoutId arms the modal scope, RAII guard ends content scope on drop, close clears it.
    let modal_id = ("settings_modal", 3i32);
    let expected = element_id("settings_modal", 3);

    app.begin_frame(1.0 / 60.0);
    Modal::begin_frame(modal_id);
    assert_eq!(Popup::active_scope_id(), expected);
    {
        let _scope: ModalScope = Modal::begin(modal_id);
        let _ = Button::new("Inside", WidgetConfig::default());
    }
    assert_eq!(
        Popup::active_scope_id(),
        expected,
        "dropping ModalScope ends content scoping without closing the modal"
    );
    let explicit: ModalScope = Modal::begin(modal_id);
    Modal::end(explicit);
    Modal::close();
    assert_eq!(Popup::active_scope_id(), ElementId::INVALID);
    app.end_frame();
}

fn mouse_move(x: f32, y: f32) -> InputEvent<'static> {
    InputEvent::Mouse(SafeMouseEvent {
        kind: MouseEventKind::Move(MouseMoveData {
            x,
            y,
            delta_x: 0.0,
            delta_y: 0.0,
        }),
        timestamp: 0,
    })
}

fn mouse_btn(x: f32, y: f32, button: MouseButton, down: bool) -> InputEvent<'static> {
    let data = MouseButtonData {
        button,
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
        timestamp: 0,
    })
}

fn click_modal_button(
    app: &mut Application,
    modal_id: (&str, i32),
    label: &str,
    mut on_open: impl FnMut(),
) -> bool {
    let mut clicked = false;
    let mut pump = |app: &mut Application| {
        app.begin_frame(1.0 / 60.0);
        Modal::begin_frame(modal_id);
        let _scope = Modal::begin(modal_id);
        on_open();
        let sig = Button::new(label, WidgetConfig::default());
        clicked |= sig.clicked;
        let rect = element_state(label);
        app.end_frame();
        rect
    };

    let mut rect = pump(app);
    for _ in 0..2 {
        rect = pump(app);
    }
    assert!(rect.found && rect.size.x > 0.0);
    let cx = rect.pos.x + rect.size.x * 0.5;
    let cy = rect.pos.y + rect.size.y * 0.5;
    app.push_input(mouse_move(cx, cy));
    let _ = pump(app);
    app.push_input(mouse_btn(cx, cy, MouseButton::Left, true));
    let _ = pump(app);
    app.push_input(mouse_btn(cx, cy, MouseButton::Left, false));
    let _ = pump(app);
    Modal::close();
    clicked
}

#[test]
fn modal_empty_guard_preserves_outer_scope_and_stale_guards_are_safe() {
    let _guard = lock_app();

    // Without a live Application, begin_frame/begin panic cleanly and close is a safe no-op.
    assert!(catch_unwind(|| Modal::begin_frame("no_app")).is_err());
    assert!(catch_unwind(|| {
        let _ = Modal::begin("no_app");
    })
    .is_err());
    Modal::close();

    let mut app = Application::embedded(EmbeddedSettings::new(320, 240)).expect("embedded flowi");

    // Without an open frame, begin_frame and begin panic cleanly instead of touching C frame arena.
    assert!(catch_unwind(|| Modal::begin_frame("closed_frame")).is_err());
    assert!(catch_unwind(|| {
        let _ = Modal::begin("closed_frame");
    })
    .is_err());
    assert!(catch_unwind(|| {
        let _ = Modal::begin("");
    })
    .is_err());

    // Dropping an empty-id ModalScope inside an active modal must not clear the outer content scope.
    let clicked_after_noop = click_modal_button(&mut app, ("outer_modal", 1), "AfterNoop", || {
        drop(Modal::begin(""));
    });
    assert!(
        clicked_after_noop,
        "button after dropping empty ModalScope must still receive clicks inside outer modal"
    );

    // A stale ModalScope carried into a later frame must not close the new frame's modal content scope.
    app.begin_frame(1.0 / 60.0);
    let stale_for_next_frame = Modal::begin(("stale_modal", 1i32));
    app.end_frame();
    Modal::close();

    let mut stale_slot = Some(stale_for_next_frame);
    let clicked_after_stale = click_modal_button(&mut app, ("next_modal", 2), "AfterStale", || {
        drop(stale_slot.take());
    });
    assert!(
        clicked_after_stale,
        "dropping a stale ModalScope from a prior frame must not close the current frame's modal"
    );

    // Dropping a ModalScope after end_frame and after Application drop — even while another thread
    // owns a new Application — must discard the expired token cleanly without panicking.
    app.begin_frame(1.0 / 60.0);
    let stale_after_app_drop = Modal::begin(("drop_after_app", 3i32));
    app.end_frame();
    drop(app);

    let (tx_ready, rx_ready) = std::sync::mpsc::channel();
    let (tx_done, rx_done) = std::sync::mpsc::channel();
    let worker = std::thread::spawn(move || {
        let _other_app =
            Application::embedded(EmbeddedSettings::new(160, 120)).expect("other thread flowi");
        tx_ready.send(()).unwrap();
        rx_done.recv().unwrap();
    });
    rx_ready.recv().unwrap();
    drop(stale_after_app_drop);
    tx_done.send(()).unwrap();
    worker.join().unwrap();
}
