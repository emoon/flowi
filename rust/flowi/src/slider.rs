//! Slider widgets ([`Slider`]) and their per-call [`SliderConfig`].
//!
//! SliderConfig::format is a printf template validated by the native formatter; an empty or
//! invalid one (including any containing an interior NUL byte) falls back to the per-type default.

use std::os::raw::c_char;

use crate::sys;

use crate::frame_thread::frame_thread_guard;
use crate::{Signal, WidgetConfig};

/// Per-call configuration for [`Slider::float`] / [`Slider::int`] (and the [`slider_float_with`] /
/// [`slider_int_with`] sugar over them). Build one with
/// ..Default::default() and set only what you need; [`vertical`](Self::vertical) +
/// [`logarithmic`](Self::logarithmic) together give a vertical logarithmic fader. [`Default`]: an empty
/// [`format`](Self::format) selects the per-type default ("%.2f" for float, "%d" for int) and every other
/// field is zero ([`step`](Self::step) 0.0 → auto, 1% of range).
#[derive(Copy, Clone)]
pub struct SliderConfig<'a> {
    /// printf format for the value readout; "" uses the per-type default ("%.2f" float, "%d" int).
    /// Must be literal text plus exactly one conversion matching the slider's type (%f/%.2f/%g etc. for
    /// float, %d/%03d for int; %% is a literal percent). A format with the wrong or extra conversions,
    /// or hazards like %s/%n, is silently ignored and the per-type default used instead.
    pub format: &'a str,
    /// Keyboard / mouse-wheel step; 0.0 auto-calculates 1% of the range.
    pub step: f32,
    /// Logarithmic taper, the volume-fader curve (linear when false).
    pub logarithmic: bool,
    /// Vertical orientation: up/down adjust the value, left/right navigate away (horizontal when false).
    pub vertical: bool,
    /// Track bar thickness in pixels; 0.0 keeps the default 8. A track thinner than
    /// [`thumb_size`](Self::thumb_size) centers vertically against the thumb, so the row stays the thumb's
    /// height either way.
    pub track_height: f32,
    /// Thumb diameter in pixels; 0.0 keeps the default 24. Also the track row's height, and the span the
    /// thumb travels short of so it reaches neither edge.
    pub thumb_size: f32,
    /// Shared widget config: id override, explicit colours, variant/size token, focus and tab order,
    /// per-widget theme override.
    pub widget: WidgetConfig<'a>,
}

impl Default for SliderConfig<'_> {
    fn default() -> Self {
        SliderConfig {
            format: "",
            step: 0.0,
            logarithmic: false,
            vertical: false,
            track_height: 0.0,
            thumb_size: 0.0,
            widget: WidgetConfig::default(),
        }
    }
}

impl SliderConfig<'_> {
    /// Lower to the FFI [`sys::SliderConfig`]. fmt is the NUL-terminated copy of
    /// [`format`](Self::format) (empty when it contains an interior NUL), and must outlive the slider
    /// call. The widget half copies its strings into the per-frame arena, so this must run inside a
    /// frame callback.
    fn to_sys(self, fmt: &std::ffi::CStr) -> sys::SliderConfig {
        sys::SliderConfig {
            format: slider_format_ptr(fmt),
            step: self.step,
            logarithmic: self.logarithmic,
            vertical: self.vertical,
            track_height: self.track_height,
            thumb_size: self.thumb_size,
            widget: self.widget.to_sys(),
        }
    }
}

/// The format pointer for a NUL-terminated template: the string itself, or null when empty.
/// C validates the template and selects the per-type default for null or empty strings.
fn slider_format_ptr(fmt: &std::ffi::CStr) -> *const c_char {
    if fmt.is_empty() {
        core::ptr::null()
    } else {
        fmt.as_ptr()
    }
}

fn lower_slider_format(fmt: &str) -> std::ffi::CString {
    std::ffi::CString::new(fmt).unwrap_or_default()
}

/// Slider widgets. Each method emits one slider for the current frame and returns its interaction
/// [`Signal`]; call them inside a frame callback.
pub struct Slider;

impl Slider {
    /// Emit a float slider for label bound to `*value` in `[min, max]` and return its interaction
    /// [`Signal`]. config selects the value-readout format, adjustment step, taper, orientation, and the
    /// shared widget settings. A [`format`](SliderConfig::format) that is not literal text plus exactly one
    /// float conversion is ignored and the per-type default ("%.2f") used instead.
    ///
    /// # Panics
    /// Panics when called off the thread that owns the live [`Application`](crate::Application).
    #[inline]
    pub fn float(
        label: impl AsRef<str>,
        value: &mut f32,
        min: f32,
        max: f32,
        config: SliderConfig,
    ) -> Signal {
        emit_slider(label.as_ref(), value, min, max, config)
    }

    /// Emit an integer slider for label bound to `*value` in `[min, max]` and return its interaction
    /// [`Signal`]. config behaves as for [`Slider::float`], except that a valid
    /// [`format`](SliderConfig::format) carries an integer conversion (the per-type default is "%d").
    ///
    /// # Panics
    /// Panics when called off the thread that owns the live [`Application`](crate::Application).
    #[inline]
    pub fn int(
        label: impl AsRef<str>,
        value: &mut i32,
        min: i32,
        max: i32,
        config: SliderConfig,
    ) -> Signal {
        emit_slider(label.as_ref(), value, min, max, config)
    }
}

/// The value types a slider binds, each lowering to its own native entry point.
trait SliderValue: Copy {
    const SITE: &'static str;

    /// # Safety
    /// Must run inside a frame callback on the frame thread, with `label` and `config` valid for the
    /// call and `value` pointing at a live value.
    unsafe fn emit(
        label: sys::RawStr,
        value: *mut Self,
        range: (Self, Self),
        config: sys::SliderConfig,
    ) -> Signal;
}

impl SliderValue for f32 {
    const SITE: &'static str = "Slider::float";

    unsafe fn emit(
        label: sys::RawStr,
        value: *mut f32,
        (min, max): (f32, f32),
        config: sys::SliderConfig,
    ) -> Signal {
        // SAFETY: forwarded from this method's contract.
        unsafe { sys::fl_slider_float_impl(label, value, min, max, config) }
    }
}

impl SliderValue for i32 {
    const SITE: &'static str = "Slider::int";

    unsafe fn emit(
        label: sys::RawStr,
        value: *mut i32,
        (min, max): (i32, i32),
        config: sys::SliderConfig,
    ) -> Signal {
        // SAFETY: forwarded from this method's contract.
        unsafe { sys::fl_slider_int_impl(label, value, min, max, config) }
    }
}

/// Emits one slider, with the label copied into the frame arena; an interior NUL in the format
/// yields an empty template (selecting the per-type default in C).
fn emit_slider<V: SliderValue>(
    label: &str,
    value: &mut V,
    min: V,
    max: V,
    config: SliderConfig,
) -> Signal {
    let fmt = lower_slider_format(config.format);
    let _frame = frame_thread_guard(V::SITE);
    // SAFETY: fl_frame_str copies the bytes into the frame arena before returning, so the borrow of
    // label only has to outlive the call; the copy stays valid for the rest of the frame. It asserts an
    // active frame, which this slot is emitted inside, and _frame keeps the call to the thread that
    // owns the frame context. value is a live &mut, and fmt outlives the call.
    unsafe {
        let label = sys::fl_frame_str(label.as_ptr() as *const c_char, label.len());
        V::emit(label, value, (min, max), config.to_sys(&fmt))
    }
}

/// Emit a float slider for label bound to a caller &mut, with the default config. Sugar over
/// [`Slider::float`]. The bound value is read and written in place each frame (drag, wheel, and
/// keyboard all flow back through the pointer). Like [`Button::new`](crate::Button::new), label accepts
/// any `impl AsRef<str>` copied into the per-frame arena; call inside a frame callback. For a fader (a
/// vertical, logarithmically tapered slider) use [`slider_float_with`] with a [`SliderConfig`] setting
/// vertical and logarithmic.
pub fn slider_float(label: impl AsRef<str>, value: &mut f32, min: f32, max: f32) -> Signal {
    slider_float_with(label, value, min, max, SliderConfig::default())
}

/// Emit a float slider with an explicit [`SliderConfig`], which is how to get a vertical logarithmic fader. See
/// [`slider_float`] for the binding contract. An invalid [`format`](SliderConfig::format) is silently
/// replaced by the per-type default, as for [`Slider::float`].
pub fn slider_float_with(
    label: impl AsRef<str>,
    value: &mut f32,
    min: f32,
    max: f32,
    config: SliderConfig,
) -> Signal {
    Slider::float(label, value, min, max, config)
}

/// Emit an integer slider for label bound to value, range `[min, max]`, default config. See
/// [`slider_float`] for the binding contract.
pub fn slider_int(label: impl AsRef<str>, value: &mut i32, min: i32, max: i32) -> Signal {
    slider_int_with(label, value, min, max, SliderConfig::default())
}

/// Emit an integer slider with an explicit [`SliderConfig`]. See [`slider_float`] for the binding contract.
/// An invalid [`format`](SliderConfig::format) is silently replaced by the per-type default, as for
/// [`Slider::int`].
pub fn slider_int_with(
    label: impl AsRef<str>,
    value: &mut i32,
    min: i32,
    max: i32,
    config: SliderConfig,
) -> Signal {
    Slider::int(label, value, min, max, config)
}

#[cfg(test)]
mod tests {
    use super::{lower_slider_format, slider_format_ptr, SliderConfig};

    #[test]
    fn interior_nul_format_lowers_to_default_null_pointer() {
        let nul_config = SliderConfig {
            format: "%.2f\0",
            ..Default::default()
        };
        let unset_config = SliderConfig::default();

        let nul_fmt = lower_slider_format(nul_config.format);
        let unset_fmt = lower_slider_format(unset_config.format);
        assert!(nul_fmt.is_empty());
        assert_eq!(nul_fmt, unset_fmt);
        assert!(slider_format_ptr(&nul_fmt).is_null());
        assert!(slider_format_ptr(&unset_fmt).is_null());

        let int_fmt = lower_slider_format("%d\0");
        assert!(int_fmt.is_empty());
        assert!(slider_format_ptr(&int_fmt).is_null());
    }

    #[test]
    fn valid_format_passes_through_unchanged() {
        let config = SliderConfig {
            format: "%.1f dB",
            ..Default::default()
        };
        let fmt = lower_slider_format(config.format);
        assert_eq!(fmt.to_bytes(), b"%.1f dB");
        assert_eq!(slider_format_ptr(&fmt), fmt.as_ptr());
    }
}
