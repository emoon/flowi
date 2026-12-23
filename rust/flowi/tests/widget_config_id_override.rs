use std::sync::Mutex;

use flowi::{
    col, element_state, grow, row, Application, Button, Checkbox, CheckboxConfig, WidgetConfig,
};

mod common;

static APP_LOCK: Mutex<()> = Mutex::new(());

// The label's auto-derived id must be displaced by the override.
const OVERRIDE_ID: &str = "wc_custom_button";
const LABEL: &str = "Click me";

// The button sits at the layout origin, so (10,10) is inside it at ui_scale 1.0.
const HIT_X: i32 = 10;
const HIT_Y: i32 = 10;

#[derive(Default)]
struct Probe {
    override_found: bool,
    label_found: bool,
    hovered: bool,
}

fn frame(p: &mut Probe) {
    col! { width: grow!(), height: grow!() {
        row! { {
            let sig = Button::new(
                LABEL,
                WidgetConfig {
                    id_override: OVERRIDE_ID,
                    ..Default::default()
                },
            );
            p.hovered = sig.hovered;
        } }
    }}
    p.override_found = element_state(OVERRIDE_ID).found;
    p.label_found = element_state(LABEL).found;
}

#[test]
fn headless_widget_config_id_override() {
    let _guard = APP_LOCK.lock().unwrap_or_else(|e| e.into_inner());
    let mut app = Application::new(200, 120, true);
    let mut probe = Probe::default();

    // The pulled state reflects the previous frame's resolved layout, so settle a few frames
    // with the cursor parked over the button.
    app.inject_mouse_move(HIT_X, HIT_Y);
    common::tick_n(&mut app, &mut probe, frame, 4, "settle");

    assert!(
        probe.override_found,
        "the button should lay out under its `id_override` (\"{OVERRIDE_ID}\"), so the pulled element state finds it"
    );
    assert!(
        !probe.label_found,
        "the label-derived id (\"{LABEL}\") must not be registered once `id_override` is set"
    );
    assert!(
        probe.hovered,
        "a button with a non-default config should still hover when the cursor is over it"
    );
}

#[derive(Default)]
struct CollidingProbe {
    clicked: [bool; 2],
    checked: [bool; 2],
    btn_bounds: [(f32, f32, f32, f32); 2],
    override_found: [bool; 2],
    plain_label_found: bool,
}

fn colliding_frame(p: &mut CollidingProbe) {
    col! { width: grow!(), height: grow!(), gap: 8 {
        for i in 0..2 {
            let idx = (i + 1) as i32;
            let sig = Button::new(
                "Apply",
                WidgetConfig {
                    id_index: idx,
                    ..Default::default()
                },
            );
            p.clicked[i] |= sig.clicked;

            let _ = Button::new(
                "Row",
                WidgetConfig {
                    id_override: "shared_row_btn",
                    id_index: idx,
                    ..Default::default()
                },
            );

            let _ = Checkbox::new(
                "Flag",
                &mut p.checked[i],
                CheckboxConfig {
                    widget: WidgetConfig {
                        id_index: idx,
                        ..Default::default()
                    },
                    ..Default::default()
                },
            );
        }
    }}
    for i in 0..2 {
        let idx = (i + 1) as i32;
        let st = element_state(("Apply", idx));
        p.btn_bounds[i] = (st.pos.x, st.pos.y, st.size.x, st.size.y);
        p.override_found[i] = element_state(("shared_row_btn", idx)).found;
    }
    p.plain_label_found = element_state("Apply").found;
}

#[test]
fn headless_widget_config_id_index_disambiguates_colliding_labels() {
    let _guard = APP_LOCK.lock().unwrap_or_else(|e| e.into_inner());
    let mut app = Application::new(240, 400, true);
    let mut probe = CollidingProbe::default();

    common::tick_n(&mut app, &mut probe, colliding_frame, 3, "settle");

    assert!(probe.btn_bounds[0].2 > 0.0 && probe.btn_bounds[1].2 > 0.0);
    assert!(
        probe.btn_bounds[1].1 > probe.btn_bounds[0].1,
        "indexed buttons with the same label must occupy distinct rows"
    );
    assert!(
        probe.override_found[0] && probe.override_found[1],
        "override_found={:?}, bounds={:?}, plain={}",
        probe.override_found,
        probe.btn_bounds,
        probe.plain_label_found
    );
    assert!(
        !probe.plain_label_found,
        "non-zero id_index must not collide with index 0"
    );

    let (x, y, w, h) = probe.btn_bounds[1];
    let cx = (x + w * 0.5) as i32;
    let cy = (y + h * 0.5) as i32;
    common::click_at(&mut app, &mut probe, colliding_frame, cx, cy);

    assert!(
        !probe.clicked[0],
        "first button must not click when second is clicked"
    );
    assert!(
        probe.clicked[1],
        "second indexed button must receive the click"
    );
}
