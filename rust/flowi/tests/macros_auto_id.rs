//! Unnamed col!, row!, layout!, and placed! containers use Layout::start_auto(), so they can be
//! invoked inside loops and reusable helper functions without triggering duplicate-ID aborts.

mod common;

use common::{Readback, CLEAR};
use flowi::{col, fixed, layout, placed, row, Application, LayoutDirection};

const LOOP_COLOR: [u8; 3] = [40, 200, 90];
const HELPER_COLOR: [u8; 3] = [220, 80, 40];
const PLACED_COLOR: [u8; 3] = [60, 140, 240];

fn draw_helper_box() {
    col! { width: fixed!(10.0), height: fixed!(10.0), color: [220, 80, 40] {} }
}

#[test]
fn unnamed_layout_macros_work_in_loops_and_helpers() {
    let mut app = Application::new(64, 64, true);

    let mut state = ();
    assert!(
        app.tick(&mut state, |_: &mut ()| {
            // Top-level unnamed col! verifies Layout::start_auto() under Clay's root container.
            col! { width: fixed!(64.0), height: fixed!(64.0), gap: 2 {
                // Three unnamed row! containers from one call site in a loop.
                for _ in 0..3 {
                    row! { width: fixed!(12.0), height: fixed!(8.0), color: [40, 200, 90] {} }
                }

                // Reusable helper containing an unnamed col!, called twice inside an unnamed layout!.
                layout! { direction: LayoutDirection::LeftToRight, width: fixed!(64.0), height: fixed!(12.0), gap: 4 {
                    draw_helper_box();
                    draw_helper_box();
                }}

                // Two unnamed placed! containers from one call site in a loop.
                row! { width: fixed!(64.0), height: fixed!(16.0) {
                    for i in 0..2 {
                        placed! {
                            offset: [i as f32 * 16.0, 2.0],
                            width: fixed!(10.0),
                            height: fixed!(10.0),
                            color: [60, 140, 240] {}
                        }
                    }
                }}
            }}
        }),
        "tick with unnamed containers in loops and helpers should not abort on duplicate IDs"
    );

    let shot = Readback::capture(&mut app);
    let near = |p: [u8; 3], q: [u8; 3]| p.iter().zip(q).all(|(&a, b)| a.abs_diff(b) <= 8);

    // Loop rows: y = 0..8, 10..18, 20..28, x = 0..12.
    for i in 0..3 {
        let y = i * 10 + 4;
        assert!(
            near(shot.px(6, y), LOOP_COLOR),
            "loop row {i} interior at (6, {y}) should be LOOP_COLOR, got {:?}",
            shot.px(6, y)
        );
    }

    // Helper boxes: y = 30..40, x = 0..10 and 14..24.
    assert!(
        near(shot.px(5, 35), HELPER_COLOR),
        "first helper box should be HELPER_COLOR, got {:?}",
        shot.px(5, 35)
    );
    assert!(
        near(shot.px(19, 35), HELPER_COLOR),
        "second helper box should be HELPER_COLOR, got {:?}",
        shot.px(19, 35)
    );
    assert!(
        near(shot.px(12, 35), CLEAR),
        "gap between helper boxes should be CLEAR, got {:?}",
        shot.px(12, 35)
    );

    // Placed boxes inside the third row (starts at y = 44, offset y = 2 -> y = 46..56): x = 0..10 and 16..26.
    assert!(
        near(shot.px(5, 51), PLACED_COLOR),
        "first placed box should be PLACED_COLOR, got {:?}",
        shot.px(5, 51)
    );
    assert!(
        near(shot.px(21, 51), PLACED_COLOR),
        "second placed box should be PLACED_COLOR, got {:?}",
        shot.px(21, 51)
    );
}
