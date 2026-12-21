//! Pure-Rust ABI types shared by Flowi's versioned plugin services.

pub mod foundation;
mod raw_str;
pub mod service;
pub mod toolkit;

pub use foundation::math_data::{Color, Vec2};
pub use raw_str::RawStr;
pub use service::widgets_v1::*;
pub use toolkit::signal::Signal;

impl Color {
    /// Fully transparent (all channels zero).
    pub const TRANSPARENT: Color = Color::rgba(0, 0, 0, 0);

    /// Opaque RGB color (`a = 255`).
    #[inline(always)]
    pub const fn rgb(r: u8, g: u8, b: u8) -> Color {
        Color { r, g, b, a: 255 }
    }

    /// RGBA color from 8-bit channels.
    #[inline(always)]
    pub const fn rgba(r: u8, g: u8, b: u8, a: u8) -> Color {
        Color { r, g, b, a }
    }

    /// This color with its alpha channel replaced by `a`.
    #[inline(always)]
    pub const fn with_alpha(self, a: u8) -> Color {
        Color { a, ..self }
    }
}

impl Default for Color {
    #[inline(always)]
    fn default() -> Color {
        Color::TRANSPARENT
    }
}

impl PartialEq for Color {
    #[inline(always)]
    fn eq(&self, other: &Self) -> bool {
        (self.r, self.g, self.b, self.a) == (other.r, other.g, other.b, other.a)
    }
}

impl Eq for Color {}

impl Vec2 {
    /// The origin `(0.0, 0.0)`.
    pub const ZERO: Vec2 = Vec2 { x: 0.0, y: 0.0 };

    /// Construct a 2D vector from `(x, y)`.
    #[inline(always)]
    pub const fn new(x: f32, y: f32) -> Vec2 {
        Vec2 { x, y }
    }
}

impl Default for Vec2 {
    #[inline(always)]
    fn default() -> Vec2 {
        Vec2::ZERO
    }
}
