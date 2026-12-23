//! Regression tests for `Popup::active_scope_id`, `Popup::closed_scope_id`, `Popup::close_scope`,
//! and `UiInput::viewport_size`.

use std::sync::Mutex;

use flowi::{
    col, element_id, fixed, Application, EmbeddedSettings, Menu, MenuConfig, Popup, PopupConfig,
    UiInput,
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
