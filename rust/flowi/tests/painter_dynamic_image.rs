//! `Painter::dynamic_image` draws a `DynamicImageBuffer` into a destination rectangle with a filter
//! in the active element's painter command order.

use std::sync::Mutex;

use flowi::{
    Application, Color, DynamicImageBuffer, EmbeddedSettings, ImageFilter, Layout, LayoutConfig,
    LayoutSizing, LayoutSizingAxis, Painter, PainterDynamicImage, SrcRect,
};

static APP_LOCK: Mutex<()> = Mutex::new(());

const WIDTH: u32 = 64;
const HEIGHT: u32 = 64;

fn sample_rgb(app: &mut Application, x: usize, y: usize) -> [u8; 3] {
    let pixels = app.pixels().expect("software backend reads back");
    let row = pixels.rows().nth(y).expect("row in bounds");
    let off = x * 3;
    [row[off], row[off + 1], row[off + 2]]
}

#[test]
fn painter_dynamic_image_scales_with_nearest_filter_and_interleaves_with_painter_ops() {
    let _guard = APP_LOCK.lock().unwrap_or_else(|e| e.into_inner());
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
            src_rect: None,
        });
    }
    Painter::rect(48.0, 48.0, 16.0, 16.0, Color::rgb(255, 255, 0));
    Layout::end();
    app.end_frame();

    assert_eq!(sample_rgb(&mut app, 31, 31), [255, 0, 0]);
    assert_eq!(sample_rgb(&mut app, 32, 31), [0, 255, 0]);
    assert_eq!(sample_rgb(&mut app, 31, 32), [0, 0, 255]);
    assert_eq!(sample_rgb(&mut app, 32, 32), [255, 255, 255]);
    assert_eq!(sample_rgb(&mut app, 56, 56), [255, 255, 0]);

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
            src_rect: None,
        });
    }
    Layout::end();
    app.end_frame();

    assert_eq!(sample_rgb(&mut app, 31, 31), [255, 0, 0]);
    assert_eq!(sample_rgb(&mut app, 32, 31), [0, 255, 0]);
    assert_eq!(sample_rgb(&mut app, 31, 32), [0, 0, 255]);
    assert_eq!(sample_rgb(&mut app, 60, 60), [255, 255, 255]);
}

fn build_4x4_palette_buffer() -> DynamicImageBuffer {
    let mut buffer = DynamicImageBuffer::new(4, 4);
    let px = buffer.pixels_mut();
    for y in 0..4usize {
        for x in 0..4usize {
            let rgb = match (x, y) {
                (1, 1) => [255, 0, 0],
                (2, 1) => [0, 255, 0],
                (1, 2) => [0, 0, 255],
                (2, 2) => [255, 255, 0],
                (3, 3) => [255, 0, 255],
                _ => [80, 80, 80],
            };
            let off = (y * 4 + x) * 4;
            px[off..off + 4].copy_from_slice(&[rgb[0], rgb[1], rgb[2], 255]);
        }
    }
    buffer
}

fn draw_cropped_image(dst: [f32; 4], buffer: &DynamicImageBuffer, src_rect: Option<SrcRect>) {
    // SAFETY: Caller keeps `buffer` alive and unmodified until `app.end_frame()` returns.
    unsafe {
        Painter::dynamic_image(PainterDynamicImage {
            x: dst[0],
            y: dst[1],
            w: dst[2],
            h: dst[3],
            buffer,
            color: Color::rgb(255, 255, 255),
            filter: ImageFilter::Nearest,
            fill_container: false,
            src_rect,
        });
    }
}

#[test]
fn painter_dynamic_image_src_rect_crops_clamps_and_scales() {
    let _guard = APP_LOCK.lock().unwrap_or_else(|e| e.into_inner());
    let mut app =
        Application::embedded(EmbeddedSettings::new(WIDTH, HEIGHT)).expect("embedded flowi");
    let buffer = build_4x4_palette_buffer();

    app.begin_frame(1.0 / 60.0);
    Layout::start_auto();
    Layout::configure(LayoutConfig {
        sizing: LayoutSizing::new(LayoutSizingAxis::GROW, LayoutSizingAxis::GROW),
        ..LayoutConfig::default()
    });
    Painter::rect(0.0, 0.0, 64.0, 64.0, Color::rgb(10, 20, 30));
    draw_cropped_image(
        [0.0, 0.0, 16.0, 16.0],
        &buffer,
        Some(SrcRect::new(1.0, 1.0, 2.0, 2.0)),
    );
    draw_cropped_image(
        [20.0, 0.0, 8.0, 8.0],
        &buffer,
        Some(SrcRect::new(3.0, 3.0, 5.0, 5.0)),
    );
    draw_cropped_image(
        [32.0, 0.0, 8.0, 8.0],
        &buffer,
        Some(SrcRect::new(10.0, 10.0, 4.0, 4.0)),
    );
    draw_cropped_image(
        [0.0, 20.0, 16.0, 16.0],
        &buffer,
        Some(SrcRect::new(1.0, 1.0, 0.0, 2.0)),
    );
    Layout::end();
    app.end_frame();

    assert_eq!(sample_rgb(&mut app, 0, 0), [255, 0, 0]);
    assert_eq!(sample_rgb(&mut app, 8, 0), [0, 255, 0]);
    assert_eq!(sample_rgb(&mut app, 0, 8), [0, 0, 255]);
    assert_eq!(sample_rgb(&mut app, 15, 15), [255, 255, 0]);
    assert_eq!(sample_rgb(&mut app, 24, 4), [255, 0, 255]);
    assert_eq!(sample_rgb(&mut app, 36, 4), [10, 20, 30]);
    assert_eq!(sample_rgb(&mut app, 0, 20), [80, 80, 80]);
    assert_eq!(sample_rgb(&mut app, 5, 25), [255, 0, 0]);
}
