//! The scroll and floating macro expansions type-check and the engine accepts the configs; pixels are not
//! asserted.

use std::sync::Mutex;

use flowi::{
    col, element_id, element_state, fixed, floating, grow, scroll, Application, EmbeddedSettings,
    FloatingAttachPoint, FloatingAttachTo, FloatingPointerCapture, Item, ItemFlags,
    ScrollbarDisplayMode,
};

static APP_LOCK: Mutex<()> = Mutex::new(());

#[test]
fn macros_scroll_and_floating_run() {
    let _guard = APP_LOCK.lock().unwrap_or_else(|e| e.into_inner());
    let mut app = Application::new(64, 64, true);

    let mut state = ();
    assert!(
        app.tick(&mut state, |_: &mut ()| {
            col! { "root", width: grow!(), height: grow!() {
                // A taller-than-viewport child makes overflow meaningful.
                scroll! { "scroller", width: fixed!(40.0), height: fixed!(30.0),
                          scrollbar: true, scrollbar_mode: ScrollbarDisplayMode::Always {
                    col! { width: grow!(), height: fixed!(80.0), color: [10, 20, 30] {} }
                }}
                // The three attach/capture fields carry non-default values (defaults are Capture / LeftTop /
                // LeftTop).
                floating! { "popup", width: fixed!(20.0), height: fixed!(20.0), offset: [5.0, 5.0], z_index: 1,
                            pointer_capture: FloatingPointerCapture::Passthrough,
                            element_attach: FloatingAttachPoint::RightBottom,
                            parent_attach: FloatingAttachPoint::CenterCenter {
                    col! { width: grow!(), height: grow!(), color: [200, 200, 200] {} }
                }}
            }}
        }),
        "first tick should keep running"
    );

    let pv = app.read_pixels().expect("render backend readback");
    assert_eq!(pv.pixels.len(), 64 * 64 * 3, "tightly-packed RGB24");
}

#[test]
fn floating_macro_parent_id_anchors_to_element() {
    let _guard = APP_LOCK.lock().unwrap_or_else(|e| e.into_inner());
    let mut app = Application::embedded(EmbeddedSettings::new(200, 160)).expect("embedded flowi");
    let anchor_id = element_id("anchor_box", 0);

    for _ in 0..3 {
        app.begin_frame(1.0 / 60.0);
        col! { "root", width: grow!(), height: grow!(), padding: [12, 0, 0, 18] {
            let _ = Item::behavior("anchor_box", ItemFlags::empty());
            col! { "anchor_box", width: fixed!(60.0), height: fixed!(24.0) {} }
            let _ = Item::behavior("anchored_float", ItemFlags::empty());
            floating! { "anchored_float",
                        width: fixed!(40.0),
                        height: fixed!(20.0),
                        attach: FloatingAttachTo::Element,
                        parent_id: anchor_id,
                        element_attach: FloatingAttachPoint::LeftTop,
                        parent_attach: FloatingAttachPoint::LeftBottom,
                        offset: [3.0, 5.0],
                        z_index: 10 {
                col! { width: grow!(), height: grow!(), color: [180, 180, 180] {} }
            }}
        }}
        app.end_frame();
    }

    app.begin_frame(1.0 / 60.0);
    let anchor = element_state("anchor_box");
    let floated = element_state("anchored_float");
    app.end_frame();

    assert!(anchor.found && floated.found);
    assert!(
        (floated.pos.x - (anchor.pos.x + 3.0)).abs() < 1.0,
        "expected anchored x={}, got {}",
        anchor.pos.x + 3.0,
        floated.pos.x
    );
    assert!(
        (floated.pos.y - (anchor.pos.y + anchor.size.y + 5.0)).abs() < 1.0,
        "expected anchored y={}, got {}",
        anchor.pos.y + anchor.size.y + 5.0,
        floated.pos.y
    );
}
