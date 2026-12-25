//! Headless integration tests for `TextInputConfig::revert_on_cancel`,
//! `TextInputConfig::keep_snapshot_on_submit`, `TextInput::commit_snapshot`,
//! `TextInput::set_text_keep_snapshot`, `TextInput::sync_text`, `TextInput::sync_text_focused`,
//! `TextInput::arm_focused_sync`, `TextInput::sync_text_if_armed`, and `TextInput::mark_synced`.

use flowi::{
    col, grow, Application, EmbeddedSettings, InputEvent, Key, KeyEvent, KeyEventType, KeyModifier,
    RawStr, Signal, TextInput, TextInputConfig, TextInputEvent,
};
use std::sync::Mutex;

mod common;

static APP_LOCK: Mutex<()> = Mutex::new(());

#[derive(Clone, Copy)]
enum SyncMode {
    UnfocusedOnly,
    Focused,
    IfArmed,
    Skip,
}

struct Probe {
    input: TextInput,
    external: Option<String>,
    sync_mode: SyncMode,
    keep_snapshot_on_submit: bool,
    signal: Option<Signal>,
}

impl Probe {
    fn new(external: Option<&str>) -> Self {
        Self {
            input: TextInput::new(),
            external: external.map(str::to_string),
            sync_mode: SyncMode::UnfocusedOnly,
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
        match p.sync_mode {
            SyncMode::UnfocusedOnly => p.input.sync_text(ext),
            SyncMode::Focused => p.input.sync_text_focused(ext),
            SyncMode::IfArmed => p.input.sync_text_if_armed(ext),
            SyncMode::Skip => {}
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

    let armed_result = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
        probe.input.sync_text_if_armed("after_teardown");
    }));
    assert!(
        armed_result.is_err(),
        "sync_text_if_armed outside an active frame after Application teardown must panic"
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
    probe.sync_mode = SyncMode::Focused;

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

fn emb_tick(app: &mut Application, probe: &mut Probe) {
    app.begin_frame(1.0 / 60.0);
    frame(probe);
    app.end_frame();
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

fn emb_focus(app: &mut Application, probe: &mut Probe) {
    probe.input.request_focus(false);
    for _ in 0..3 {
        emb_tick(app, probe);
    }
    assert!(probe.sig().focused, "embedded field should have focus");
}

fn emb_tap_key(app: &mut Application, probe: &mut Probe, key: Key) {
    app.push_input(emb_key(key, KeyEventType::Down));
    emb_tick(app, probe);
    app.push_input(emb_key(key, KeyEventType::Up));
    emb_tick(app, probe);
}

fn emb_press_and_release(app: &mut Application, probe: &mut Probe, key: Key) {
    app.push_input(emb_key(key, KeyEventType::Down));
    emb_tick(app, probe);
    app.push_input(emb_key(key, KeyEventType::Up));
}

fn emb_type(app: &mut Application, probe: &mut Probe, text: &str) {
    app.push_input(InputEvent::TextInput(TextInputEvent {
        text: RawStr::borrow(text),
        timestamp: 0,
    }));
    emb_tick(app, probe);
}

#[test]
fn single_line_rejects_crlf_and_keep_snapshot_preserves_revert() {
    let _guard = APP_LOCK.lock().unwrap_or_else(|e| e.into_inner());
    let mut app =
        Application::embedded(EmbeddedSettings::new(320, 120)).expect("embedded flowi app");
    let mut probe = Probe::new(Some("orig"));
    probe.sync_mode = SyncMode::Focused;

    emb_tick(&mut app, &mut probe);
    emb_focus(&mut app, &mut probe);

    // Pasting/typing "a\nb" into single-line TextInput strips CR/LF and preserves Escape snapshot.
    emb_type(&mut app, &mut probe, "a\r\nb");
    assert_eq!(probe.input.text(), "origab");

    emb_press_and_release(&mut app, &mut probe, Key::Escape);
    assert!(probe.sig().cancelled);
    assert_eq!(probe.input.text(), "orig");

    // Non-submit host sanitization via set_text_keep_snapshot preserves Escape snapshot and last_synced.
    emb_focus(&mut app, &mut probe);
    emb_type(&mut app, &mut probe, "_extra");
    assert_eq!(probe.input.text(), "orig_extra");
    probe.input.set_text_keep_snapshot("orig_e");
    emb_tick(&mut app, &mut probe);
    assert_eq!(
        probe.input.text(),
        "orig_e",
        "unchanged external value must preserve sanitized draft"
    );

    emb_press_and_release(&mut app, &mut probe, Key::Escape);
    assert!(probe.sig().cancelled);
    assert_eq!(
        probe.input.text(),
        "orig",
        "Escape must still restore pre-edit snapshot after set_text_keep_snapshot"
    );
}

#[test]
fn sync_text_focused_live_edit_step_back_and_escape_revert() {
    let _guard = APP_LOCK.lock().unwrap_or_else(|e| e.into_inner());
    let mut app =
        Application::embedded(EmbeddedSettings::new(320, 120)).expect("embedded flowi app");
    let mut probe = Probe::new(Some("$000100"));
    probe.sync_mode = SyncMode::Focused;

    emb_tick(&mut app, &mut probe);
    emb_focus(&mut app, &mut probe);

    // Live-edit $000100 -> $000102, adopted live and echoed via sync_text_focused.
    emb_tap_key(&mut app, &mut probe, Key::Backspace);
    emb_type(&mut app, &mut probe, "2");
    assert_eq!(probe.input.text(), "$000102");
    probe.external = Some("$000102".to_string());
    emb_tick(&mut app, &mut probe);

    // Stepping back to $000100 must update the buffer instead of no-oping against snapshot.
    probe.external = Some("$000100".to_string());
    emb_tick(&mut app, &mut probe);
    assert_eq!(probe.input.text(), "$000100");

    // Echoed live-edit followed by Escape still restores pre-edit snapshot ($000100).
    emb_tap_key(&mut app, &mut probe, Key::Backspace);
    emb_type(&mut app, &mut probe, "4");
    probe.external = Some("$000104".to_string());
    emb_tick(&mut app, &mut probe);
    emb_press_and_release(&mut app, &mut probe, Key::Escape);
    assert!(probe.sig().cancelled);
    assert_eq!(probe.input.text(), "$000100");
}

#[test]
fn sync_text_focused_unparseable_draft_and_keep_snapshot_step() {
    let _guard = APP_LOCK.lock().unwrap_or_else(|e| e.into_inner());
    let mut app =
        Application::embedded(EmbeddedSettings::new(320, 120)).expect("embedded flowi app");
    let mut probe = Probe::new(Some("$C01234"));
    probe.sync_mode = SyncMode::Focused;

    // Unparseable draft: $C01234 -> echoed $C0 -> backspace to "$", external unchanged "$C0".
    emb_tick(&mut app, &mut probe);
    emb_focus(&mut app, &mut probe);
    for _ in 0..4 {
        emb_tap_key(&mut app, &mut probe, Key::Backspace);
    }
    assert_eq!(probe.input.text(), "$C0");
    probe.external = Some("$C0".to_string());
    emb_tick(&mut app, &mut probe);

    emb_tap_key(&mut app, &mut probe, Key::Backspace);
    emb_tap_key(&mut app, &mut probe, Key::Backspace);
    assert_eq!(probe.input.text(), "$");
    emb_tick(&mut app, &mut probe);
    assert_eq!(
        probe.input.text(),
        "$",
        "unparseable draft preserved when external value is unchanged"
    );

    emb_press_and_release(&mut app, &mut probe, Key::Escape);
    assert!(probe.sig().cancelled);
    assert_eq!(
        probe.input.text(),
        "$C01234",
        "Escape restores pre-edit snapshot rather than echoed draft"
    );

    // Accepted step from an unparseable draft via set_text_keep_snapshot + sync_text_focused retains $C01234.
    probe.external = Some("$C01234".to_string());
    emb_tick(&mut app, &mut probe);
    emb_focus(&mut app, &mut probe);
    for _ in 0..6 {
        emb_tap_key(&mut app, &mut probe, Key::Backspace);
    }
    assert_eq!(probe.input.text(), "$");
    probe.input.set_text_keep_snapshot("$C01236");
    probe.external = Some("$C01236".to_string());
    emb_tick(&mut app, &mut probe);
    assert_eq!(probe.input.text(), "$C01236");
    emb_tap_key(&mut app, &mut probe, Key::Backspace);
    emb_tick(&mut app, &mut probe);
    assert_eq!(
        probe.input.text(),
        "$C0123",
        "unchanged external value preserves post-step edit"
    );
    emb_press_and_release(&mut app, &mut probe, Key::Escape);
    assert!(probe.sig().cancelled);
    assert_eq!(
        probe.input.text(),
        "$C01234",
        "Escape retains pre-edit snapshot across accepted step"
    );
}

#[test]
fn mark_synced_preserves_non_canonical_draft_and_allows_step_back() {
    let _guard = APP_LOCK.lock().unwrap_or_else(|e| e.into_inner());
    let mut app =
        Application::embedded(EmbeddedSettings::new(320, 120)).expect("embedded flowi app");
    let mut probe = Probe::new(Some("$C01234"));
    probe.sync_mode = SyncMode::Focused;

    emb_tick(&mut app, &mut probe);
    emb_focus(&mut app, &mut probe);
    for _ in 0..6 {
        emb_tap_key(&mut app, &mut probe, Key::Backspace);
    }
    emb_type(&mut app, &mut probe, "0");
    assert_eq!(probe.input.text(), "$0");
    probe.external = Some("$000000".to_string());
    probe.input.mark_synced("$000000");
    assert_eq!(
        probe.input.text(),
        "$0",
        "mark_synced must not modify the buffer"
    );

    emb_tap_key(&mut app, &mut probe, Key::Backspace);
    assert_eq!(probe.input.text(), "$");
    emb_tick(&mut app, &mut probe);
    assert_eq!(
        probe.input.text(),
        "$",
        "sync_text_focused must no-op against mark_synced value"
    );

    emb_press_and_release(&mut app, &mut probe, Key::Escape);
    assert!(probe.sig().cancelled);
    assert_eq!(
        probe.input.text(),
        "$C01234",
        "Escape must restore original snapshot after mark_synced"
    );

    probe.external = Some("$000100".to_string());
    emb_tick(&mut app, &mut probe);
    emb_focus(&mut app, &mut probe);
    for _ in 0..6 {
        emb_tap_key(&mut app, &mut probe, Key::Backspace);
    }
    emb_type(&mut app, &mut probe, "102");
    assert_eq!(probe.input.text(), "$102");
    probe.external = Some("$000102".to_string());
    probe.input.mark_synced("$000102");
    emb_tick(&mut app, &mut probe);
    assert_eq!(
        probe.input.text(),
        "$102",
        "mark_synced must leave short-form draft intact"
    );

    probe.external = Some("$000100".to_string());
    emb_tick(&mut app, &mut probe);
    assert_eq!(
        probe.input.text(),
        "$000100",
        "sync_text_focused back to original snapshot must update buffer"
    );
}

#[test]
fn arm_focused_sync_gates_live_updates() {
    let _guard = APP_LOCK.lock().unwrap_or_else(|e| e.into_inner());
    let mut app =
        Application::embedded(EmbeddedSettings::new(320, 120)).expect("embedded flowi app");
    let mut probe = Probe::new(Some("$000100"));
    probe.sync_mode = SyncMode::IfArmed;

    emb_tick(&mut app, &mut probe);
    assert_eq!(probe.input.text(), "$000100");
    probe.external = Some("$000102".to_string());
    emb_tick(&mut app, &mut probe);
    assert_eq!(
        probe.input.text(),
        "$000102",
        "unfocused sync_text_if_armed tracks external updates"
    );

    // Focus gain discards a prior arm (skip sync during focus transition).
    probe.input.arm_focused_sync();
    probe.sync_mode = SyncMode::Skip;
    emb_focus(&mut app, &mut probe);
    probe.sync_mode = SyncMode::IfArmed;
    emb_tap_key(&mut app, &mut probe, Key::Backspace);
    assert_eq!(probe.input.text(), "$00010");

    // Live updates while focused and unarmed leave the draft and Escape snapshot intact.
    probe.external = Some("$000200".to_string());
    emb_tick(&mut app, &mut probe);
    assert_eq!(
        probe.input.text(),
        "$00010",
        "live update without arm must not overwrite focused draft"
    );

    // Arming applies one external update and rebases the snapshot, then disarms.
    probe.input.arm_focused_sync();
    probe.external = Some("$000204".to_string());
    emb_tick(&mut app, &mut probe);
    assert_eq!(
        probe.input.text(),
        "$000204",
        "armed sync updates focused draft"
    );

    emb_tap_key(&mut app, &mut probe, Key::Backspace);
    assert_eq!(probe.input.text(), "$00020");
    probe.external = Some("$000300".to_string());
    emb_tick(&mut app, &mut probe);
    assert_eq!(
        probe.input.text(),
        "$00020",
        "later unarmed live update leaves draft intact"
    );

    // Armed sync is consumed even when the external value matches the previous frame.
    probe.input.arm_focused_sync();
    emb_tick(&mut app, &mut probe);
    assert_eq!(
        probe.input.text(),
        "$00020",
        "armed sync with unchanged external value keeps draft"
    );
    probe.external = Some("$000400".to_string());
    emb_tick(&mut app, &mut probe);
    assert_eq!(
        probe.input.text(),
        "$00020",
        "consumed arm does not apply on later live update"
    );

    // Live drift ($000204 -> $000400) advances last_synced so an armed step back to $000204 updates.
    probe.input.arm_focused_sync();
    probe.external = Some("$000204".to_string());
    emb_tick(&mut app, &mut probe);
    assert_eq!(
        probe.input.text(),
        "$000204",
        "armed step back to initial snapshot after live drift updates draft"
    );
}

#[test]
fn arm_focused_sync_clears_on_escape_and_sync_text() {
    let _guard = APP_LOCK.lock().unwrap_or_else(|e| e.into_inner());
    let mut app =
        Application::embedded(EmbeddedSettings::new(320, 120)).expect("embedded flowi app");
    let mut probe = Probe::new(Some("$000204"));
    probe.sync_mode = SyncMode::IfArmed;

    emb_tick(&mut app, &mut probe);
    emb_focus(&mut app, &mut probe);
    emb_tap_key(&mut app, &mut probe, Key::Backspace);
    assert_eq!(probe.input.text(), "$00020");
    probe.external = Some("$000300".to_string());
    emb_tick(&mut app, &mut probe);
    assert_eq!(probe.input.text(), "$00020");

    // Escape restores the snapshot ($000204), not the unarmed live update ($000300).
    emb_press_and_release(&mut app, &mut probe, Key::Escape);
    assert!(probe.sig().cancelled);
    assert_eq!(probe.input.text(), "$000204");

    // Escape revert itself clears a pending arm (skipping sync on the Escape frame).
    emb_focus(&mut app, &mut probe);
    emb_tap_key(&mut app, &mut probe, Key::Backspace);
    probe.input.arm_focused_sync();
    probe.sync_mode = SyncMode::Skip;
    emb_press_and_release(&mut app, &mut probe, Key::Escape);
    probe.sync_mode = SyncMode::IfArmed;
    assert!(probe.sig().cancelled);

    // Refocus after Escape must not see the pre-Escape arm.
    emb_focus(&mut app, &mut probe);
    emb_tap_key(&mut app, &mut probe, Key::Backspace);
    probe.external = Some("$000500".to_string());
    emb_tick(&mut app, &mut probe);
    assert_eq!(
        probe.input.text(),
        "$00030",
        "Escape revert clears pending focused sync arm"
    );

    // sync_text consumes a pending arm.
    probe.input.arm_focused_sync();
    probe.sync_mode = SyncMode::UnfocusedOnly;
    emb_tick(&mut app, &mut probe);
    probe.sync_mode = SyncMode::IfArmed;
    probe.external = Some("$000600".to_string());
    emb_tick(&mut app, &mut probe);
    assert_eq!(
        probe.input.text(),
        "$00030",
        "sync_text consumes pending focused sync arm"
    );
}
