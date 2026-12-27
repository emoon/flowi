//! Raw-pointer per-window context and panic-aborting C frame trampoline for
//! [`Application::open_window`](crate::Application::open_window).

use std::os::raw::c_void;
use std::ptr;

/// Validate window dimensions that C expects to be positive `i32` values.
pub(crate) fn validate_window_size(caller: &str, width: u32, height: u32) {
    assert!(
        width > 0 && height > 0 && width <= i32::MAX as u32 && height <= i32::MAX as u32,
        "flowi: {caller} requires positive dimensions within i32::MAX, got {width}x{height}"
    );
}

/// Heap-owned per-window context held by raw pointer through `Box::into_raw`.
struct WindowFrameCtx {
    ran_this_tick: bool,
    run: Box<dyn FnMut()>,
}

/// Raw-pointer owner for one [`WindowFrameCtx`]. Dropping it frees the box via `Box::from_raw`.
pub(crate) struct OwnedWindowCtx(*mut WindowFrameCtx);

impl OwnedWindowCtx {
    pub(crate) fn new<S: 'static, F: FnMut(&mut S) + 'static>(mut state: S, mut frame: F) -> Self {
        let raw = Box::into_raw(Box::new(WindowFrameCtx {
            ran_this_tick: false,
            run: Box::new(move || frame(&mut state)),
        }));
        Self(raw)
    }

    pub(crate) fn as_ptr(&self) -> *mut c_void {
        self.0.cast()
    }

    /// Reset the per-tick liveness flag before `fl_app_tick`.
    ///
    /// # Safety
    /// No reference into the underlying `WindowFrameCtx` may be active.
    pub(crate) unsafe fn clear_ran_this_tick(&self) {
        // SAFETY: `self.0` points to a live `WindowFrameCtx`, and by the caller's contract no
        // reference aliases it.
        unsafe { ptr::addr_of_mut!((*self.0).ran_this_tick).write(false) };
    }

    /// Read whether this window's frame callback ran during the last `fl_app_tick`.
    ///
    /// # Safety
    /// No reference into the underlying `WindowFrameCtx` may be active.
    pub(crate) unsafe fn ran_this_tick(&self) -> bool {
        // SAFETY: `self.0` points to a live `WindowFrameCtx`, and by the caller's contract no
        // reference aliases it.
        unsafe { ptr::addr_of!((*self.0).ran_this_tick).read() }
    }
}

impl Drop for OwnedWindowCtx {
    fn drop(&mut self) {
        // SAFETY: `self.0` came from `Box::into_raw`, C no longer holds or calls it, and `Drop`
        // runs at most once.
        drop(unsafe { Box::from_raw(self.0) });
    }
}

/// Run a frame closure across an `extern "C"` boundary, aborting the process on panic so no unwind
/// crosses into C and no torn state is observed afterwards.
pub(crate) fn run_or_abort(f: impl FnOnce()) {
    if std::panic::catch_unwind(std::panic::AssertUnwindSafe(f)).is_err() {
        // The default panic hook has already printed the message/backtrace.
        std::process::abort();
    }
}

/// extern "C" frame trampoline for secondary windows opened with [`Application::open_window`](crate::Application::open_window).
///
/// # Safety
/// `ud` must be the raw `WindowFrameCtx` pointer produced by [`OwnedWindowCtx::new`], live and
/// uniquely borrowable for this synchronous callback.
pub(crate) unsafe extern "C" fn window_tramp(ud: *mut c_void) {
    // SAFETY: by the caller's contract, `ud` is the live, uniquely borrowable `WindowFrameCtx`
    // created via `Box::into_raw` and owned by `Application::window_ctxs`.
    let ctx = unsafe { &mut *ud.cast::<WindowFrameCtx>() };
    ctx.ran_this_tick = true;
    run_or_abort(|| (ctx.run)());
}

#[cfg(test)]
mod tests {
    use std::cell::Cell;
    use std::rc::Rc;

    use super::{validate_window_size, window_tramp, OwnedWindowCtx};

    #[test]
    fn validate_window_size_rejects_zero_and_i32_overflow() {
        for (w, h) in [(0, 10), (10, 0), (i32::MAX as u32 + 1, 10), (10, u32::MAX)] {
            assert!(
                std::panic::catch_unwind(|| validate_window_size("test", w, h)).is_err(),
                "expected {w}x{h} to be rejected"
            );
        }
        validate_window_size("test", 1, 1);
    }

    struct DropFlag(Rc<Cell<u32>>, Rc<Cell<bool>>);
    impl Drop for DropFlag {
        fn drop(&mut self) {
            self.1.set(true);
        }
    }

    fn count_window_tick(flag: &mut DropFlag) {
        flag.0.set(flag.0.get() + 1);
    }

    fn sweep_simulated_tick(ctxs: &mut Vec<OwnedWindowCtx>, should_run: impl Fn(usize) -> bool) {
        for (i, ctx) in ctxs.iter().enumerate() {
            // SAFETY: no trampoline callback is active.
            unsafe { ctx.clear_ran_this_tick() };
            if should_run(i) {
                // SAFETY: `ctx.as_ptr()` was created by `OwnedWindowCtx::new`.
                unsafe { window_tramp(ctx.as_ptr()) };
            }
        }
        // SAFETY: no trampoline callback is active.
        ctxs.retain(|ctx| unsafe { ctx.ran_this_tick() });
    }

    /// Exercises `OwnedWindowCtx` + `window_tramp` across `Vec` reallocations and sweep-on-close,
    /// verifiable directly under Miri Stacked Borrows.
    #[test]
    fn owned_window_ctx_passes_stacked_borrows_and_drops_when_swept() {
        let mut ctxs = Vec::with_capacity(1);
        let mut states = Vec::new();
        for _ in 0..8 {
            let ticks = Rc::new(Cell::new(0u32));
            let dropped = Rc::new(Cell::new(false));
            let ctx = OwnedWindowCtx::new(
                DropFlag(Rc::clone(&ticks), Rc::clone(&dropped)),
                count_window_tick,
            );
            ctxs.push(ctx);
            states.push((ticks, dropped));
        }

        // Tick 1: all 8 windows run after Vec reallocations moved every `OwnedWindowCtx`.
        sweep_simulated_tick(&mut ctxs, |_| true);
        assert_eq!(ctxs.len(), 8);
        assert!(states
            .iter()
            .all(|(ticks, dropped)| ticks.get() == 1 && !dropped.get()));

        // Tick 2: only even-indexed windows run; odd-indexed ones were closed by C.
        sweep_simulated_tick(&mut ctxs, |i| i % 2 == 0);
        assert_eq!(ctxs.len(), 4);
        let expected: Vec<(u32, bool)> = (0..8)
            .map(|i| if i % 2 == 0 { (2, false) } else { (1, true) })
            .collect();
        let actual: Vec<(u32, bool)> = states
            .iter()
            .map(|(ticks, dropped)| (ticks.get(), dropped.get()))
            .collect();
        assert_eq!(actual, expected);

        drop(ctxs);
        assert!(states.iter().all(|(_, dropped)| dropped.get()));
    }
}
