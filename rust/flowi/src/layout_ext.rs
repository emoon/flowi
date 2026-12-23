//! Layout containers with a hand-built config.
//!
//! The `col!` / `row!` macros cover most of what a UI draws. A container they
//! cannot express (asymmetric padding, a config built up conditionally) uses
//! the raw [`Layout::start`] / [`Layout::configure`] / [`Layout::end`] trio.
//! The container helpers here wrap that trio in a closure whose end call runs
//! on drop, so an early return or unwind still closes the container.
//!
//! The config builders each name only the one or two fields that vary,
//! leaving the rest at their zero default.

use crate::{
    Color, CornerRadius, DropdownConfig, Layout, LayoutConfig, LayoutEndGuard, LayoutId,
    LayoutPadding, TextConfig, TextVAlign, WidgetConfig,
};

fn run_container<R>(config: LayoutConfig, body: impl FnOnce() -> R) -> R {
    Layout::configure(config);
    let _end = LayoutEndGuard::new();
    body()
}

/// Run `body` inside a layout container identified by `id`.
///
/// The container closes when `body` returns, including on an early return or an
/// unwind.
pub fn container<'a, R>(
    id: impl Into<LayoutId<'a>>,
    config: LayoutConfig,
    body: impl FnOnce() -> R,
) -> R {
    Layout::start(id);
    run_container(config, body)
}

/// Run `body` inside an anonymous layout container, for the containers that are
/// pure structure and never need to be looked up by id.
pub fn container_auto<R>(config: LayoutConfig, body: impl FnOnce() -> R) -> R {
    Layout::start_auto();
    run_container(config, body)
}

/// Padding given per edge, in left, right, top, bottom order. This is the
/// struct's field order, which differs from CSS's clockwise order.
#[inline]
pub fn padding(left: u16, right: u16, top: u16, bottom: u16) -> LayoutPadding {
    LayoutPadding {
        left,
        right,
        top,
        bottom,
    }
}

/// Padding on the left and right edges only.
#[inline]
pub fn padding_h(amount: u16) -> LayoutPadding {
    LayoutPadding::from((0, amount))
}

/// The same padding on all four edges.
#[inline]
pub fn padding_all(amount: u16) -> LayoutPadding {
    LayoutPadding::from(amount)
}

/// Separate horizontal and vertical padding. The arguments are horizontal
/// first, the reverse of `LayoutPadding::from((vertical, horizontal))`.
#[inline]
pub fn padding_hv(horizontal: u16, vertical: u16) -> LayoutPadding {
    LayoutPadding::from((vertical, horizontal))
}

/// Zero padding on every edge.
#[inline]
pub fn padding_none() -> LayoutPadding {
    LayoutPadding::from(0)
}

/// Styled text in `color` at `size`, with every other field at its default.
/// `valign` is `Baseline`, not centred.
///
/// A `size` of zero selects the font's own size.
pub fn text_config(color: Color, size: u16) -> TextConfig {
    TextConfig {
        font_size: size,
        color,
        valign: TextVAlign::Baseline,
        ..TextConfig::default()
    }
}

/// The zeroed widget config with its id overridden.
///
/// Widgets whose label is empty, or which appear more than once in a frame,
/// need an explicit id. Without one they derive the same id from the same
/// label and collide.
///
/// The id is borrowed for the duration of the widget call, so a literal or any
/// string that lives across the call will do.
pub fn widget_config(id_override: &str) -> WidgetConfig<'_> {
    WidgetConfig {
        id_override,
        ..WidgetConfig::default()
    }
}

/// A dropdown with zero defaults, its popup width, and the caller's
/// widget config.
///
/// `min_width` of zero takes flowi's own default width.
pub fn dropdown_config(min_width: f32, widget: WidgetConfig<'_>) -> DropdownConfig<'_> {
    DropdownConfig {
        min_width,
        widget,
        ..DropdownConfig::default()
    }
}

/// The same radius on all four corners.
#[inline]
pub fn corner_radius(value: f32) -> CornerRadius {
    CornerRadius::uniform(value)
}

/// Rounding on the top two corners only, the shape of a bar that caps a panel.
#[inline]
pub fn corner_radius_top(value: f32) -> CornerRadius {
    CornerRadius {
        tl: value,
        tr: value,
        bl: 0.0,
        br: 0.0,
    }
}

/// Rounding on the bottom two corners only.
#[inline]
pub fn corner_radius_bottom(value: f32) -> CornerRadius {
    CornerRadius {
        tl: 0.0,
        tr: 0.0,
        bl: value,
        br: value,
    }
}

/// Fully transparent, the colour of a container that paints nothing.
pub const TRANSPARENT: Color = Color::TRANSPARENT;
