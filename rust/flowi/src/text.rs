//! Styled layout-participating text ([`Text`], [`TextConfig`], and [`text_styled`]).

use crate::{abi, generated, Color, FontId, Overflow, TextMetrics, TextStyle, TextVAlign};

/// Per-call styling for [`Text::styled`] and [`text_styled`]. Build one with ..Default::default() and set only the fields you
/// care about; [`Default`] is [`valign`](Self::valign) = [`TextVAlign::Center`] and every other field zero.
/// A zero field means "use the fallback": [`font`](Self::font) None → the active font, [`font_size`](Self::font_size) 0 → the
/// font's default size, [`no_wrap`](Self::no_wrap) false → word wrap. [`color`](Self::color) has no
/// fallback: a zeroed colour is transparent, so set it for visible text.
#[derive(Copy, Clone, Debug)]
pub struct TextConfig {
    /// Font override; None uses the active font.
    pub font: Option<FontId>,
    /// Pixel size; 0 uses the font's default size.
    pub font_size: u16,
    /// Text colour. Zeroed (transparent) by default, so set it for visible text.
    pub color: Color,
    /// Extra spacing between glyphs, in px.
    pub letter_spacing: u16,
    /// Line height in px; 0 uses the font metric.
    pub line_height: u16,
    /// Vertical alignment within the line box. Defaults to [`TextVAlign::Center`].
    pub valign: TextVAlign,
    /// Disable word wrap (single line) when true.
    pub no_wrap: bool,
    /// Single-line overflow handling. Defaults to [`Overflow::Clip`] (hard-clip); [`Overflow::Elide`] truncates
    /// to the longest fitting prefix and appends an ellipsis.
    pub overflow: Overflow,
}

impl Default for TextConfig {
    fn default() -> Self {
        TextConfig {
            font: None,
            font_size: 0,
            color: Color::TRANSPARENT,
            letter_spacing: 0,
            line_height: 0,
            valign: TextVAlign::Center,
            no_wrap: false,
            overflow: Overflow::Clip,
        }
    }
}

impl From<TextConfig> for abi::TextConfig {
    /// Lower to the raw [`abi::TextConfig`] the seam takes. `font: None` becomes `font_id: 0` (active font).
    fn from(config: TextConfig) -> Self {
        abi::TextConfig {
            font_id: config.font.map_or(0, |f| f.0),
            font_size: config.font_size,
            color: config.color,
            letter_spacing: config.letter_spacing,
            line_height: config.line_height,
            valign: config.valign,
            no_wrap: config.no_wrap,
            overflow: config.overflow,
        }
    }
}

impl Default for abi::TextConfig {
    /// `TextVAlign::Center` and every other field zero, matching [`TextConfig::default`].
    fn default() -> Self {
        TextConfig::default().into()
    }
}

/// Text that takes part in the layout.
///
/// Call [`Text::emit`] for plain text, or [`Text::styled`] to choose the font, size, color and wrapping. Use
/// [`Text::measure`] to get the size of a line without drawing it.
pub struct Text;

impl Text {
    /// Adds text in the theme's primary color as a child of the current container.
    #[inline]
    pub fn emit(text: impl AsRef<str>) {
        generated::text::Text::emit(text)
    }

    /// Adds text styled by `config` as a child of the current container.
    ///
    /// Accepts either [`TextConfig`] or [`abi::TextConfig`].
    #[inline]
    pub fn styled(text: impl AsRef<str>, config: impl Into<abi::TextConfig>) {
        generated::text::Text::styled(text, config.into())
    }

    /// Measures a single line of text without drawing it.
    ///
    /// The result matches what [`Painter::text_styled`](crate::Painter::text_styled) draws with the same `style`. A font that is not loaded
    /// measures as all zeroes.
    #[inline]
    pub fn measure(text: impl AsRef<str>, style: TextStyle) -> TextMetrics {
        generated::text::Text::measure(text, style)
    }

    /// Returns the byte offset of the character under `x` in a single line of `text`.
    ///
    /// `x` is measured in logical pixels from the left edge of the line, and the line is laid out as
    /// [`Text::measure`] and [`Painter::text_styled`](crate::Painter::text_styled) lay it out with the same `style`. An `x` before the line gives
    /// 0 and an `x` past its end gives the length of `text`. A font that is not loaded gives 0.
    #[inline]
    pub fn x_to_offset(text: impl AsRef<str>, style: TextStyle, x: f32) -> u32 {
        generated::text::Text::x_to_offset(text, style, x)
    }

    /// Returns the x of the left edge of the character at byte `offset` in a single line of `text`.
    ///
    /// The result is in logical pixels from the left edge of the line, laid out as for [`Text::x_to_offset`]. An
    /// `offset` inside a UTF-8 sequence gives the next character, and one at or past the end of `text` gives the
    /// width of the line. A font that is not loaded gives 0.
    #[inline]
    pub fn offset_to_x(text: impl AsRef<str>, style: TextStyle, offset: u32) -> f32 {
        generated::text::Text::offset_to_x(text, style, offset)
    }
}

/// Emit a configurable layout-participating text element, convenience wrapper over
/// [`Text::styled`]. Like the plain [`Text::emit`], the run lays out as a normal element inside the
/// current container; unlike it, config carries per-call font, size, colour, spacing, vertical alignment, and
/// wrap control. Build config with [`TextConfig::default`] plus the fields you want (e.g. TextConfig { color,
/// valign, ..Default::default() }). Call inside a frame callback within a layout scope. Accepts any
/// `impl AsRef<str>`; the bytes are copied into the per-frame arena, so temporaries (e.g. a format! result) are
/// fine, and callers never construct a RawStr.
pub fn text_styled(text: impl AsRef<str>, config: TextConfig) {
    Text::styled(text, config)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn text_config_default_and_from_abi_conversion() {
        let abi_default = abi::TextConfig::default();
        let from_default = abi::TextConfig::from(TextConfig::default());
        assert_eq!(abi_default.font_id, 0);
        assert_eq!(abi_default.font_size, 0);
        assert_eq!(abi_default.color, Color::TRANSPARENT);
        assert_eq!(abi_default.letter_spacing, 0);
        assert_eq!(abi_default.line_height, 0);
        assert_eq!(abi_default.valign, TextVAlign::Center);
        assert!(!abi_default.no_wrap);
        assert_eq!(abi_default.overflow, Overflow::Clip);

        assert_eq!(from_default.font_id, abi_default.font_id);
        assert_eq!(from_default.font_size, abi_default.font_size);
        assert_eq!(from_default.color, abi_default.color);
        assert_eq!(from_default.letter_spacing, abi_default.letter_spacing);
        assert_eq!(from_default.line_height, abi_default.line_height);
        assert_eq!(from_default.valign, abi_default.valign);
        assert_eq!(from_default.no_wrap, abi_default.no_wrap);
        assert_eq!(from_default.overflow, abi_default.overflow);

        let custom = TextConfig {
            font: Some(FontId(7)),
            font_size: 18,
            color: Color::rgb(10, 20, 30),
            letter_spacing: 2,
            line_height: 24,
            valign: TextVAlign::Top,
            no_wrap: true,
            overflow: Overflow::Elide,
        };
        let converted: abi::TextConfig = custom.into();
        assert_eq!(converted.font_id, 7);
        assert_eq!(converted.font_size, 18);
        assert_eq!(converted.color, Color::rgb(10, 20, 30));
        assert_eq!(converted.letter_spacing, 2);
        assert_eq!(converted.line_height, 24);
        assert_eq!(converted.valign, TextVAlign::Top);
        assert!(converted.no_wrap);
        assert_eq!(converted.overflow, Overflow::Elide);
    }
}
