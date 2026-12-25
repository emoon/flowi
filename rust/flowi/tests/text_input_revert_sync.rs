//! Headless integration tests for `TextInputConfig::revert_on_cancel`,
//! `TextInputConfig::keep_snapshot_on_submit`, `TextInput::commit_snapshot`,
//! `TextInput::sync_text`, and `TextInput::sync_text_focused`.

use flowi::{col, grow, Application, Key, Signal, TextInput, TextInputConfig};
use std::sync::Mutex;

mod common;

static APP_LOCK: Mutex<()> = Mutex::new(());

struct Probe {
    input: TextInput,
    external: Option<String>,
    sync_focused: bool,
    keep_snapshot_on_submit: bool,
    signal: Option<Signal>,
}

impl Probe {
    fn new(external: Option<&str>) -> Self {
        Self {
            input: TextInput::new(),
            external: external.map(str::to_string),
            sync_focused: false,
            keep_snapshot_on_submit: false,
            signal: None,
        }
    }

    fn sig(&self) -> Signal {
        self.signal.expect("frame should have run")
    }
}

fn frame(p: &mut Probe) {
    if let Some(ext) = &p.external {
        if p.sync_focused {
            p.input.sync_text_focused(ext);
        } else {
            p.input.sync_text(ext);
        }
    }
    col! { width: grow!(), height: grow!() {
        p.signal = Some(p.input.show(
            "Field",
            TextInputConfig {
                revert_on_cancel: true,
                keep_snapshot_on_submit: p.keep_snapshot_on_submit,
                ..Default::default()
            },
        ));
    }}
}

fn focus(app: &mut Application, probe: &mut Probe) {
    probe.input.request_focus(false);
    common::tick_n(app, probe, frame, 3, "focus");
    assert!(probe.sig().focused, "field should have focus");
}

fn tap_key(app: &mut Application, probe: &mut Probe, key: Key) {
    app.inject_key(key, true);
    assert!(app.tick(probe, frame), "key press tick");
    app.inject_key(key, false);
    assert!(app.tick(probe, frame), "key release tick");
}

#[test]
fn revert_on_cancel_restores_buffer_and_clears_focus_on_escape() {
    let _guard = APP_LOCK.lock().unwrap_or_else(|e| e.into_inner());
    let mut app = Application::new(320, 120, true);
    let mut probe = Probe::new(None);

    probe.input.set_text("hello");
    focus(&mut app, &mut probe);

    tap_key(&mut app, &mut probe, Key::Backspace);
    assert_eq!(probe.input.text(), "hell");

    app.inject_key(Key::Escape, true);
    assert!(app.tick(&mut probe, frame), "escape press tick");
    assert!(probe.sig().cancelled, "Escape should report cancelled");
    assert!(
        !probe.sig().focused,
        "Escape with revert_on_cancel should clear focus"
    );
    assert!(
        !probe.sig().text_changed,
        "Escape revert should not report text_changed"
    );
    assert_eq!(
        probe.input.text(),
        "hello",
        "Escape should restore pre-focus text"
    );

    app.inject_key(Key::Escape, false);
    assert!(app.tick(&mut probe, frame), "escape release tick");
    assert!(!probe.sig().focused, "focus should remain cleared");
    assert!(!probe.sig().cancelled, "cancelled is a one-frame edge");
}

#[test]
fn revert_on_cancel_keeps_edit_on_enter_commit() {
    let _guard = APP_LOCK.lock().unwrap_or_else(|e| e.into_inner());
    let mut app = Application::new(320, 120, true);
    let mut probe = Probe::new(None);

    probe.input.set_text("123");
    focus(&mut app, &mut probe);

    tap_key(&mut app, &mut probe, Key::Backspace);
    assert_eq!(probe.input.text(), "12");

    app.inject_key(Key::Enter, true);
    assert!(app.tick(&mut probe, frame), "enter press tick");
    assert!(probe.sig().submitted, "Enter should report submitted");
    assert!(!probe.sig().cancelled, "Enter should not report cancelled");
    assert_eq!(probe.input.text(), "12", "Enter should keep edited text");
}

#[test]
fn sync_text_updates_when_unfocused_and_preserves_focused_edits() {
    let _guard = APP_LOCK.lock().unwrap_or_else(|e| e.into_inner());
    let mut app = Application::new(320, 120, true);
    let mut probe = Probe::new(Some("one"));

    assert!(app.tick(&mut probe, frame), "initial sync tick");
    assert!(!probe.sig().focused);
    assert_eq!(probe.input.text(), "one");

    probe.external = Some("two".to_string());
    assert!(app.tick(&mut probe, frame), "unfocused external sync tick");
    assert_eq!(probe.input.text(), "two");

    focus(&mut app, &mut probe);
    tap_key(&mut app, &mut probe, Key::Backspace);
    assert_eq!(probe.input.text(), "tw");

    // External update while focused must not clobber the user's edit.
    probe.external = Some("three".to_string());
    assert!(app.tick(&mut probe, frame), "focused external update tick");
    assert!(probe.sig().focused);
    assert_eq!(probe.input.text(), "tw");

    // Cancelling releases focus and restores pre-focus text on that frame;
    // the next frame is unfocused so external sync resumes.
    app.inject_key(Key::Escape, true);
    assert!(app.tick(&mut probe, frame), "escape cancel tick");
    assert!(probe.sig().cancelled);
    assert!(!probe.sig().focused);
    assert_eq!(probe.input.text(), "two");

    app.inject_key(Key::Escape, false);
    assert!(app.tick(&mut probe, frame), "post-cancel sync tick");
    assert_eq!(probe.input.text(), "three");

    // Empty external value clears when unfocused.
    probe.external = Some(String::new());
    assert!(app.tick(&mut probe, frame), "empty external sync tick");
    assert_eq!(probe.input.text(), "");
}

#[test]
fn sync_text_panics_outside_frame_after_application_teardown() {
    let _guard = APP_LOCK.lock().unwrap_or_else(|e| e.into_inner());
    let mut probe = Probe::new(None);
    {
        let mut app = Application::new(320, 120, true);
        probe.input.set_text("focused");
        focus(&mut app, &mut probe);
    }
    // Application is dropped while the TextInput still holds `was_focused_last_frame = true`;
    // `sync_text` must panic cleanly via `open_frame_guard` rather than dereferencing null `g_ui_ctx`.
    let result = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
        probe.input.sync_text("after_teardown");
    }));
    assert!(
        result.is_err(),
        "sync_text outside an active frame after Application teardown must panic"
    );

    let focused_result = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
        probe.input.sync_text_focused("after_teardown");
    }));
    assert!(
        focused_result.is_err(),
        "sync_text_focused outside an active frame after Application teardown must panic"
    );
}

#[test]
fn set_text_and_request_focus_rebase_revert_snapshot() {
    let _guard = APP_LOCK.lock().unwrap_or_else(|e| e.into_inner());
    let mut app = Application::new(320, 120, true);
    let mut probe = Probe::new(None);

    probe.input.set_text("0x80");
    focus(&mut app, &mut probe);

    // Focused set_text rebases snapshot so Escape restores "0x82".
    probe.input.set_text("0x82");
    assert!(app.tick(&mut probe, frame), "post set_text tick");
    tap_key(&mut app, &mut probe, Key::Backspace);
    assert_eq!(probe.input.text(), "0x8");

    app.inject_key(Key::Escape, true);
    assert!(app.tick(&mut probe, frame), "escape press tick");
    assert_eq!(probe.input.text(), "0x82");
    app.inject_key(Key::Escape, false);
    assert!(app.tick(&mut probe, frame), "escape release tick");

    // request_focus with new text on an already-focused field rebases snapshot.
    probe.input.set_text("alpha");
    focus(&mut app, &mut probe);
    probe.input.set_text("beta");
    probe.input.request_focus(true);
    assert!(app.tick(&mut probe, frame), "request_focus update tick");
    tap_key(&mut app, &mut probe, Key::Backspace);
    assert_eq!(probe.input.text(), "");

    app.inject_key(Key::Escape, true);
    assert!(
        app.tick(&mut probe, frame),
        "escape after request_focus tick"
    );
    assert_eq!(probe.input.text(), "beta");
}

#[test]
fn sync_text_focused_accepts_external_update_and_preserves_draft_when_unchanged() {
    let _guard = APP_LOCK.lock().unwrap_or_else(|e| e.into_inner());
    let mut app = Application::new(320, 120, true);
    let mut probe = Probe::new(Some("0x80"));
    probe.sync_focused = true;

    assert!(app.tick(&mut probe, frame), "initial sync tick");
    assert_eq!(probe.input.text(), "0x80");

    focus(&mut app, &mut probe);
    tap_key(&mut app, &mut probe, Key::Backspace);
    assert_eq!(probe.input.text(), "0x8");

    // Caller ignores step (external stays "0x80"): in-progress draft is preserved.
    assert!(app.tick(&mut probe, frame), "unchanged external tick");
    assert_eq!(probe.input.text(), "0x8");

    // Caller accepts step (external changes to "0x82"): buffer updates and snapshot rebases.
    probe.external = Some("0x82".to_string());
    assert!(app.tick(&mut probe, frame), "accepted external step tick");
    assert_eq!(probe.input.text(), "0x82");

    tap_key(&mut app, &mut probe, Key::Backspace);
    assert_eq!(probe.input.text(), "0x8");

    app.inject_key(Key::Escape, true);
    assert!(
        app.tick(&mut probe, frame),
        "escape after accepted step tick"
    );
    assert!(probe.sig().cancelled);
    assert_eq!(probe.input.text(), "0x82");
}

#[test]
fn keep_snapshot_on_submit_preserves_snapshot_on_rejected_enter() {
    let _guard = APP_LOCK.lock().unwrap_or_else(|e| e.into_inner());
    let mut app = Application::new(320, 120, true);
    let mut probe = Probe::new(None);
    probe.keep_snapshot_on_submit = true;

    probe.input.set_text("$C0");
    focus(&mut app, &mut probe);

    tap_key(&mut app, &mut probe, Key::Backspace);
    tap_key(&mut app, &mut probe, Key::Backspace);
    assert_eq!(probe.input.text(), "$");

    // Rejected Enter: caller does not call commit_snapshot.
    app.inject_key(Key::Enter, true);
    assert!(app.tick(&mut probe, frame), "rejected enter press tick");
    assert!(probe.sig().submitted);
    app.inject_key(Key::Enter, false);
    assert!(app.tick(&mut probe, frame), "rejected enter release tick");

    app.inject_key(Key::Escape, true);
    assert!(
        app.tick(&mut probe, frame),
        "escape after rejected enter tick"
    );
    assert_eq!(probe.input.text(), "$C0");
    app.inject_key(Key::Escape, false);
    assert!(app.tick(&mut probe, frame), "escape release tick");

    // Accepted Enter: caller calls commit_snapshot.
    focus(&mut app, &mut probe);
    tap_key(&mut app, &mut probe, Key::Backspace);
    assert_eq!(probe.input.text(), "$C");

    app.inject_key(Key::Enter, true);
    assert!(app.tick(&mut probe, frame), "accepted enter press tick");
    assert!(probe.sig().submitted);
    probe.input.commit_snapshot();
    app.inject_key(Key::Enter, false);
    assert!(app.tick(&mut probe, frame), "accepted enter release tick");

    tap_key(&mut app, &mut probe, Key::Backspace);
    assert_eq!(probe.input.text(), "$");

    app.inject_key(Key::Escape, true);
    assert!(
        app.tick(&mut probe, frame),
        "escape after committed enter tick"
    );
    assert_eq!(probe.input.text(), "$C");
}
