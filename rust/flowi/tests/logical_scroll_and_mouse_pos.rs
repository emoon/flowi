//! HiDPI and non-square `pixel_aspect` regression tests for logical `LayoutClip.scroll_pos` and
//! `Signal.mouse_pos`.

use flowi::{
    clip, col, element_id, element_state_id, fixed, placed, Application, EmbeddedSettings,
    InputEvent, Item, ItemFlags, MouseEventKind, MouseMoveData, SafeMouseEvent, UiInput, Vec2,
};

mod common;

struct ScaleCase {
    ui_scale: f32,
    pixel_aspect: f32,
    scroll: (f32, f32),
    local: (f32, f32),
}

fn push_move(app: &mut Application, x: f32, y: f32, ts: u64) {
    app.push_input(InputEvent::Mouse(SafeMouseEvent {
        kind: MouseEventKind::Move(MouseMoveData {
            x,
            y,
            delta_x: 0.0,
            delta_y: 0.0,
        }),
        timestamp: ts,
    }));
}

fn px_near(p: [u8; 3], q: [u8; 3]) -> bool {
    (p[0] as i32 - q[0] as i32).abs() <= 4
        && (p[1] as i32 - q[1] as i32).abs() <= 4
        && (p[2] as i32 - q[2] as i32).abs() <= 4
}

fn run_case_frame(app: &mut Application, scroll: (f32, f32)) -> (bool, Vec2, Vec2) {
    let result;
    app.begin_frame(1.0 / 60.0);
    col! { "root", width: fixed!(240.0), height: fixed!(200.0), padding: [15, 0, 0, 10], {
        col! { "clip", width: fixed!(160.0), height: fixed!(140.0), color: [50, 50, 60],
               clip: clip!(horizontal, vertical, manual_scroll, scroll_pos: [scroll.0, scroll.1]), {
            placed! { "child", offset: [20.0, 20.0], width: fixed!(40.0), height: fixed!(40.0), color: [40, 200, 120], {
                let sig = Item::behavior("child", ItemFlags::CLICKABLE);
                result = (sig.hovered, sig.mouse_pos, UiInput::mouse_position("child"));
            }}
        }}
    }}
    app.end_frame();
    result
}

fn assert_vec_near(actual: Vec2, expected: (f32, f32), label: &str) {
    assert!(
        (actual.x - expected.0).abs() < 0.5 && (actual.y - expected.1).abs() < 0.5,
        "expected {label} ({}, {}), got {actual:?}",
        expected.0,
        expected.1
    );
}

fn verify_scale_case(case: ScaleCase) {
    let scale_x = case.ui_scale * case.pixel_aspect;
    let scale_y = case.ui_scale;
    let settings =
        EmbeddedSettings::new(900, 500).with_scale(case.ui_scale, case.ui_scale, case.pixel_aspect);
    let mut app = Application::embedded(settings).expect("embedded flowi");

    let origin = (10.0 + 20.0 + case.scroll.0, 15.0 + 20.0 + case.scroll.1);
    let mouse_phys = (
        (origin.0 + case.local.0) * scale_x,
        (origin.1 + case.local.1) * scale_y,
    );

    // Move before frame 1 so the !found zero-return path is tested against a non-zero cursor.
    push_move(&mut app, mouse_phys.0, mouse_phys.1, 1);
    let (_, first_mouse, _) = run_case_frame(&mut app, case.scroll);
    assert_vec_near(first_mouse, (0.0, 0.0), "first-frame Signal.mouse_pos");

    let _ = run_case_frame(&mut app, case.scroll);
    let _ = run_case_frame(&mut app, case.scroll);
    let (hovered, sig_mouse, query_mouse) = run_case_frame(&mut app, case.scroll);

    let st = element_state_id(element_id("child", 0));
    assert!(st.found);
    assert_vec_near(st.pos, origin, "logical origin");
    assert_vec_near(st.size, (40.0, 40.0), "logical size");
    assert!(
        hovered,
        "child should report hovered at scaled scrolled rect"
    );
    assert_vec_near(sig_mouse, case.local, "Signal.mouse_pos");
    assert_vec_near(query_mouse, case.local, "UiInput::mouse_position");

    let rb = common::Readback::capture(&mut app);
    let inside = (
        ((origin.0 + 5.0) * scale_x) as usize,
        ((origin.1 + 5.0) * scale_y) as usize,
    );
    let old = (
        ((10.0 + 20.0 + 38.0) * scale_x) as usize,
        ((15.0 + 20.0 + 38.0) * scale_y) as usize,
    );
    assert!(px_near(rb.px(inside.0, inside.1), [40, 200, 120]));
    assert!(px_near(rb.px(old.0, old.1), [50, 50, 60]));
}

#[test]
fn scroll_pos_and_signal_mouse_pos_use_logical_pixels() {
    verify_scale_case(ScaleCase {
        ui_scale: 2.0,
        pixel_aspect: 1.0,
        scroll: (-15.0, -10.0),
        local: (10.0, 15.0),
    });
    verify_scale_case(ScaleCase {
        ui_scale: 2.0,
        pixel_aspect: 1.5,
        scroll: (-10.0, -5.0),
        local: (10.0, 12.0),
    });
}
