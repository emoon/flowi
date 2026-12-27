//! Regression tests for Rust `Application` and embedded-host FFI guards:
//! - `Font::load*`, `Icon::load`, `Image::*`, and `DynamicImage` refuse calls without a UI
//!   context and off the `Application`'s thread.
//! - Embedded frame-state guards reject double `begin_frame`, unstarted `end_frame`, and mid-frame
//!   `push_input`.
//! - `InputEvent::TextInput` borrows `&str` across the synchronous C copy.
//! - `set_ui_zoom` rejects non-finite and non-positive values.
//! - Headless-only harness methods panic on embedded applications.

mod common;

use std::thread;

use flowi::{
    Application, BackgroundMode, Color, DynamicImage, DynamicImageBuffer, EmbeddedSettings, Image,
    ImageFilter, ImageHandle, ImageOpts, InputEvent, Key, MouseButton, Painter,
    PainterDynamicImage, SafeTextInputEvent,
};

fn assert_dynamic_image_calls_panic(needle: &str) {
    let buf = DynamicImageBuffer::new(2, 2);
    assert!(common::panics(needle, || {
        // SAFETY: the guard panics before C reads `buf`.
        unsafe { DynamicImage::new(&buf, ImageOpts::default()) }
    }));
    assert!(common::panics(needle, || {
        // SAFETY: the guard panics before C reads `buf`.
        unsafe {
            Painter::dynamic_image(PainterDynamicImage {
                x: 0.0,
                y: 0.0,
                w: 2.0,
                h: 2.0,
                buffer: &buf,
                color: Color::rgb(255, 255, 255),
                filter: ImageFilter::Linear,
                fill_container: false,
                src_rect: None,
            })
        }
    }));
}

fn assert_embedded_frame_and_input_guards(app: &mut Application) {
    assert!(
        common::panics("without an active frame", || app.end_frame()),
        "end_frame without begin_frame must panic"
    );

    // Borrowed TextInput text is copied synchronously by C, so dropping the String before
    // begin_frame is completely safe.
    let typed = String::from("abc");
    app.push_input(InputEvent::TextInput(SafeTextInputEvent {
        text: &typed,
        timestamp: 7,
    }));
    drop(typed);

    app.begin_frame(1.0 / 60.0);
    assert!(
        common::panics("frame is already open", || app.begin_frame(1.0 / 60.0)),
        "nested begin_frame must panic"
    );
    assert!(
        common::panics("between frames", || {
            app.push_input(InputEvent::TextInput(SafeTextInputEvent {
                text: "mid-frame",
                timestamp: 8,
            }))
        }),
        "push_input while a frame is open must panic"
    );
    app.end_frame();
}

fn assert_zoom_validation(app: &Application) {
    for bad in [0.0f32, -1.0, f32::NAN, f32::INFINITY, f32::NEG_INFINITY] {
        assert!(
            common::panics("finite positive zoom", || app.set_ui_zoom(bad)),
            "set_ui_zoom({bad}) must panic"
        );
    }
    app.set_ui_zoom(1.25);
}

fn assert_headless_methods_refused_on_embedded(app: &mut Application) {
    assert!(common::panics("Application::embedded", || app.inject_mouse_move(1, 2)));
    assert!(common::panics("Application::embedded", || app
        .inject_mouse_button(MouseButton::Left, true)));
    assert!(common::panics("Application::embedded", || app.inject_key(Key::A, true)));
    assert!(common::panics("Application::embedded", || app.inject_mouse_delta(1.0, 2.0)));
    assert!(common::panics("Application::embedded", || app.inject_wheel(0.0, 1.0)));
    assert!(common::panics("Application::embedded", || app
        .inject_drop_file("a", 0.0, 0.0)));
    assert!(common::panics("Application::embedded", || app.set_test_dt(0.016)));
    assert!(common::panics("Application::embedded", || app.headless_cursor_shape()));
    assert!(common::panics("Application::embedded", || app
        .headless_relative_mouse_mode()));
    assert!(common::panics("Application::embedded", || app.headless_last_warp()));
}

#[test]
fn app_and_host_soundness_guards() {
    common::assert_safe_resource_calls_panic("requires");
    assert_dynamic_image_calls_panic("requires");

    let mut app = Application::embedded(EmbeddedSettings::new(64, 48)).expect("embedded flowi");

    thread::scope(|scope| {
        scope
            .spawn(|| {
                let needle = "must run on the thread that owns the live Application";
                common::assert_safe_resource_calls_panic(needle);
                assert_dynamic_image_calls_panic(needle);
                common::assert_mount_resource_calls_panic(needle, BackgroundMode::Regular);
            })
            .join()
            .unwrap();
    });

    assert_embedded_frame_and_input_guards(&mut app);
    assert_zoom_validation(&app);
    assert_headless_methods_refused_on_embedded(&mut app);

    assert!(common::panics("requires an active UI frame", || {
        Image::new(ImageHandle::INVALID, ImageOpts::default())
    }));
    assert_dynamic_image_calls_panic("requires an active UI frame");

    drop(app);

    assert!(
        common::panics("positive dimensions", || Application::new(0, 100, true)),
        "zero width Application::new must panic"
    );
    let headless = Application::new(64, 48, true);
    assert_zoom_validation(&headless);
}
