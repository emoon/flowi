//! Arena packers for [`RawStr`], which itself lives in `flowi_service_api`.

use std::os::raw::c_char;

use super::{fl_arena_alloc_raw, Arena, RawStr};

/// Copy `s` into `arena` and pack the copy. `""` maps to [`RawStr::EMPTY`].
///
/// The bytes are not NUL-terminated: use [`raw_str_in_arena_nul`] wherever the C side
/// reads them as a C string.
///
/// # Safety
/// `arena` must be a live arena for the call, and nothing checks that it is.
pub unsafe fn raw_str_in_arena(arena: *mut Arena, s: &str) -> RawStr {
    // SAFETY: the caller guarantees arena is live for the call.
    unsafe { copy_in_arena(arena, s, false) }
}

/// Copy `s` into `arena` NUL-terminated: the terminator is written but excluded from the
/// reported length, so `data` can be read as a C string. `""` maps to [`RawStr::EMPTY`].
///
/// # Safety
/// `arena` must be a live arena for the call, and nothing checks that it is.
pub unsafe fn raw_str_in_arena_nul(arena: *mut Arena, s: &str) -> RawStr {
    // SAFETY: the caller guarantees arena is live for the call.
    unsafe { copy_in_arena(arena, s, true) }
}

/// # Safety
/// `arena` must be a live arena for the call.
unsafe fn copy_in_arena(arena: *mut Arena, s: &str, nul_terminate: bool) -> RawStr {
    if s.is_empty() {
        return RawStr::EMPTY;
    }
    // SAFETY: arena is live for the call, s cannot overlap the allocation, and the optional
    // terminator lands on the last requested byte.
    unsafe {
        let size = s.len() + usize::from(nul_terminate);
        let buf = fl_arena_alloc_raw(arena, size as u64, 1) as *mut u8;
        core::ptr::copy_nonoverlapping(s.as_ptr(), buf, s.len());
        if nul_terminate {
            *buf.add(s.len()) = 0;
        }
        RawStr::from_parts(buf as *const c_char, s.len() as u64, false, s.is_ascii())
    }
}
