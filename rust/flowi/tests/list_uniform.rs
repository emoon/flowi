//! Headless integration tests for `ListUniform` controlled f64 scroll offset,
//! alignment/ensure-visible commands (including first-frame deferral), and
//! measured viewport / exact visible range output.

use std::sync::Mutex;

use flowi::{
    col, fixed, grow, Application, Key, LayoutAlignmentY, ListUniform, ListUniformAlign,
    ListUniformBeginInfo, ListUniformOpts, ListUniformResult, ListUniformRowSignal,
    ListUniformZone, ScrollbarDisplayMode, Text, TextConfig,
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
    assert!(
        std::panic::catch_unwind(|| ListUniform::scroll_to_row_align("no_app", 0, 0.25)).is_err()
    );
    assert!(std::panic::catch_unwind(|| ListUniform::ensure_visible("no_app", 0, 10.0)).is_err());
    assert!(std::panic::catch_unwind(|| ListUniform::begin(
        "no_app",
        10,
        ListUniformOpts::default()
    ))
    .is_err());
    assert!(std::panic::catch_unwind(ListUniform::begin_info).is_err());
    assert!(std::panic::catch_unwind(|| ListUniform::item_begin_split(0)).is_err());
    assert!(std::panic::catch_unwind(ListUniform::item_gutter_begin).is_err());
    assert!(std::panic::catch_unwind(ListUniform::item_gutter_end).is_err());
    assert!(std::panic::catch_unwind(ListUniform::item_body_begin).is_err());
    assert!(std::panic::catch_unwind(ListUniform::item_body_end).is_err());
    assert!(std::panic::catch_unwind(ListUniform::end).is_err());
    assert!(std::panic::catch_unwind(|| ListUniform::scroll_offset_x("no_app")).is_err());
    assert!(std::panic::catch_unwind(|| ListUniform::set_scroll_offset_x("no_app", 10.0)).is_err());

    // With a live Application between frames: begin/end still require an active frame,
    // while scroll_offset/set_scroll_offset/scroll_offset_x/set_scroll_offset_x/scroll_to_row/ensure_visible work cleanly between frames.
    let mut app = Application::new(400, 300, true);
    assert!(std::panic::catch_unwind(|| ListUniform::begin(
        "outside",
        10,
        ListUniformOpts::default()
    ))
    .is_err());
    assert!(std::panic::catch_unwind(|| ListUniform::item_begin_split(0)).is_err());
    assert!(std::panic::catch_unwind(ListUniform::end).is_err());

    let opts = ListUniformOpts {
        height_hint: 24.0,
        gap: 2.0,
        content_width: 600.0,
        ..Default::default()
    };
    let mut probe = Probe::new("rs_between_frames", 100_000, opts);

    // Queue scroll_to_row and set_scroll_offset_x between frames before frame 1.
    ListUniform::scroll_to_row(probe.id, 12_345, ListUniformAlign::Top);
    ListUniform::set_scroll_offset_x(probe.id, 125.0);
    common::tick_n(&mut app, &mut probe, frame, 2, "measure and apply");
    assert!((ListUniform::scroll_offset(probe.id) - 12_345.0 * 26.0).abs() < 1e-6);
    assert!((ListUniform::scroll_offset_x(probe.id) - 125.0).abs() < 0.5);

    // Set offset directly between frames and verify after next frame.
    ListUniform::set_scroll_offset(probe.id, 54_321.5);
    assert!(app.tick(&mut probe, frame), "apply between-frame offset");
    assert!((probe.result().scroll_offset - 54_321.5).abs() < 1e-9);
}

#[test]
fn out_of_scope_item_and_end_calls_are_safe_noops_in_open_frame() {
    let _guard = APP_LOCK.lock().unwrap_or_else(|e| e.into_inner());
    let mut app = Application::new(400, 300, true);
    let mut out_of_scope_ok = false;
    assert!(app.tick(&mut out_of_scope_ok, |ok: &mut bool| {
        let before = ListUniform::item_begin_split(0);
        assert_eq!(before.hovered_zone, ListUniformZone::None);
        assert_eq!(before.clicked_zone, ListUniformZone::None);
        ListUniform::item_gutter_begin();
        ListUniform::item_gutter_end();
        ListUniform::item_body_begin();
        ListUniform::item_body_end();
        ListUniform::item_begin(0);
        ListUniform::item_end();
        let empty = ListUniform::end();
        assert!(!empty.viewport_measured);

        let range = ListUniform::begin("rs_scope_reset", 4, ListUniformOpts::default());
        for i in range.start..range.end {
            ListUniform::item_begin(i);
            ListUniform::item_end();
        }
        let _ = ListUniform::end();

        let after = ListUniform::item_begin_split(0);
        assert_eq!(after.hovered_zone, ListUniformZone::None);
        let after_end = ListUniform::end();
        assert!(!after_end.viewport_measured);
        *ok = true;
    }));
    assert!(out_of_scope_ok);
}

struct SplitProbe {
    id: &'static str,
    opts: ListUniformOpts,
    row0: Option<ListUniformRowSignal>,
    begin_info: Option<ListUniformBeginInfo>,
    result: Option<ListUniformResult>,
}

fn split_frame(p: &mut SplitProbe) {
    col! { width: fixed!(300.0), height: fixed!(240.0) {
        let range = ListUniform::begin(p.id, 80, p.opts);
        p.begin_info = Some(ListUniform::begin_info());
        for i in range.start..range.end {
            let sig = ListUniform::item_begin_split(i);
            if i == 0 {
                p.row0 = Some(sig);
            }
            ListUniform::item_gutter_begin();
            Text::styled("0001", TextConfig { no_wrap: true, ..Default::default() });
            ListUniform::item_gutter_end();
            ListUniform::item_body_begin();
            Text::styled("mov ", TextConfig { no_wrap: true, ..Default::default() });
            Text::styled("eax, ebx", TextConfig { no_wrap: true, ..Default::default() });
            ListUniform::item_body_end();
            ListUniform::item_end();
        }
        p.result = Some(ListUniform::end());
    }}
}

#[test]
fn pinned_gutter_shift_wheel_and_split_hit_testing() {
    let _guard = APP_LOCK.lock().unwrap_or_else(|e| e.into_inner());
    let mut app = Application::new(400, 300, true);
    app.set_test_dt(1.0 / 60.0);
    let mut probe = SplitProbe {
        id: "rs_uniform_split",
        opts: ListUniformOpts {
            height_hint: 24.0,
            gap: 2.0,
            scrollbar_mode: ScrollbarDisplayMode::Always,
            pinned_gutter_width: 60.0,
            content_width: 600.0,
            horizontal_scrollbar_mode: ScrollbarDisplayMode::Always,
            row_align_y: LayoutAlignmentY::Center,
            ..Default::default()
        },
        row0: None,
        begin_info: None,
        result: None,
    };

    app.inject_mouse_move(150, 120);
    common::tick_n(&mut app, &mut probe, split_frame, 3, "settle split layout");

    let res = probe.result.expect("result populated");
    // 300 - 16 (vbar) - 60 (gutter) = 224 body viewport; 600 - 224 = 376 max_scroll_x.
    assert!((res.max_scroll_x - 376.0).abs() < 0.5);

    // Shift + vertical wheel scrolls horizontally without moving vertical scroll.
    app.inject_key(Key::Left_Shift, true);
    app.inject_wheel(0.0, -3.0);
    assert!(app.tick(&mut probe, split_frame), "shift wheel tick");
    app.inject_key(Key::Left_Shift, false);
    common::tick_n(
        &mut app,
        &mut probe,
        split_frame,
        60,
        "settle smooth hscroll",
    );
    let scrolled = probe.result.expect("scrolled result");
    assert!(scrolled.scroll_offset_x > 70.0);
    assert!(scrolled.scroll_offset.abs() < 0.01);

    // Click row 0 in pinned gutter (x = 30, y = 12).
    common::click_at(&mut app, &mut probe, split_frame, 30, 12);
    let row0 = probe.row0.expect("row 0 emitted");
    assert_eq!(row0.hovered_zone, ListUniformZone::Gutter);
    assert_eq!(row0.clicked_zone, ListUniformZone::Gutter);
    assert!(row0.gutter.clicked && !row0.body.clicked);

    // Click row 0 in scrollable body (x = 110, y = 12) and check scrolled body mouse_pos.x.
    common::click_at(&mut app, &mut probe, split_frame, 110, 12);
    let row0 = probe.row0.expect("row 0 emitted");
    let sx = probe.result.expect("body click result").scroll_offset_x;
    assert_eq!(row0.hovered_zone, ListUniformZone::Body);
    assert_eq!(row0.clicked_zone, ListUniformZone::Body);
    assert!((row0.body.mouse_pos.x - (50.0 + sx as f32)).abs() < 0.75);
}

#[test]
fn no_gap_immediate_scroll_and_fractional_align() {
    let _guard = APP_LOCK.lock().unwrap_or_else(|e| e.into_inner());
    let mut app = Application::new(400, 300, true);
    app.set_test_dt(1.0 / 60.0);
    let opts = ListUniformOpts {
        height_hint: 20.0,
        gap: 10.0,
        no_gap: true,
        immediate_scroll: true,
        ..Default::default()
    };
    let mut probe = Probe::new("rs_uniform_174", 1_000, opts);

    // Deferred fractional align before frame 1 resolves on frame 2 with zero-gap stride (20px).
    ListUniform::scroll_to_row_align(probe.id, 100, 0.25);
    app.inject_mouse_move(150, 120);
    common::tick_n(&mut app, &mut probe, frame, 2, "measure and apply align");
    let res = probe.result();
    let expected = 100.0 * 20.0 + (20.0 - 240.0) * 0.25;
    assert!((res.scroll_offset - expected).abs() < 1e-6);
    assert_eq!(res.visible_end - res.visible_start, 13);

    // Immediate wheel scroll snaps by 90px (-3 notches * 30px) on that single frame.
    app.inject_wheel(0.0, -3.0);
    assert!(app.tick(&mut probe, frame), "immediate wheel frame");
    assert!((probe.result().scroll_offset - (expected + 90.0)).abs() < 1e-6);
}

#[test]
fn begin_info_f64_hscroll_and_gutter_inset_scrollbar() {
    let _guard = APP_LOCK.lock().unwrap_or_else(|e| e.into_inner());
    let mut app = Application::new(400, 300, true);
    app.set_test_dt(1.0 / 60.0);
    // Both content_w and max_scroll_x (content_w - 224) have .5 fractional precision beyond 2^24.
    let target_x = 20_000_000.5_f64;
    let content_w = 40_000_000.5_f64;
    let mut probe = SplitProbe {
        id: "rs_uniform_175",
        opts: ListUniformOpts {
            height_hint: 24.0,
            gap: 2.0,
            scrollbar_mode: ScrollbarDisplayMode::Always,
            pinned_gutter_width: 60.0,
            content_width: content_w,
            horizontal_scrollbar_mode: ScrollbarDisplayMode::Always,
            ..Default::default()
        },
        row0: None,
        begin_info: None,
        result: None,
    };

    ListUniform::set_scroll_offset_x(probe.id, target_x);
    ListUniform::scroll_to_row(probe.id, 10, ListUniformAlign::Top);
    common::tick_n(&mut app, &mut probe, split_frame, 5, "measure and settle");

    let info = probe.begin_info.expect("begin_info captured");
    let res = probe.result.expect("result captured");
    let expected_max_x = content_w - 224.0;
    assert!(info.viewport_measured);
    assert!((info.viewport_height - 224.0).abs() < 0.5);
    assert!((info.body_viewport_width - 224.0).abs() < 0.5);
    assert!((info.scroll_offset_y - 260.0).abs() < 1e-6);
    assert!((info.scroll_offset_x - target_x).abs() < 1e-9);
    assert!((res.scroll_offset_x - target_x).abs() < 1e-9);
    assert!((ListUniform::scroll_offset_x(probe.id) - target_x).abs() < 1e-9);
    assert!((info.max_scroll_x - expected_max_x).abs() < 1e-6);
    assert!((res.max_scroll_x - expected_max_x).abs() < 1e-6);
    assert_eq!(info.first_visible_row, 10);
    assert_eq!(info.visible_row_count, res.visible_end - res.visible_start);

    // Clicks under the 60px gutter leave the offset alone; clicks on the inset track move it.
    probe.opts.content_width = 800.0;
    ListUniform::set_scroll_offset_x(probe.id, 576.0);
    common::tick_n(
        &mut app,
        &mut probe,
        split_frame,
        3,
        "settle at max_scroll_x",
    );
    assert!((ListUniform::scroll_offset_x(probe.id) - 576.0).abs() < 0.5);

    common::click_at(&mut app, &mut probe, split_frame, 30, 232);
    assert!(
        (ListUniform::scroll_offset_x(probe.id) - 576.0).abs() < 0.5,
        "clicking under the pinned gutter must not engage the inset horizontal scrollbar"
    );

    common::click_at(&mut app, &mut probe, split_frame, 120, 232);
    assert!(
        ListUniform::scroll_offset_x(probe.id) < 300.0,
        "clicking on the horizontal scrollbar track past the gutter must scroll horizontally"
    );
}
