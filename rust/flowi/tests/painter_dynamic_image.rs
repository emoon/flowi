//! `Painter::dynamic_image` draws a `DynamicImageBuffer` into a destination rectangle with a filter
//! in the active element's painter command order.

use flowi::{
    Application, Color, DynamicImageBuffer, EmbeddedSettings, ImageFilter, Layout, LayoutConfig,
    LayoutSizing, LayoutSizingAxis, Painter, PainterDynamicImage,
};

const WIDTH: u32 = 64;
const HEIGHT: u32 = 64;

fn sample_rgb(app: &Application, x: usize, y: usize) -> [u8; 3] {
    let pixels = app.pixels().expect("software backend reads back");
    let row = pixels.rows().nth(y).expect("row in bounds");
    let off = x * 3;
    [row[off], row[off + 1], row[off + 2]]
}

#[test]
fn painter_dynamic_image_scales_with_nearest_filter_and_interleaves_with_painter_ops() {
    let mut app =
        Application::embedded(EmbeddedSettings::new(WIDTH, HEIGHT)).expect("embedded flowi");
    let mut buffer = DynamicImageBuffer::new(2, 2);
    buffer.pixels_mut().copy_from_slice(&[
        255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255,
    ]);

    app.begin_frame(1.0 / 60.0);
    Layout::start_auto();
    Layout::configure(LayoutConfig {
        sizing: LayoutSizing::new(LayoutSizingAxis::GROW, LayoutSizingAxis::GROW),
        ..LayoutConfig::default()
    });
    Painter::rect(0.0, 0.0, 64.0, 64.0, Color::rgb(128, 128, 128));
    // SAFETY: `buffer` outlives this frame and is not written until after `end_frame()`.
    unsafe {
        Painter::dynamic_image(PainterDynamicImage {
            x: 0.0,
            y: 0.0,
            w: 64.0,
            h: 64.0,
            buffer: &buffer,
            color: Color::rgb(255, 255, 255),
            filter: ImageFilter::Nearest,
            fill_container: false,
        });
    }
    Painter::rect(48.0, 48.0, 16.0, 16.0, Color::rgb(255, 255, 0));
    Layout::end();
    app.end_frame();

    assert_eq!(sample_rgb(&app, 31, 31), [255, 0, 0]);
    assert_eq!(sample_rgb(&app, 32, 31), [0, 255, 0]);
    assert_eq!(sample_rgb(&app, 31, 32), [0, 0, 255]);
    assert_eq!(sample_rgb(&app, 32, 32), [255, 255, 255]);
    assert_eq!(sample_rgb(&app, 56, 56), [255, 255, 0]);

    // First-frame fill_container on a GROW element resolves to the element's laid-out bounds.
    app.begin_frame(1.0 / 60.0);
    Layout::start_auto();
    Layout::configure(LayoutConfig {
        sizing: LayoutSizing::new(LayoutSizingAxis::GROW, LayoutSizingAxis::GROW),
        ..LayoutConfig::default()
    });
    // SAFETY: `buffer` outlives this frame and is not written until after `end_frame()`.
    unsafe {
        Painter::dynamic_image(PainterDynamicImage {
            x: 0.0,
            y: 0.0,
            w: 0.0,
            h: 0.0,
            buffer: &buffer,
            color: Color::rgb(255, 255, 255),
            filter: ImageFilter::Nearest,
            fill_container: true,
        });
    }
    Layout::end();
    app.end_frame();

    assert_eq!(sample_rgb(&app, 31, 31), [255, 0, 0]);
    assert_eq!(sample_rgb(&app, 32, 31), [0, 255, 0]);
    assert_eq!(sample_rgb(&app, 31, 32), [0, 0, 255]);
    assert_eq!(sample_rgb(&app, 60, 60), [255, 255, 255]);
}
