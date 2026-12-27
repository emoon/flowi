//! The outer fixed container is the single top-level element, so it is placed at the top-left (0, 0); it holds
//! two fixed children laid left-to-right.

mod common;

use common::{Readback, CLEAR};
use flowi::{
    Application, BorderWidthConfig, Color, CornerRadius, LayoutAlignmentX, LayoutAlignmentY,
    LayoutBorder, LayoutChildAlignment, LayoutClip, LayoutConfig, LayoutDirection, LayoutPadding,
    LayoutPlaced, LayoutSizing, LayoutSizingAxis, LayoutSizingAxisSize, LayoutSizingMinMax,
    LayoutSizingType, StrokeStyle, Vec2,
};
use std::sync::{Mutex, MutexGuard, PoisonError};

static APP_LOCK: Mutex<()> = Mutex::new(());

fn lock_app() -> MutexGuard<'static, ()> {
    APP_LOCK.lock().unwrap_or_else(PoisonError::into_inner)
}

// Both far from CLEAR and from each other so every region is unambiguous.
const OUTER: [u8; 3] = [220, 40, 40];
const CHILD: [u8; 3] = [40, 200, 90];

// Geometry (reference px == device px at ui_scale 1.0).
const PAD: u16 = 8;
const GAP: u16 = 6;
const CW: f32 = 12.0;
const CH: f32 = 24.0;
const OW: f32 = 2.0 * CW + GAP as f32 + 2.0 * PAD as f32; // 8+12+6+12+8 = 46
const OH: f32 = CH + 2.0 * PAD as f32; // 8+24+8 = 40

// min == max, type Fixed: the union's min_max arm.
fn fixed(px: f32) -> LayoutSizingAxis {
    LayoutSizingAxis {
        size: LayoutSizingAxisSize {
            min_max: LayoutSizingMinMax { min: px, max: px },
        },
        r#type: LayoutSizingType::Fixed,
    }
}

// Borders, radius and clip are zeroed; this test does not exercise them.
fn config(w: f32, h: f32, color: [u8; 3], pad: u16, gap: u16) -> LayoutConfig {
    LayoutConfig {
        sizing: LayoutSizing {
            width: fixed(w),
            height: fixed(h),
        },
        padding: LayoutPadding {
            left: pad,
            right: pad,
            top: pad,
            bottom: pad,
        },
        child_gap: gap,
        radius: CornerRadius {
            tl: 0.0,
            tr: 0.0,
            bl: 0.0,
            br: 0.0,
        },
        child_alignment: LayoutChildAlignment {
            x: LayoutAlignmentX::Left,
            y: LayoutAlignmentY::Top,
        },
        direction: LayoutDirection::LeftToRight,
        color: Color {
            r: color[0],
            g: color[1],
            b: color[2],
            a: 255,
        },
        clip: LayoutClip {
            horizontal: false,
            vertical: false,
            manual_scroll: false,
            scroll_pos: Vec2 { x: 0.0, y: 0.0 },
        },
        border: LayoutBorder {
            color: Color {
                r: 0,
                g: 0,
                b: 0,
                a: 0,
            },
            width: BorderWidthConfig {
                left: 0,
                right: 0,
                top: 0,
                bottom: 0,
                between_children: 0,
            },
            stroke: StrokeStyle {
                dash_len: 0.0,
                gap_len: 0.0,
            },
        },
        placed: LayoutPlaced {
            offset: Vec2 { x: 0.0, y: 0.0 },
            enabled: false,
        },
    }
}

#[test]
fn layout_padding_gap_color_render() {
    let _guard = lock_app();
    // ui_scale is 1.0 at this size, so reference px equal window px.
    let mut app = Application::new(64, 64, true);

    let outer = config(OW, OH, OUTER, PAD, GAP);
    let child = config(CW, CH, CHILD, 0, 0);

    let mut state = ();
    assert!(
        app.tick(&mut state, move |_: &mut ()| {
            flowi::Layout::start("root");
            flowi::Layout::configure(outer);
            // format! temporary id: the id is copied into the per-frame arena before the temporary drops.
            flowi::Layout::start(format!("child-{}", 0));
            flowi::Layout::configure(child);
            flowi::Layout::end();
            flowi::Layout::start("child-1");
            flowi::Layout::configure(child);
            flowi::Layout::end();
            flowi::Layout::end();
        }),
        "first tick should keep running"
    );

    let shot = Readback::capture(&mut app);
    assert_eq!(shot.byte_len(), 64 * 64 * 3, "tightly-packed RGB24");

    // Child A occupies reference rect [PAD, PAD+CW) x [PAD, PAD+CH); child B starts CW+GAP further right.
    let ax = PAD as usize; // 8
    let bx = (PAD as f32 + CW + GAP as f32) as usize; // 8+12+6 = 26
    let cy = (PAD as f32 + CH / 2.0) as usize; // vertical middle of the children, 20

    // The gap band is x in [PAD+CW, PAD+CW+GAP).
    let gap_mid = (PAD as f32 + CW + GAP as f32 / 2.0) as usize; // 8+12+3 = 23

    let regions = [
        (
            (ax + 6, cy),
            CHILD,
            "child A interior should be the child fill",
        ),
        (
            (bx + 6, cy),
            CHILD,
            "child B interior should be the child fill",
        ),
        (
            (0, 0),
            OUTER,
            "top-left corner should be the outer (padding) fill",
        ),
        ((2, cy), OUTER, "left padding band should be the outer fill"),
        (
            (gap_mid, cy),
            OUTER,
            "gap between children should show the outer fill",
        ),
        (
            (OW as usize + 1, 0),
            CLEAR,
            "right of the container should be clear",
        ),
        (
            (0, OH as usize + 1),
            CLEAR,
            "below the container should be clear",
        ),
    ];
    for ((x, y), expected, what) in regions {
        let p = shot.px(x, y);
        assert!(near(p, expected), "{what}, got {p:?}");
    }
}

fn near(p: [u8; 3], q: [u8; 3]) -> bool {
    let d = |a: u8, b: u8| (a as i32 - b as i32).abs();
    d(p[0], q[0]) <= 8 && d(p[1], q[1]) <= 8 && d(p[2], q[2]) <= 8
}

fn point_popup_config() -> flowi::PopupConfig {
    flowi::PopupConfig {
        anchor: flowi::PopupAnchor::Point,
        ..Default::default()
    }
}

fn parent_floating_config() -> flowi::FloatingConfig {
    flowi::FloatingConfig {
        attach_to: flowi::FloatingAttachTo::Parent,
        pointer_capture: flowi::FloatingPointerCapture::Passthrough,
        z_index: 10,
        offset: Vec2::ZERO,
        element_attach: flowi::FloatingAttachPoint::LeftTop,
        parent_attach: flowi::FloatingAttachPoint::LeftTop,
        parent_id: flowi::ElementId::INVALID,
        sizing: LayoutSizing {
            width: fixed(10.0),
            height: fixed(10.0),
        },
        clip_to: flowi::FloatingClipTo::None,
    }
}

#[test]
fn layout_checkpoint_unwinds_composite_scopes_and_guards() {
    let _guard = lock_app();
    assert_eq!(
        flowi::Layout::checkpoint(),
        flowi::LayoutCheckpoint::INVALID,
        "checkpoint outside an active frame returns INVALID"
    );
    flowi::Layout::unwind_to(flowi::LayoutCheckpoint::INVALID);

    let mut app = Application::new(64, 64, true);
    let root_cfg = config(64.0, 64.0, OUTER, 0, 0);
    let sibling_cfg = config(24.0, 24.0, CHILD, 0, 0);

    let mut state = ();
    assert!(
        app.tick(&mut state, |_: &mut ()| {
            let empty_cp = flowi::Layout::checkpoint();
            assert_ne!(empty_cp, flowi::LayoutCheckpoint::INVALID);
            flowi::Layout::unwind_to(empty_cp);

            flowi::Layout::start("cp-root");
            flowi::Layout::configure(root_cfg);
            let panel_cp = flowi::Layout::checkpoint();

            flowi::Theme::push(flowi::ThemeOverride {
                slots: flowi::ThemeSlot::SurfaceBase as u32,
                colors: flowi::Theme::colors(),
            });
            flowi::Scroll::area_begin("cp-scroll", flowi::ScrollAreaConfig::default());
            let scroll_guard = flowi::ScrollEndGuard::new();
            flowi::Layout::start_auto();
            flowi::Layout::configure(config(10.0, 10.0, OUTER, 0, 0));
            let layout_guard = flowi::LayoutEndGuard::new();
            flowi::Floating::start("cp-float");
            flowi::Floating::configure(parent_floating_config());
            let modal_guard = flowi::Modal::begin("cp-modal");
            let popup_guard = flowi::Popup::begin("cp-popup", point_popup_config());

            flowi::Layout::unwind_to(panel_cp);
            flowi::Layout::unwind_to(panel_cp);

            drop(popup_guard);
            drop(modal_guard);
            drop(layout_guard);
            drop(scroll_guard);

            flowi::Layout::start("cp-after");
            flowi::Layout::configure(sibling_cfg);
            flowi::Layout::end();
            flowi::Layout::end();
        }),
        "frame after unwind_to should succeed"
    );

    let shot = Readback::capture(&mut app);
    assert!(
        near(shot.px(52, 12), CHILD),
        "sibling emitted after unwind should render at right of grown scroll area, got {:?}",
        shot.px(52, 12)
    );
    assert!(
        near(shot.px(12, 48), OUTER),
        "outer container should remain intact after unwind, got {:?}",
        shot.px(12, 48)
    );
}

fn emit_box(id: &str, cfg: LayoutConfig) {
    flowi::Layout::start(id);
    flowi::Layout::configure(cfg);
    flowi::Layout::end();
}

#[test]
fn layout_checkpoint_popup_guard_preserves_enclosing_and_replacement() {
    let _guard = lock_app();
    let mut app = Application::new(64, 64, true);
    let root_cfg = config(64.0, 64.0, OUTER, 0, 0);
    let tiny = config(4.0, 4.0, OUTER, 0, 0);

    let mut state = ();
    let ok = app.tick(&mut state, |_: &mut ()| {
        flowi::Layout::start("cp-pop-root");
        flowi::Layout::configure(root_cfg);

        let outer_popup = flowi::Popup::begin("cp-outer-popup", point_popup_config());
        let inner_cp = flowi::Layout::checkpoint();
        let unwound_inner = flowi::Popup::begin("cp-inner-popup", point_popup_config());
        flowi::Layout::unwind_to(inner_cp);
        let replacement_popup = flowi::Popup::begin("cp-repl-popup", point_popup_config());

        drop(unwound_inner);
        emit_box("cp-in-repl", tiny);
        drop(replacement_popup);

        emit_box("cp-in-outer", tiny);
        drop(outer_popup);

        flowi::Layout::end();
    });
    assert!(
        ok,
        "dropping unwound PopupScope must leave enclosing and replacement popups open"
    );
}

#[test]
fn layout_checkpoint_rejects_stale_and_cross_thread_handles() {
    let _guard = lock_app();
    let root_cfg = config(64.0, 64.0, OUTER, 0, 0);
    let sibling_cfg = config(24.0, 24.0, CHILD, 0, 0);

    let cp_from_t1 = std::thread::spawn(move || {
        let mut app1 = Application::new(64, 64, true);
        let mut captured = flowi::LayoutCheckpoint::INVALID;
        let _ = app1.tick(&mut captured, |out: &mut flowi::LayoutCheckpoint| {
            *out = flowi::Layout::checkpoint();
        });
        captured
    })
    .join()
    .expect("thread 1 should finish cleanly");

    std::thread::spawn(move || {
        let mut app2 = Application::new(64, 64, true);
        let mut s = ();
        let _ = app2.tick(&mut s, |_: &mut ()| {
            flowi::Layout::start("cp-t2-root");
            flowi::Layout::configure(root_cfg);
            flowi::Layout::unwind_to(cp_from_t1);
            flowi::Layout::unwind_to(flowi::LayoutCheckpoint::INVALID);
            emit_box("cp-t2-child", sibling_cfg);
            flowi::Layout::end();
        });
        let shot = Readback::capture(&mut app2);
        assert!(
            near(shot.px(12, 12), CHILD),
            "cross-thread stale checkpoint must not close thread 2's root, got {:?}",
            shot.px(12, 12)
        );
    })
    .join()
    .expect("thread 2 should finish cleanly");
}

#[test]
fn out_of_order_popup_and_modal_scopes_drop_cleanly() {
    let _guard = lock_app();
    let mut app = Application::new(64, 64, true);
    let root_cfg = config(64.0, 64.0, OUTER, 0, 0);
    let box_cfg = config(16.0, 16.0, CHILD, 0, 0);
    let p1_cfg = flowi::PopupConfig {
        anchor: flowi::PopupAnchor::Point,
        point: Vec2 { x: 0.0, y: 32.0 },
        z_index: 10,
        ..Default::default()
    };
    let p2_cfg = flowi::PopupConfig {
        anchor: flowi::PopupAnchor::Point,
        point: Vec2 { x: 32.0, y: 32.0 },
        z_index: 20,
        ..Default::default()
    };

    let mut state = ();
    let ok = app.tick(&mut state, |_: &mut ()| {
        flowi::Layout::start("ooo-root");
        flowi::Layout::configure(root_cfg);

        // Out-of-order PopupScope drop defers closing p1 until p2 ends, so children of p2
        // still render at p2's position (32, 32) rather than inside p1 at (0, 32).
        let p_outer = flowi::Popup::begin("ooo-p1", p1_cfg);
        let p_inner = flowi::Popup::begin("ooo-p2", p2_cfg);
        drop(p_outer);
        emit_box("ooo-in-p2", box_cfg);
        drop(p_inner);

        // Out-of-order ModalScope drop closes both modal entries cleanly.
        let m_outer = flowi::Modal::begin("ooo-m1");
        let m_inner = flowi::Modal::begin("ooo-m2");
        drop(m_outer);
        drop(m_inner);
        flowi::Modal::close();

        // Modal -> MenuBar -> Menu::open -> Modal::end -> MenuBar::end stays balanced.
        let m_bar = flowi::Modal::begin("ooo-mbar");
        flowi::MenuBar::begin("ooo-bar", flowi::MenuBarConfig::default());
        flowi::Menu::open("ooo-other", Vec2 { x: 4.0, y: 4.0 });
        flowi::Modal::end(m_bar);
        flowi::MenuBar::end();
        flowi::Menu::close("ooo-other");
        flowi::Modal::close();

        flowi::Layout::end();
    });
    assert!(
        ok,
        "out-of-order PopupScope and ModalScope drops must leave the frame balanced"
    );

    let shot = Readback::capture(&mut app);
    assert!(
        near(shot.px(40, 40), CHILD),
        "child emitted inside p2 after dropping p1 must render at p2's (32, 32), got {:?}",
        shot.px(40, 40)
    );
    assert!(
        near(shot.px(8, 40), OUTER),
        "p1 at (0, 32) must not receive p2's child, got {:?}",
        shot.px(8, 40)
    );
}
