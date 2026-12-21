//! The Rust mirror of the C `FlString` view.

use std::os::raw::c_char;

/// Mirror of FlString, a non-owning counted view of bytes crossing the C ABI:
///
/// ```c
/// typedef struct FlString {
///     const char* data;
///     uint64_t length : 62;
///     uint64_t is_static : 1;
///     uint64_t is_ascii : 1;
/// } FlString;
/// ```
///
/// The type does not track how long the bytes live; that comes from the constructor that
/// built it: [`RawStr::from_static`] ('static), [`RawStr::borrow`] (the single call it is
/// passed to), or a host return (whatever the host's contract says). Storing one in a struct
/// field is a lifetime obligation the caller tracks by hand.
///
/// The trailing bitfield word is mirrored as a plain u64, assembled only in
/// [`RawStr::from_parts`].
#[repr(C)]
#[derive(Copy, Clone, Debug)]
pub struct RawStr {
    pub data: *const c_char,
    pub packed: u64,
}

impl RawStr {
    /// The empty sentinel: null data, zero length. The arena constructors return it for "".
    pub const EMPTY: RawStr = RawStr {
        data: core::ptr::null(),
        packed: 0,
    };

    /// The largest length the 62-bit field holds.
    pub const MAX_LEN: u64 = (1u64 << 62) - 1;
    const STATIC_BIT: u32 = 62;
    const ASCII_BIT: u32 = 63;

    /// The one place the bitfield word is assembled: length in the low 62 bits, then
    /// is_static, then is_ascii. len must not exceed [`RawStr::MAX_LEN`].
    pub const fn from_parts(
        data: *const c_char,
        len: u64,
        is_static: bool,
        is_ascii: bool,
    ) -> RawStr {
        assert!(len <= RawStr::MAX_LEN, "RawStr length exceeds 62 bits");
        RawStr {
            data,
            packed: len
                | ((is_static as u64) << RawStr::STATIC_BIT)
                | ((is_ascii as u64) << RawStr::ASCII_BIT),
        }
    }

    /// Pack a 'static Rust string (is_static = 1). is_ascii is set only when the bytes
    /// are ASCII.
    ///
    /// Usable in a const item:
    ///
    /// ```ignore
    /// const NAME: RawStr = RawStr::from_static("my.plugin");
    /// ```
    pub const fn from_static(s: &'static str) -> RawStr {
        RawStr::from_parts(
            s.as_ptr() as *const c_char,
            s.len() as u64,
            true,
            s.is_ascii(),
        )
    }

    /// Borrow a &str for the duration of a single call (is_static = 0): the view aliases
    /// s's bytes and is valid only while s outlives the one FFI call it is handed to.
    pub fn borrow(s: &str) -> RawStr {
        RawStr::borrow_bytes(s.as_bytes())
    }

    /// [`RawStr::borrow`] for a byte string that is not known to be UTF-8.
    pub fn borrow_bytes(s: &[u8]) -> RawStr {
        RawStr::from_parts(
            s.as_ptr() as *const c_char,
            s.len() as u64,
            false,
            s.is_ascii(),
        )
    }

    /// The is_static flag: the bytes are static/literal storage.
    pub const fn is_static(self) -> bool {
        (self.packed >> RawStr::STATIC_BIT) & 1 != 0
    }

    /// The is_ascii flag: the bytes are known to be ASCII-only.
    pub const fn is_ascii(self) -> bool {
        (self.packed >> RawStr::ASCII_BIT) & 1 != 0
    }

    /// The number of bytes the view carries.
    pub const fn len(self) -> usize {
        (self.packed & RawStr::MAX_LEN) as usize
    }

    /// Whether the view carries no bytes. A null view and a zero-length one both count.
    pub const fn is_empty(self) -> bool {
        self.len() == 0
    }

    /// Copy a host-returned view into an owned String. A null data or zero length yields
    /// the empty string; non-UTF-8 bytes are replaced (lossy). Never panics.
    ///
    /// # Safety
    /// When `data` is non-null and `len() > 0`, `data..data + len()` must lie within a single
    /// live allocation, fit within `isize::MAX`, and point to initialised bytes that remain
    /// unmodified for the duration of this call.
    pub unsafe fn into_string(self) -> String {
        if self.data.is_null() || self.is_empty() {
            return String::new();
        }
        // SAFETY: by the caller's contract above, data points at len() initialised bytes for the
        // duration of this call.
        let bytes = unsafe { core::slice::from_raw_parts(self.data as *const u8, self.len()) };
        String::from_utf8_lossy(bytes).into_owned()
    }

    /// Borrow a host-returned view as a &str, no copy, for a string the host keeps alive on
    /// the caller's behalf.
    ///
    /// A null data, a zero length, or non-UTF-8 bytes all yield "". Never panics.
    ///
    /// # Safety
    /// data..data + length must be initialised and stay valid and unmodified for the whole
    /// of 'a. The caller picks 'a, so it must be tied to something that actually owns the
    /// bytes (the mount, the arena) and not left to inference.
    pub unsafe fn as_str<'a>(&self) -> &'a str {
        if self.data.is_null() || self.is_empty() {
            return "";
        }
        // SAFETY: by the caller's contract, data..data + length is initialised and stays valid and
        // unmodified for the whole of 'a; the null/zero cases returned above.
        let bytes = unsafe { core::slice::from_raw_parts(self.data as *const u8, self.len()) };
        core::str::from_utf8(bytes).unwrap_or("")
    }
}

#[cfg(test)]
mod tests {
    use super::RawStr;

    #[test]
    fn static_literal_packs_in_const_context() {
        const NAME: RawStr = RawStr::from_static("my.plugin");
        assert!(NAME.is_static());
        assert!(NAME.is_ascii());
        // SAFETY: NAME references a static string literal.
        assert_eq!(unsafe { NAME.into_string() }, "my.plugin");

        const UNICODE: RawStr = RawStr::from_static("hej så");
        assert!(!UNICODE.is_ascii());
        assert_eq!(UNICODE.len(), "hej så".len());
    }

    #[test]
    fn borrow_round_trips_through_owned() {
        assert_eq!(
            // SAFETY: the borrowed literal outlives the immediate copy.
            unsafe { RawStr::borrow("host said this").into_string() },
            "host said this"
        );
    }

    #[test]
    fn empty_sentinel_is_null_and_zero_length() {
        assert!(RawStr::EMPTY.data.is_null());
        assert!(RawStr::EMPTY.is_empty());
        assert_eq!(RawStr::EMPTY.len(), 0);
        // SAFETY: empty/null views do not dereference data.
        assert_eq!(unsafe { RawStr::EMPTY.into_string() }, "");
        // SAFETY: the borrowed empty literal outlives the immediate copy.
        assert_eq!(unsafe { RawStr::borrow("").into_string() }, "");
    }

    #[test]
    fn length_ignores_the_flag_bits() {
        let all_flags = RawStr::from_parts(core::ptr::null(), 5, true, true);
        assert_eq!(all_flags.len(), 5);
    }
}
