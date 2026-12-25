//! Headless integration tests for `ListUniform` controlled f64 scroll offset,
//! alignment/ensure-visible commands (including first-frame deferral), and
//! measured viewport / exact visible range output.

use std::sync::Mutex;

use flowi::{
    col, fixed, grow, Application, ListUniform, ListUniformAlign, ListUniformOpts,
    ListUniformResult, ScrollbarDisplayMode,
};

mod common;

static APP_LOCK: Mutex<()> = Mutex::new(());

#[derive(Default)]
enum PendingCmd {
    #[default]
    None,
    SetOffset(f64),
    ScrollToRow(u32, ListUniformAlign),
    EnsureVisible(u32, f32),
}

struct Probe {
    id: &'static str,
    total: u32,
    opts: ListUniformOpts,
    cmd: PendingCmd,
    result: Option<ListUniformResult>,
    queried_offset: f64,
}

impl Probe {
    fn new(id: &'static str, total: u32, opts: ListUniformOpts) -> Self {
        Self {
            id,
            total,
            opts,
            cmd: PendingCmd::None,
            result: None,
            queried_offset: 0.0,
        }
    }

    fn result(&self) -> ListUniformResult {
        self.result.expect("ListUniform::end should have run")
    }
}

fn frame(p: &mut Probe) {
    match std::mem::take(&mut p.cmd) {
        PendingCmd::None => {}
        PendingCmd::SetOffset(offset) => ListUniform::set_scroll_offset(p.id, offset),
        PendingCmd::ScrollToRow(row, align) => ListUniform::scroll_to_row(p.id, row, align),
        PendingCmd::EnsureVisible(row, margin) => ListUniform::ensure_visible(p.id, row, margin),
    }

    col! { width: fixed!(300.0), height: fixed!(240.0) {
        let range = ListUniform::begin(p.id, p.total, p.opts);
        for i in range.start..range.end {
            ListUniform::item_begin(i);
            col! { width: grow!(), height: fixed!(24.0) {} }
            ListUniform::item_end();
        }
        p.result = Some(ListUniform::end());
    }}
    p.queried_offset = ListUniform::scroll_offset(p.id);
}

#[test]
fn f64_offset_survives_idle_scrollbar_on_ten_million_rows() {
    let _guard = APP_LOCK.lock().unwrap();
    let mut app = Application::new(400, 300, true);
    let opts = ListUniformOpts {
        height_hint: 24.0,
        gap: 2.0,
        scrollbar_mode: ScrollbarDisplayMode::Always,
        ..Default::default()
    };
    let mut probe = Probe::new("rs_uniform_f64", 10_000_000, opts);

    // Exact in f64; f32 would round 123_456_789.375 to 123_456_792.0.
    let target = 123_456_789.375_f64;
    probe.cmd = PendingCmd::SetOffset(target);
    common::tick_n(&mut app, &mut probe, frame, 10, "idle frames");

    let res = probe.result();
    assert!(res.viewport_measured);
    assert!((res.viewport_width - 300.0).abs() < 0.01);
    assert!((res.viewport_height - 240.0).abs() < 0.01);
    assert!((res.scroll_offset - target).abs() < 1e-9);
    assert!((probe.queried_offset - target).abs() < 1e-9);

    let expected_start = (((target - 24.0) / 26.0).floor() + 1.0) as u32;
    let expected_end = ((target + 240.0) / 26.0).ceil() as u32;
    assert_eq!(res.visible_start, expected_start);
    assert_eq!(res.visible_end, expected_end);
}

#[test]
fn scroll_to_row_and_ensure_visible_defer_first_frame_and_align_exact() {
    let _guard = APP_LOCK.lock().unwrap();
    let mut app = Application::new(400, 300, true);
    let opts = ListUniformOpts {
        height_hint: 24.0,
        gap: 2.0,
        ..Default::default()
    };
    let mut probe = Probe::new("rs_uniform_defer", 1_000_000, opts);

    // Queue scroll_to_row before frame 1 (unmeasured).
    let target_row = 500_000_u32;
    probe.cmd = PendingCmd::ScrollToRow(target_row, ListUniformAlign::Center);
    assert!(app.tick(&mut probe, frame), "frame 1");
    assert!(!probe.result().viewport_measured, "frame 1 is unmeasured");

    // Frame 2 resolves the deferred command once layout has measured 300x240.
    assert!(app.tick(&mut probe, frame), "frame 2");
    let res = probe.result();
    assert!(res.viewport_measured);
    let expected_center = f64::from(target_row) * 26.0 + 12.0 - 120.0;
    assert!((res.scroll_offset - expected_center).abs() < 1e-6);
    assert!(res.visible_start <= target_row && target_row < res.visible_end);

    // Top alignment on measured frame.
    probe.cmd = PendingCmd::ScrollToRow(target_row, ListUniformAlign::Top);
    assert!(app.tick(&mut probe, frame), "top align");
    let res = probe.result();
    assert!((res.scroll_offset - f64::from(target_row) * 26.0).abs() < 1e-6);
    assert_eq!(res.visible_start, target_row);

    // Bottom alignment on measured frame.
    probe.cmd = PendingCmd::ScrollToRow(target_row, ListUniformAlign::Bottom);
    assert!(app.tick(&mut probe, frame), "bottom align");
    let res = probe.result();
    assert!((res.scroll_offset - (f64::from(target_row) * 26.0 + 24.0 - 240.0)).abs() < 1e-6);
    assert_eq!(res.visible_end, target_row + 1);

    // Ensure-visible with margin: row already inside inset viewport stays put.
    let before = res.scroll_offset;
    probe.cmd = PendingCmd::EnsureVisible(target_row - 4, 30.0);
    assert!(app.tick(&mut probe, frame), "ensure_visible no-op");
    assert!((probe.result().scroll_offset - before).abs() < 1e-9);

    // Ensure-visible with margin: row above inset top scrolls up with margin.
    probe.cmd = PendingCmd::EnsureVisible(target_row - 20, 30.0);
    assert!(app.tick(&mut probe, frame), "ensure_visible up");
    let expected_up = f64::from(target_row - 20) * 26.0 - 30.0;
    assert!((probe.result().scroll_offset - expected_up).abs() < 1e-6);
}

#[test]
fn frame_guards_panic_cleanly_without_app_and_allow_between_frame_commands() {
    let _guard = APP_LOCK.lock().unwrap();

    // Without a live Application, every ListUniform entry point must panic instead of touching a null UI context.
    assert!(std::panic::catch_unwind(|| ListUniform::scroll_offset("no_app")).is_err());
    assert!(std::panic::catch_unwind(|| ListUniform::set_scroll_offset("no_app", 10.0)).is_err());
    assert!(std::panic::catch_unwind(|| ListUniform::scroll_to_row(
        "no_app",
        0,
        ListUniformAlign::Top
    ))
    .is_err());
    assert!(std::panic::catch_unwind(|| ListUniform::ensure_visible("no_app", 0, 10.0)).is_err());
    assert!(std::panic::catch_unwind(|| ListUniform::begin(
        "no_app",
        10,
        ListUniformOpts::default()
    ))
    .is_err());
    assert!(std::panic::catch_unwind(ListUniform::end).is_err());

    // With a live Application between frames: begin/end still require an active frame,
    // while scroll_offset/set_scroll_offset/scroll_to_row/ensure_visible work cleanly between frames.
    let mut app = Application::new(400, 300, true);
    assert!(std::panic::catch_unwind(|| ListUniform::begin(
        "outside",
        10,
        ListUniformOpts::default()
    ))
    .is_err());
    assert!(std::panic::catch_unwind(ListUniform::end).is_err());

    let opts = ListUniformOpts {
        height_hint: 24.0,
        gap: 2.0,
        ..Default::default()
    };
    let mut probe = Probe::new("rs_between_frames", 100_000, opts);

    // Queue scroll_to_row between frames before frame 1.
    ListUniform::scroll_to_row(probe.id, 12_345, ListUniformAlign::Top);
    common::tick_n(&mut app, &mut probe, frame, 2, "measure and apply");
    assert!((ListUniform::scroll_offset(probe.id) - 12_345.0 * 26.0).abs() < 1e-6);

    // Set offset directly between frames and verify after next frame.
    ListUniform::set_scroll_offset(probe.id, 54_321.5);
    assert!(app.tick(&mut probe, frame), "apply between-frame offset");
    assert!((probe.result().scroll_offset - 54_321.5).abs() < 1e-9);
}
