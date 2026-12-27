//! The one thread that drives the C toolkit's global frame context.
//!
//! The C toolkit keeps a single process-wide UI context, so two applications, or an
//! application and a widget call from another thread, would race it. A live
//! [`Application`](crate::Application) holds a [`FrameClaim`]: no second application can be
//! created while it is held, and the frame entry points refuse to run on any other thread. Each
//! holds the claim lock for its whole C call, so an application cannot come up under them.
//!
//! The generated forwarders of every `#[frame_context]` api block, and the generated scope tokens'
//! drops, open with [`frame_thread_guard`]; the hand-written entry points that reach the context
//! ([`TextInput::show`], [`Theme::update`], [`Theme::colors`], `Slider`, `List`, `Menu::region_begin`,
//! and the free element-state, nav and focus functions) do the same, while frame-only draw entry points
//! (`DynamicImage::new`, `Painter::dynamic_image`, `Image::new`, `ListUniform`, `DragInt`,
//! `CollapsibleHeader`, `Button::styled`, `Modal`) open with [`open_frame_guard`] and resource loaders
//! open with [`ui_context_or_open_frame_guard`]. Each runs the caller's own conversions first, then takes
//! the guard, then converts into the C types.

use std::cell::RefCell;
use std::marker::PhantomData;
use std::sync::{Mutex, MutexGuard, PoisonError};
use std::thread::{self, ThreadId};

use crate::sys;

use crate::generated::drag_int::DragIntConfig;
use crate::generated::popup::PopupConfig;
use crate::generated::widget_config::{ButtonConfig, CollapsibleHeaderConfig, TextInputConfig};
use crate::{Button, Dock, Font, Layout, LayoutId, Popup, TextInput, Theme};

thread_local! {
    // Per-frame `(frame_tag, [(watermark, before_seq), ...])` ranges unwound via `Layout::unwind_to`
    // so Rust RAII guards whose scopes were already closed skip their Drop end calls.
    static UNWIND_RANGES: RefCell<(u32, Vec<(u32, u32)>)> = const { RefCell::new((0, Vec::new())) };
}

fn record_unwind_range(checkpoint: sys::LayoutCheckpoint, before: sys::LayoutCheckpoint) {
    let tag = (checkpoint.0 >> 32) as u32;
    let before_tag = (before.0 >> 32) as u32;
    let watermark = checkpoint.0 as u32;
    let before_seq = before.0 as u32;
    if tag == 0 || tag != before_tag {
        return;
    }
    if watermark >= before_seq {
        return;
    }
    UNWIND_RANGES.with(|cell| {
        let mut state = cell.borrow_mut();
        if state.0 != tag {
            state.0 = tag;
            state.1.clear();
        }
        state.1.push((watermark, before_seq));
    });
}

pub(crate) fn frame_is_open() -> bool {
    // SAFETY: `fl_frame_is_open` reads calling-thread-local state only.
    unsafe { sys::fl_frame_is_open() }
}

pub(crate) fn guard_checkpoint() -> sys::LayoutCheckpoint {
    if !frame_is_open() {
        return sys::LayoutCheckpoint::INVALID;
    }
    // SAFETY: `frame_is_open` verified an active UI frame on the calling thread.
    unsafe { sys::fl_layout_checkpoint() }
}

pub(crate) fn scope_was_unwound(guard_cp: sys::LayoutCheckpoint) -> bool {
    if guard_cp == sys::LayoutCheckpoint::INVALID {
        return false;
    }
    let tag = (guard_cp.0 >> 32) as u32;
    let seq = guard_cp.0 as u32;
    UNWIND_RANGES.with(|cell| {
        let state = cell.borrow();
        state.0 == tag && state.1.iter().any(|&(w, b)| w < seq && seq <= b)
    })
}

/// The thread of the live application and whether it owns a UI context.
#[derive(Clone, Copy)]
pub(crate) struct FrameOwner {
    thread: ThreadId,
    has_ui_ctx: bool,
}

/// The live application's owner, or None when there is none.
static FRAME_THREAD: Mutex<Option<FrameOwner>> = Mutex::new(None);

/// The palette storage C retains a pointer into after [`Theme::update`] returns.
static PALETTE: Mutex<Option<Box<sys::ThemeColors>>> = Mutex::new(None);

fn locked<T>(mutex: &Mutex<T>) -> MutexGuard<'_, T> {
    mutex.lock().unwrap_or_else(PoisonError::into_inner)
}

/// Proof that the calling thread's application is the only one alive. Released on drop.
pub(crate) struct FrameClaim(());

impl FrameClaim {
    /// Claim the frame context for the calling thread.
    ///
    /// # Panics
    /// Panics if an application is already alive, on this thread or another.
    pub(crate) fn acquire(has_ui_ctx: bool) -> FrameClaim {
        let mut owner = locked(&FRAME_THREAD);
        let taken = owner.is_some();
        if !taken {
            *owner = Some(FrameOwner {
                thread: thread::current().id(),
                has_ui_ctx,
            });
        }
        drop(owner);
        assert!(
            !taken,
            "flowi: an Application is already alive - the C toolkit drives one global frame \
             context, so drop the existing Application before creating another"
        );
        FrameClaim(())
    }

    /// Mark the application's UI context as unavailable while keeping the exclusive frame slot
    /// claimed on this thread until this guard drops.
    pub(crate) fn clear_ui_ctx(&mut self) {
        if let Some(owner) = locked(&FRAME_THREAD).as_mut() {
            owner.has_ui_ctx = false;
        }
    }
}

impl Drop for FrameClaim {
    fn drop(&mut self) {
        *locked(&FRAME_THREAD) = None;
    }
}

/// Panic unless the calling thread may drive the frame context: always when no application
/// is alive, otherwise only the application's own thread. While the returned guard is held,
/// no application can be created or dropped.
pub(crate) fn frame_thread_guard(entry_point: &str) -> MutexGuard<'static, Option<FrameOwner>> {
    let owner = locked(&FRAME_THREAD);
    let wrong_thread = owner.is_some_and(|o| o.thread != thread::current().id());
    if wrong_thread {
        drop(owner);
        panic!("flowi: {entry_point} must run on the thread that owns the live Application");
    }
    owner
}

/// Panic unless a live [`Application`](crate::Application) with a UI context owns the frame
/// context on the calling thread. While the returned guard is held, no application can be created
/// or dropped.
fn live_frame_guard(entry_point: &str) -> MutexGuard<'static, Option<FrameOwner>> {
    let owner = locked(&FRAME_THREAD);
    let ready = owner.is_some_and(|o| o.thread == thread::current().id() && o.has_ui_ctx);
    if !ready {
        drop(owner);
        panic!(
            "flowi: {entry_point} requires a live Application with a UI context on the calling thread"
        );
    }
    owner
}

/// Panic unless the calling thread owns an active native UI frame.
/// Works for both Rust `Application` frames and C-driven host frames (`fl_host_frame_begin` /
/// `fl_app_tick`). `fl_frame_is_open` reads only calling-thread-local state, so worker threads
/// never touch `g_ui_ctx` or race frame begin/end/teardown.
pub(crate) fn open_frame_guard(entry_point: &str) -> MutexGuard<'static, Option<FrameOwner>> {
    let owner = frame_thread_guard(entry_point);
    if !frame_is_open() {
        drop(owner);
        panic!("flowi: {entry_point} requires an active UI frame");
    }
    owner
}

/// Panic unless a live [`Application`](crate::Application) with a UI context owns this thread or
/// an active native UI frame is open on this thread (for C-driven hosts).
pub(crate) fn ui_context_or_open_frame_guard(
    entry_point: &str,
) -> MutexGuard<'static, Option<FrameOwner>> {
    let owner = frame_thread_guard(entry_point);
    let has_app_ui = owner.is_some_and(|o| o.has_ui_ctx);
    if !has_app_ui && !frame_is_open() {
        drop(owner);
        panic!(
            "flowi: {entry_point} requires a live Application with a UI context or an active UI frame"
        );
    }
    owner
}

/// A scrolling list of same-height rows, addressed by index.
///
/// Each frame, call [`ListUniform::begin`] with the number of rows. For plain rows, call
/// [`ListUniform::item_begin`], draw the row, and call [`ListUniform::item_end`] for each index in
/// the range.
///
/// For a pinned left gutter and horizontally scrollable body with split-zone hit testing, call
/// [`ListUniform::item_begin_split`], draw the gutter between [`ListUniform::item_gutter_begin`]
/// and [`ListUniform::item_gutter_end`], draw the body between [`ListUniform::item_body_begin`]
/// and [`ListUniform::item_body_end`], and call [`ListUniform::item_end`]. Finish the list with
/// [`ListUniform::end`] to inspect the measured viewport, scroll offsets, and exact visible range.
pub struct ListUniform;

impl ListUniform {
    /// Starts a list of `total_count` rows and returns the range of rows to draw.
    ///
    /// # Panics
    /// Panics unless an active UI frame is open on the calling thread.
    #[inline]
    pub fn begin(
        id: impl AsRef<str>,
        total_count: u32,
        opts: sys::ListUniformOpts,
    ) -> sys::ListUniformRange {
        let id = id.as_ref();
        let _frame = open_frame_guard("ListUniform::begin");
        // SAFETY: `_frame` verified an active native UI frame on this thread; `fl_frame_str`
        // copies `id` into the frame arena for the duration of the list scope.
        unsafe {
            sys::fl_list_uniform_begin(
                sys::fl_frame_str(id.as_ptr().cast(), id.len()),
                total_count,
                opts,
            )
        }
    }

    /// Returns the measured viewport, scroll offsets and exact visible row range for the active
    /// list opened by [`ListUniform::begin`].
    ///
    /// Call this after [`ListUniform::begin`] and before emitting rows. Returns a zeroed
    /// [`ListUniformBeginInfo`](crate::ListUniformBeginInfo) when no list is active.
    ///
    /// # Panics
    /// Panics unless an active UI frame is open on the calling thread.
    #[inline]
    pub fn begin_info() -> sys::ListUniformBeginInfo {
        let _frame = open_frame_guard("ListUniform::begin_info");
        // SAFETY: `_frame` verified an active native UI frame on this thread.
        unsafe { sys::fl_list_uniform_begin_info() }
    }

    /// Starts the row at `index`.
    ///
    /// # Panics
    /// Panics unless an active UI frame is open on the calling thread.
    #[inline]
    pub fn item_begin(index: u32) {
        let _frame = open_frame_guard("ListUniform::item_begin");
        // SAFETY: `_frame` verified an active native UI frame on this thread.
        unsafe { sys::fl_list_uniform_item_begin(index) }
    }

    /// Starts the row at `index` for split gutter/body layout and returns its split-zone
    /// interaction signals.
    ///
    /// Inside the row, draw the pinned gutter between [`ListUniform::item_gutter_begin`] and
    /// [`ListUniform::item_gutter_end`] and the scrollable body between
    /// [`ListUniform::item_body_begin`] and [`ListUniform::item_body_end`], then close the row
    /// with [`ListUniform::item_end`].
    ///
    /// # Panics
    /// Panics unless an active UI frame is open on the calling thread.
    #[inline]
    pub fn item_begin_split(index: u32) -> sys::ListUniformRowSignal {
        let _frame = open_frame_guard("ListUniform::item_begin_split");
        // SAFETY: `_frame` verified an active native UI frame on this thread.
        unsafe { sys::fl_list_uniform_item_begin_split(index) }
    }

    /// Starts the stationary pinned left gutter cell of the current row started with
    /// [`ListUniform::item_begin_split`].
    ///
    /// # Panics
    /// Panics unless an active UI frame is open on the calling thread.
    #[inline]
    pub fn item_gutter_begin() {
        let _frame = open_frame_guard("ListUniform::item_gutter_begin");
        // SAFETY: `_frame` verified an active native UI frame on this thread.
        unsafe { sys::fl_list_uniform_item_gutter_begin() }
    }

    /// Ends the pinned left gutter cell started with [`ListUniform::item_gutter_begin`].
    ///
    /// # Panics
    /// Panics unless an active UI frame is open on the calling thread.
    #[inline]
    pub fn item_gutter_end() {
        let _frame = open_frame_guard("ListUniform::item_gutter_end");
        // SAFETY: `_frame` verified an active native UI frame on this thread.
        unsafe { sys::fl_list_uniform_item_gutter_end() }
    }

    /// Starts the horizontally scrollable body cell of the current row started with
    /// [`ListUniform::item_begin_split`].
    ///
    /// # Panics
    /// Panics unless an active UI frame is open on the calling thread.
    #[inline]
    pub fn item_body_begin() {
        let _frame = open_frame_guard("ListUniform::item_body_begin");
        // SAFETY: `_frame` verified an active native UI frame on this thread.
        unsafe { sys::fl_list_uniform_item_body_begin() }
    }

    /// Ends the scrollable body cell started with [`ListUniform::item_body_begin`].
    ///
    /// # Panics
    /// Panics unless an active UI frame is open on the calling thread.
    #[inline]
    pub fn item_body_end() {
        let _frame = open_frame_guard("ListUniform::item_body_end");
        // SAFETY: `_frame` verified an active native UI frame on this thread.
        unsafe { sys::fl_list_uniform_item_body_end() }
    }

    /// Ends the row started with [`ListUniform::item_begin`] or [`ListUniform::item_begin_split`].
    ///
    /// # Panics
    /// Panics unless an active UI frame is open on the calling thread.
    #[inline]
    pub fn item_end() {
        let _frame = open_frame_guard("ListUniform::item_end");
        // SAFETY: `_frame` verified an active native UI frame on this thread.
        unsafe { sys::fl_list_uniform_item_end() }
    }

    /// Ends the list and returns the measured viewport, scroll offsets and exact visible row range
    /// for this frame.
    ///
    /// # Panics
    /// Panics unless an active UI frame is open on the calling thread.
    #[inline]
    pub fn end() -> sys::ListUniformResult {
        let _frame = open_frame_guard("ListUniform::end");
        // SAFETY: `_frame` verified an active native UI frame on this thread.
        unsafe { sys::fl_list_uniform_end_result() }
    }

    /// Returns the vertical scroll offset of list `id`, in logical pixels (0 if the list has no
    /// state yet).
    ///
    /// # Panics
    /// Panics unless a live [`Application`](crate::Application) with a UI context or an active UI
    /// frame owns the calling thread.
    #[inline]
    pub fn scroll_offset(id: impl AsRef<str>) -> f64 {
        let id = id.as_ref();
        let _frame = ui_context_or_open_frame_guard("ListUniform::scroll_offset");
        // SAFETY: `_frame` verified a live UI context on this thread; `RawStr::borrow` is valid
        // for the synchronous hashmap lookup.
        unsafe { sys::fl_list_uniform_scroll_offset(sys::RawStr::borrow(id)) }
    }

    /// Sets the vertical scroll offset of list `id`, in logical pixels.
    ///
    /// Cancels any smooth scroll or pending row scroll command. Negative or non-finite values
    /// clamp to 0; [`ListUniform::begin`] clamps values past the end of the list once the
    /// viewport is measured.
    ///
    /// # Panics
    /// Panics unless a live [`Application`](crate::Application) with a UI context or an active UI
    /// frame owns the calling thread.
    #[inline]
    pub fn set_scroll_offset(id: impl AsRef<str>, offset: f64) {
        let id = id.as_ref();
        let _frame = ui_context_or_open_frame_guard("ListUniform::set_scroll_offset");
        // SAFETY: `_frame` verified a live UI context on this thread; `RawStr::borrow` is valid
        // for the synchronous call and the C hashmap copies the key bytes into its arena.
        unsafe { sys::fl_list_uniform_set_scroll_offset(sys::RawStr::borrow(id), offset) }
    }

    /// Returns the horizontal scroll offset of list `id`, in logical pixels (0 if the list has no
    /// state yet).
    ///
    /// # Panics
    /// Panics unless a live [`Application`](crate::Application) with a UI context or an active UI
    /// frame owns the calling thread.
    #[inline]
    pub fn scroll_offset_x(id: impl AsRef<str>) -> f64 {
        let id = id.as_ref();
        let _frame = ui_context_or_open_frame_guard("ListUniform::scroll_offset_x");
        // SAFETY: `_frame` verified a live UI context on this thread; `RawStr::borrow` is valid
        // for the synchronous hashmap lookup.
        unsafe { sys::fl_list_uniform_scroll_offset_x(sys::RawStr::borrow(id)) }
    }

    /// Sets the horizontal scroll offset of list `id`, in logical pixels.
    ///
    /// Cancels any smooth horizontal scroll. Negative or non-finite values clamp to 0;
    /// [`ListUniform::begin`] clamps values past [`ListUniformResult::max_scroll_x`](crate::ListUniformResult#structfield.max_scroll_x)
    /// once the viewport is measured.
    ///
    /// # Panics
    /// Panics unless a live [`Application`](crate::Application) with a UI context or an active UI
    /// frame owns the calling thread.
    #[inline]
    pub fn set_scroll_offset_x(id: impl AsRef<str>, offset: f64) {
        let id = id.as_ref();
        let _frame = ui_context_or_open_frame_guard("ListUniform::set_scroll_offset_x");
        // SAFETY: `_frame` verified a live UI context on this thread; `RawStr::borrow` is valid
        // for the synchronous call and the C hashmap copies the key bytes into its arena.
        unsafe { sys::fl_list_uniform_set_scroll_offset_x(sys::RawStr::borrow(id), offset) }
    }

    /// Scrolls list `id` so that the zero-based `row` is placed at `align` inside the viewport.
    ///
    /// If the viewport has not been measured yet, the command is deferred until the first measured
    /// frame. A row past the last row is ignored.
    ///
    /// # Panics
    /// Panics unless a live [`Application`](crate::Application) with a UI context or an active UI
    /// frame owns the calling thread.
    #[inline]
    pub fn scroll_to_row(id: impl AsRef<str>, row: u32, align: sys::ListUniformAlign) {
        let id = id.as_ref();
        let _frame = ui_context_or_open_frame_guard("ListUniform::scroll_to_row");
        // SAFETY: `_frame` verified a live UI context on this thread; `RawStr::borrow` is valid
        // for the synchronous call and the C hashmap copies the key bytes into its arena.
        unsafe { sys::fl_list_uniform_scroll_to_row(sys::RawStr::borrow(id), row, align) }
    }

    /// Scrolls list `id` so that the zero-based `row` is placed at fractional `align` inside the
    /// viewport.
    ///
    /// `align` is clamped to `[0.0, 1.0]` (`0.0` places the row at the top edge, `0.5` centers it,
    /// `1.0` places it at the bottom edge; non-finite values default to `0.0`). If the viewport
    /// has not been measured yet, the command is deferred until the first measured frame. A row
    /// past the last row is ignored.
    ///
    /// # Panics
    /// Panics unless a live [`Application`](crate::Application) with a UI context or an active UI
    /// frame owns the calling thread.
    #[inline]
    pub fn scroll_to_row_align(id: impl AsRef<str>, row: u32, align: f32) {
        let id = id.as_ref();
        let _frame = ui_context_or_open_frame_guard("ListUniform::scroll_to_row_align");
        // SAFETY: `_frame` verified a live UI context on this thread; `RawStr::borrow` is valid
        // for the synchronous call and the C hashmap copies the key bytes into its arena.
        unsafe { sys::fl_list_uniform_scroll_to_row_align(sys::RawStr::borrow(id), row, align) }
    }

    /// Scrolls list `id` by the smallest amount needed to keep the zero-based `row` inside the
    /// viewport with `margin` logical pixels of breathing room on top and bottom.
    ///
    /// If the row is already inside the inset viewport, the scroll position and any active smooth
    /// scroll are left alone. If the viewport has not been measured yet, the command is deferred
    /// until the first measured frame. A row past the last row is ignored.
    ///
    /// # Panics
    /// Panics unless a live [`Application`](crate::Application) with a UI context or an active UI
    /// frame owns the calling thread.
    #[inline]
    pub fn ensure_visible(id: impl AsRef<str>, row: u32, margin: f32) {
        let id = id.as_ref();
        let _frame = ui_context_or_open_frame_guard("ListUniform::ensure_visible");
        // SAFETY: `_frame` verified a live UI context on this thread; `RawStr::borrow` is valid
        // for the synchronous call and the C hashmap copies the key bytes into its arena.
        unsafe { sys::fl_list_uniform_ensure_visible(sys::RawStr::borrow(id), row, margin) }
    }
}

/// An integer scrub field with horizontal drag, hover steppers, keyboard stepping, and inline text
/// editing.
///
/// Call it inside a frame callback. Drag horizontally to scrub the value (hold Shift for scaled
/// scrubbing), click the hover `<` or `>` steppers or press Up and Down while focused to step, or
/// click the field to type a value inline (Up and Down step the draft value, Enter commits, and
/// Escape reverts).
pub struct DragInt;

impl DragInt {
    /// Draws an integer scrub field bound to `value` in `[min, max]` and returns its
    /// [`DragIntResult`](crate::DragIntResult).
    ///
    /// When [`DragIntConfig::disabled`](crate::DragIntConfig#structfield.disabled) is true, the
    /// field renders dimmed, `value` is left untouched, and a zeroed `DragIntResult` is returned.
    /// Otherwise, when `min <= max`, `value` is clamped to `[min, max]` and snapped to
    /// [`DragIntConfig::step`](crate::DragIntConfig#structfield.step) (multiples from 0, midpoints
    /// away from zero) on edits.
    ///
    /// # Panics
    /// Panics unless an active UI frame is open on the calling thread.
    // Immediate-mode widget constructor matching `Button::new` / `CollapsibleHeader::new`,
    // returning the per-frame `DragIntResult` rather than an owned `Self`.
    #[allow(clippy::new_ret_no_self)]
    #[inline]
    pub fn new(
        label: impl AsRef<str>,
        value: &mut i32,
        min: i32,
        max: i32,
        config: DragIntConfig<'_>,
    ) -> sys::DragIntResult {
        let label = label.as_ref();
        let _frame = open_frame_guard("DragInt::new");
        let sys_cfg = config.to_sys();
        // SAFETY: `_frame` verified an active native UI context and open frame on this thread;
        // `fl_frame_str` copies `label` into the frame arena, `value` is a live `&mut i32`,
        // and `sys_cfg` holds frame-arena strings and a borrowed theme override valid for this call.
        unsafe {
            sys::fl_drag_int_impl(
                sys::fl_frame_str(label.as_ptr().cast(), label.len()),
                value,
                min,
                max,
                sys_cfg,
            )
        }
    }
}

/// A disclosure header row with a chevron and label for expanding or collapsing a section.
///
/// Call it inside a frame callback. Read [`Signal::clicked`](crate::Signal#structfield.clicked) on
/// the returned [`Signal`](crate::Signal) to toggle your expanded state.
pub struct CollapsibleHeader;

impl CollapsibleHeader {
    /// Draws a collapsible header row with a chevron reflecting `expanded` and returns its
    /// [`Signal`](crate::Signal).
    ///
    /// Shows [`Icon::ChevronDown`](crate::abi::Icon::ChevronDown) when `expanded` is true and
    /// [`Icon::ChevronRight`](crate::abi::Icon::ChevronRight) when false, falling back to a drawn
    /// chevron when the built-in icon is not loaded. Uses
    /// [`WidgetVariant::Ghost`](crate::WidgetVariant::Ghost) when
    /// [`WidgetConfig::variant`](crate::WidgetConfig#structfield.variant) is
    /// [`WidgetVariant::Solid`](crate::WidgetVariant::Solid) (the 0 default); set
    /// [`WidgetConfig::color`](crate::WidgetConfig#structfield.color) for a filled row.
    ///
    /// # Panics
    /// Panics unless an active UI frame is open on the calling thread.
    #[allow(clippy::new_ret_no_self)]
    #[inline]
    pub fn new(
        label: impl AsRef<str>,
        expanded: bool,
        config: CollapsibleHeaderConfig<'_>,
    ) -> sys::Signal {
        let label = label.as_ref();
        let _frame = open_frame_guard("CollapsibleHeader::new");
        let sys_cfg = config.to_sys();
        // SAFETY: `_frame` verified an active native UI context and open frame on this thread;
        // `fl_frame_str` copies `label` into the frame arena and `sys_cfg` holds frame-arena
        // strings and a borrowed theme override valid for this call.
        unsafe {
            sys::fl_collapsible_header_impl(
                sys::fl_frame_str(label.as_ptr().cast(), label.len()),
                expanded,
                sys_cfg,
            )
        }
    }
}

impl Button {
    /// Draws a styled button with optional compact dimensions, toggle selection, disabled state,
    /// and accent dot.
    ///
    /// # Panics
    /// Panics unless an active UI frame is open on the calling thread.
    #[inline]
    pub fn styled(label: impl AsRef<str>, config: ButtonConfig<'_>) -> sys::Signal {
        let label = label.as_ref();
        let _frame = open_frame_guard("Button::styled");
        let sys_cfg = config.to_sys();
        // SAFETY: `_frame` verified an active native UI context and open frame on this thread;
        // `fl_frame_str` copies `label` into the frame arena and `sys_cfg` holds frame-arena
        // strings and a borrowed theme override valid for this call.
        unsafe {
            sys::fl_button_styled_impl(
                sys::fl_frame_str(label.as_ptr().cast(), label.len()),
                sys_cfg,
            )
        }
    }
}

impl Dock {
    /// Returns true if a panel is being dragged on the current workspace.
    ///
    /// # Panics
    /// Panics unless a live [`Application`](crate::Application) with a UI context exists on the calling thread.
    #[inline]
    pub fn is_dragging() -> bool {
        let _frame = live_frame_guard("Dock::is_dragging");
        // SAFETY: _frame guarantees a live Application with a UI context owns the global context on this thread.
        unsafe { sys::fl_dock_is_dragging() }
    }
}

impl Layout {
    /// Captures the current open-scope watermark within the active frame and returns a
    /// [`LayoutCheckpoint`](crate::LayoutCheckpoint).
    ///
    /// Pass the returned handle to [`Layout::unwind_to`] to close any scopes opened after this
    /// point. Returns [`LayoutCheckpoint::INVALID`](crate::LayoutCheckpoint::INVALID) if called
    /// outside an active frame.
    ///
    /// # Panics
    /// Panics when called off the thread that owns the live [`Application`](crate::Application).
    #[inline]
    pub fn checkpoint() -> sys::LayoutCheckpoint {
        let _frame = frame_thread_guard("Layout::checkpoint");
        // SAFETY: `fl_frame_is_open` reads calling-thread-local state only.
        if !unsafe { sys::fl_frame_is_open() } {
            return sys::LayoutCheckpoint::INVALID;
        }
        // SAFETY: `_frame` holds the frame thread guard and `fl_frame_is_open` verified an active
        // UI frame on the calling thread.
        unsafe { sys::fl_layout_checkpoint() }
    }

    /// Closes every scope opened after `checkpoint` that is still open.
    ///
    /// Covers [`Layout::start`], [`Layout::start_auto`], [`Floating::start`](crate::Floating::start),
    /// [`Scroll::area_begin`](crate::Scroll::area_begin), [`Popup::begin`], [`Modal::begin`],
    /// [`Theme::push`], menus, menu bars, and dock panels. Does not cover
    /// [`Viewport3d::begin`](crate::Viewport3d::begin).
    ///
    /// Does nothing if no scopes opened after `checkpoint` remain open, if `checkpoint` is
    /// invalid, if it belongs to a different frame, or if called outside an active frame.
    ///
    /// # Panics
    /// Panics when called off the thread that owns the live [`Application`](crate::Application).
    #[inline]
    pub fn unwind_to(checkpoint: sys::LayoutCheckpoint) {
        let _frame = frame_thread_guard("Layout::unwind_to");
        // SAFETY: `fl_frame_is_open` reads calling-thread-local state only.
        if !unsafe { sys::fl_frame_is_open() } {
            return;
        }
        if checkpoint == sys::LayoutCheckpoint::INVALID {
            return;
        }
        // SAFETY: `_frame` holds the frame thread guard and `fl_frame_is_open` verified an active
        // UI frame on the calling thread.
        let before = unsafe { sys::fl_layout_checkpoint() };
        record_unwind_range(checkpoint, before);
        // SAFETY: `_frame` holds the frame thread guard and `fl_frame_is_open` verified an active
        // UI frame on the calling thread.
        unsafe { sys::fl_layout_unwind_to(checkpoint) }
    }
}

impl Font {
    /// Starts loading the font file at `path` and returns its id, or 0 if the load cannot start.
    ///
    /// The path is resolved in the host's asset mount, and the call returns 0 if the host has none.
    /// Use [`Font::load_mount`] to load from a mount of your own.
    ///
    /// `default_size` is the font's default size in unscaled pixels (0 uses 28, and values below 8
    /// become 8).
    ///
    /// # Panics
    /// Panics unless a live [`Application`](crate::Application) with a UI context or an active UI
    /// frame owns the calling thread.
    #[inline]
    pub fn load(path: impl AsRef<str>, default_size: u16) -> sys::FontId {
        let path = path.as_ref();
        let _frame = ui_context_or_open_frame_guard("Font::load");
        // SAFETY: `_frame` verified a live UI context on this thread; `RawStr::borrow` is valid
        // for the synchronous call and the C loader copies the path before returning.
        unsafe { sys::fl_font_load(sys::RawStr::borrow(path), default_size) }
    }

    /// Loads the built-in font and returns its id, or 0 if the call fails.
    ///
    /// The font is ready at once. `default_size` is its size in unscaled pixels, rounded to the
    /// nearest multiple of 8. A size halfway between two multiples rounds up (12 becomes 16), and
    /// the smallest size is 8. 0 uses 16, the size of the built-in font the host sets at startup.
    /// This differs from [`Font::load`], where 0 uses 28.
    ///
    /// # Panics
    /// Panics unless a live [`Application`](crate::Application) with a UI context or an active UI
    /// frame owns the calling thread.
    #[inline]
    pub fn load_default(default_size: u16) -> sys::FontId {
        let _frame = ui_context_or_open_frame_guard("Font::load_default");
        // SAFETY: `_frame` verified a live UI context on this thread.
        unsafe { sys::fl_font_load_default(default_size) }
    }

    /// Returns the default size of `font`, in unscaled pixels.
    ///
    /// Font 0 is the active font. A font that is not loaded gives 0.
    ///
    /// # Panics
    /// Panics unless a live [`Application`](crate::Application) with a UI context exists on the calling thread.
    #[inline]
    pub fn get_size(font: sys::FontId) -> u16 {
        let _frame = live_frame_guard("Font::get_size");
        // SAFETY: _frame guarantees a live Application with a UI context owns the global context on this thread.
        unsafe { sys::fl_font_get_size(font) }
    }

    /// Returns true if every printable ASCII glyph (U+0020 to U+007E) of `font` is present and shares one advance.
    ///
    /// Font 0 is the active font. A font that is not loaded gives false.
    ///
    /// # Panics
    /// Panics unless a live [`Application`](crate::Application) with a UI context exists on the calling thread.
    #[inline]
    pub fn is_fixed_pitch(font: sys::FontId) -> bool {
        let _frame = live_frame_guard("Font::is_fixed_pitch");
        // SAFETY: _frame guarantees a live Application with a UI context owns the global context on this thread.
        unsafe { sys::fl_font_is_fixed_pitch(font) }
    }
}

/// Image loading and drawing.
///
/// Call [`Image::load`] or [`Image::load_mount`] to start a load and keep the returned handle.
/// Poll it with [`Image::status`] or [`Image::is_ready`], and draw it each frame with
/// [`Image::new`].
pub struct Image;

impl Image {
    /// Draws an image as a layout widget.
    ///
    /// Nothing is drawn until the image is ready. Call it inside a frame callback.
    ///
    /// # Panics
    /// Panics unless an active UI frame is open on the calling thread.
    #[allow(clippy::new_ret_no_self)]
    #[inline]
    pub fn new(handle: sys::ImageHandle, opts: sys::ImageOpts) {
        let _frame = open_frame_guard("Image::new");
        // SAFETY: `_frame` verified an active native UI frame on this thread.
        unsafe { sys::fl_image(handle, opts) }
    }

    /// Starts loading the image at `path` and returns its handle.
    ///
    /// The path is read from the application's asset mount. The handle is 0 if there is no asset
    /// mount.
    ///
    /// # Panics
    /// Panics unless a live [`Application`](crate::Application) with a UI context or an active UI
    /// frame owns the calling thread.
    #[inline]
    pub fn load(path: impl AsRef<str>) -> sys::ImageHandle {
        let path = path.as_ref();
        let _frame = ui_context_or_open_frame_guard("Image::load");
        // SAFETY: `_frame` verified a live UI context on this thread and serializes access to the
        // image system; `RawStr::borrow` is valid for the synchronous call.
        unsafe { sys::fl_image_load(sys::RawStr::borrow(path)) }
    }

    /// Returns true if the image has finished loading and can be drawn.
    ///
    /// # Panics
    /// Panics unless a live [`Application`](crate::Application) with a UI context or an active UI
    /// frame owns the calling thread.
    #[inline]
    pub fn is_ready(handle: sys::ImageHandle) -> bool {
        let _frame = ui_context_or_open_frame_guard("Image::is_ready");
        // SAFETY: `_frame` verified a live UI context on this thread and serializes access to the
        // image system.
        unsafe { sys::fl_image_is_ready(handle) }
    }

    /// Returns how far loading `handle` has got.
    ///
    /// A handle that is 0 or whose load failed reports [`ImageStatus::Error`](crate::ImageStatus::Error).
    /// A failed load keeps reporting it.
    ///
    /// # Panics
    /// Panics unless a live [`Application`](crate::Application) with a UI context or an active UI
    /// frame owns the calling thread.
    #[inline]
    pub fn status(handle: sys::ImageHandle) -> sys::ImageStatus {
        let _frame = ui_context_or_open_frame_guard("Image::status");
        // SAFETY: `_frame` verified a live UI context on this thread and serializes access to the
        // image system.
        unsafe { sys::fl_image_status(handle) }
    }

    /// Changes how urgently a load that is still running is decoded.
    ///
    /// Does nothing if `handle` is 0.
    ///
    /// # Panics
    /// Panics unless a live [`Application`](crate::Application) with a UI context or an active UI
    /// frame owns the calling thread.
    #[inline]
    pub fn set_load_priority(handle: sys::ImageHandle, priority: sys::ImageLoadPriority) {
        let _frame = ui_context_or_open_frame_guard("Image::set_load_priority");
        // SAFETY: `_frame` verified a live UI context on this thread.
        unsafe { sys::fl_image_set_load_priority(handle, priority) }
    }
}

impl TextInput {
    /// Replaces the text with a copy of `text` if the field does not have focus.
    ///
    /// Call this inside a frame callback with the external value so updates show while unfocused without
    /// overwriting in-progress edits while focused.
    ///
    /// # Panics
    /// Panics when called outside an active UI frame or off the thread that owns the live
    /// [`Application`](crate::Application).
    #[inline]
    pub fn sync_text(&mut self, text: impl AsRef<str>) {
        let text = text.as_ref();
        let _frame = open_frame_guard("TextInput::sync_text");
        // SAFETY: self.handle is the live handle fl_text_input_create returned; RawStr::borrow is valid for
        // the call (C copies the bytes before returning); and _frame guarantees an active UI frame with a
        // live `g_ui_ctx` on the calling thread.
        unsafe { sys::fl_text_input_sync_text(self.handle, sys::RawStr::borrow(text)) }
    }

    /// Replaces the text with a copy of `text` when unfocused, or when focused and `text` differs
    /// from the last synced external value.
    ///
    /// While focused, an unchanged external value leaves the user's draft intact. When `text`
    /// differs from the last synced value and already matches the buffer, only the last synced
    /// value updates, leaving the revert snapshot and cursor intact. Otherwise the buffer is
    /// replaced and the revert snapshot is rebased. Set
    /// [`TextInputConfig::keep_snapshot_on_submit`](crate::TextInputConfig#structfield.keep_snapshot_on_submit)
    /// if you validate and reject Enter submits so Enter does not advance the snapshot ahead of the
    /// external value. Call this inside a frame callback.
    ///
    /// # Panics
    /// Panics when called outside an active UI frame or off the thread that owns the live
    /// [`Application`](crate::Application).
    #[inline]
    pub fn sync_text_focused(&mut self, text: impl AsRef<str>) {
        let text = text.as_ref();
        let _frame = open_frame_guard("TextInput::sync_text_focused");
        // SAFETY: self.handle is the live handle fl_text_input_create returned; RawStr::borrow is valid for
        // the call (C copies the bytes before returning); and _frame guarantees an active UI frame with a
        // live `g_ui_ctx` on the calling thread.
        unsafe { sys::fl_text_input_sync_text_focused(self.handle, sys::RawStr::borrow(text)) }
    }

    /// Replaces the text with a copy of `text` when unfocused, or when focused if
    /// [`TextInput::arm_focused_sync`] was called and `text` differs from the last synced value.
    ///
    /// While focused and not armed, the text and revert snapshot are left intact while the last
    /// synced value advances to `text`, so a later armed step back to an earlier value is still
    /// applied. Any call consumes the armed flag (including rejected input). When armed while
    /// focused, this behaves like [`TextInput::sync_text_focused`]. Call this inside a frame
    /// callback.
    ///
    /// # Panics
    /// Panics when called outside an active UI frame or off the thread that owns the live
    /// [`Application`](crate::Application).
    #[inline]
    pub fn sync_text_if_armed(&mut self, text: impl AsRef<str>) {
        let text = text.as_ref();
        let _frame = open_frame_guard("TextInput::sync_text_if_armed");
        // SAFETY: self.handle is the live handle fl_text_input_create returned; RawStr::borrow is valid for
        // the call (C copies the bytes before returning); and _frame guarantees an active UI frame with a
        // live `g_ui_ctx` on the calling thread.
        unsafe { sys::fl_text_input_sync_text_if_armed(self.handle, sys::RawStr::borrow(text)) }
    }

    /// Emit the text-input widget for this handle labelled label and return its interaction Signal.
    /// The Signal's text_changed, submitted (Enter) and cancelled (Escape) are true only on the frame they
    /// happen. Call inside a frame callback.
    ///
    /// # Panics
    /// Panics when called off the thread that owns the live [`Application`](crate::Application).
    #[inline]
    pub fn show_default(&mut self, label: impl AsRef<str>) -> sys::Signal {
        let label = label.as_ref();
        let _frame = frame_thread_guard("TextInput::show_default");
        // SAFETY: self.handle is the live handle fl_text_input_create returned; fl_frame_str copies
        // label's bytes into the frame arena, so the string C receives outlives the call; and
        // _frame keeps the frame context to its owning thread for the call.
        unsafe {
            sys::fl_text_input_show(
                sys::fl_frame_str(label.as_ptr().cast(), label.len()),
                self.handle,
            )
        }
    }

    /// Emit the text-input widget with per-call configuration. config controls placeholder text, width,
    /// maximum length, and shared focus behavior. A zero configuration preserves the default behavior.
    ///
    /// # Panics
    /// Panics when called off the thread that owns the live [`Application`](crate::Application).
    #[inline]
    pub fn show(&mut self, label: impl AsRef<str>, config: TextInputConfig<'_>) -> sys::Signal {
        let label = label.as_ref();
        let _frame = frame_thread_guard("TextInput::show");
        let config = config.to_sys();
        // SAFETY: as show_default; config borrows strings that outlive the call.
        unsafe {
            sys::fl_text_input_show_impl(
                sys::fl_frame_str(label.as_ptr().cast(), label.len()),
                self.handle,
                config,
            )
        }
    }
}

impl Theme {
    /// Inject the resolved theme palette flowi reads when painting widgets, replacing the active base theme.
    /// colors is copied, so a reference to a temporary is fine; each call replaces the previously stored
    /// palette, which stays in effect for every subsequent frame.
    ///
    /// # Panics
    /// Panics when called off the thread that owns the live [`Application`](crate::Application).
    #[inline]
    pub fn update(colors: &sys::ThemeColors) {
        let _frame = frame_thread_guard("Theme::update");
        // SAFETY: ThemeColors is a plain repr(C) palette of color fields that owns nothing, so a
        // bitwise copy is a valid second value.
        let copy = unsafe { core::ptr::read(colors) };
        let mut slot = locked(&PALETTE);
        let stored: *const sys::ThemeColors = match slot.as_mut() {
            Some(palette) => {
                **palette = copy;
                &**palette
            }
            None => &**slot.insert(Box::new(copy)),
        };
        // SAFETY: stored points into a heap box owned by the process-lifetime PALETTE, which is
        // never freed or moved, so the pointer C retains stays valid. The lock excludes concurrent
        // writers, and _frame keeps the in-place overwrite on the thread that
        // also reads the palette while painting.
        unsafe { sys::fl_theme_update(stored) }
    }
}

/// RAII scope guard returned by [`Popup::begin`]. The scope it opens closes when this guard drops
/// (running `fl_popup_end` unless the scope was already unwound by [`Layout::unwind_to`]); bind it
/// (`let _guard = Popup::begin(...)`) so it lives for the duration of the scoped content. Close it
/// explicitly instead by handing it to [`Popup::end`].
#[must_use = "the scope closes when this guard drops; bind it for the duration of the scoped content"]
pub struct PopupScope {
    frame_epoch: u64,
    guard_cp: sys::LayoutCheckpoint,
}

impl Drop for PopupScope {
    fn drop(&mut self) {
        let _frame = frame_thread_guard("Popup::end");
        if self.frame_epoch != 0 {
            // SAFETY: `fl_frame_epoch` reads calling-thread-local state only.
            if unsafe { sys::fl_frame_epoch() } != self.frame_epoch {
                return;
            }
        }
        if scope_was_unwound(self.guard_cp) {
            return;
        }
        // SAFETY: `_frame` holds the frame thread guard and this scope has not been unwound.
        unsafe { sys::fl_popup_end() };
    }
}

impl Popup {
    /// Starts a popup scope anchored to `anchor_id`.
    ///
    /// Everything you draw until [`Popup::end`] is part of the popup. Returns a [`PopupScope`]
    /// guard that ends the scope when it drops.
    ///
    /// # Panics
    /// Panics when called off the thread that owns the live [`Application`](crate::Application).
    #[inline]
    pub fn begin<'id>(anchor_id: impl Into<LayoutId<'id>>, config: PopupConfig) -> PopupScope {
        let anchor_id: LayoutId<'_> = anchor_id.into();
        let _frame = frame_thread_guard("Popup::begin");
        // SAFETY: `_frame` holds the frame thread guard; `anchor_id` and `config` convert into
        // valid C ABI structs for this call.
        unsafe { sys::fl_popup_begin(anchor_id.into_sys(), config.to_sys()) };
        // SAFETY: `fl_frame_epoch` reads calling-thread-local state only.
        let frame_epoch = unsafe { sys::fl_frame_epoch() };
        let guard_cp = guard_checkpoint();
        PopupScope {
            frame_epoch,
            guard_cp,
        }
    }

    /// Ends the popup scope started with [`Popup::begin`].
    #[inline]
    pub fn end(scope: PopupScope) {
        drop(scope);
    }

    /// Closes the active popup or menu focus scope if it matches `anchor_id`.
    ///
    /// Modal scopes are left to their owner and ignored by this call. Borrows the id bytes for
    /// synchronous hashing instead of copying into the frame arena, so it is also safe between
    /// frames, and is a no-op when no [`Application`](crate::Application) UI context is live.
    ///
    /// # Panics
    /// Panics when called off the thread that owns the live [`Application`](crate::Application).
    #[inline]
    pub fn close_scope<'a>(anchor_id: impl Into<LayoutId<'a>>) {
        let anchor_id = anchor_id.into();
        let owner = frame_thread_guard("Popup::close_scope");
        // SAFETY: `fl_frame_is_open` reads only a thread-local pointer with no preconditions.
        let has_ctx = owner.is_some_and(|o| o.has_ui_ctx) || unsafe { sys::fl_frame_is_open() };
        if !has_ctx {
            return;
        }
        let raw_id = sys::LayoutId {
            name: sys::RawStr::borrow(&anchor_id.name),
            id: anchor_id.seed,
        };
        // SAFETY: `has_ctx` proves a live UI context on this thread (either owned by the live
        // `Application` locked by `owner` or a C-driven frame open on this thread), and
        // `fl_popup_close_scope` only hashes `raw_id.name` synchronously without retaining the
        // pointer.
        unsafe { sys::fl_popup_close_scope(raw_id) }
    }
}

/// RAII scope guard returned by [`Modal::begin`]. The modal content scope closes when this guard
/// drops (running `fl_modal_end` if the guard is armed and still in the opening frame); bind it
/// (`let _guard = Modal::begin(...)`) so it lives for the duration of the modal content. Close it
/// explicitly instead by passing it to [`Modal::end`].
#[must_use = "the scope closes when this guard drops; bind it for the duration of the scoped content"]
pub struct ModalScope {
    frame_epoch: u64,
    guard_cp: sys::LayoutCheckpoint,
    _not_send: PhantomData<*const ()>,
}

impl Drop for ModalScope {
    fn drop(&mut self) {
        if self.frame_epoch == 0 {
            return;
        }
        // SAFETY: `fl_frame_epoch` reads calling-thread-local state only, so an expired token
        // discards itself without racing or panicking against another thread's Application.
        if unsafe { sys::fl_frame_epoch() } != self.frame_epoch {
            return;
        }
        let _frame = frame_thread_guard("Modal::end");
        // SAFETY: `fl_frame_epoch` reads calling-thread-local state only.
        if unsafe { sys::fl_frame_epoch() } != self.frame_epoch {
            return;
        }
        if scope_was_unwound(self.guard_cp) {
            return;
        }
        // SAFETY: `_frame` holds the frame lock and `fl_frame_epoch()` confirmed the same native
        // UI frame that opened this scope is still open on this thread.
        unsafe { sys::fl_modal_end() };
    }
}

/// A modal scope that blocks input to everything outside it and takes focus.
///
/// While the dialog is visible, call [`Modal::begin_frame`] first in each frame, before any
/// widgets are drawn. Then call [`Modal::begin`], draw the dialog content, and let the returned
/// [`ModalScope`] drop (or pass it to [`Modal::end`]). When the dialog closes, call
/// [`Modal::close`].
///
/// [`Popup::message_box`] is a ready-made confirm dialog. Use this API when you draw the dialog
/// content yourself.
pub struct Modal;

fn modal_scope_is_empty(scope_id: &LayoutId<'_>) -> bool {
    scope_id.name.is_empty() && scope_id.seed == 0
}

fn modal_scope_is_valid(scope_id: &LayoutId<'_>) -> bool {
    !modal_scope_is_empty(scope_id)
        && crate::element_id(&scope_id.name, scope_id.seed) != crate::ElementId::INVALID
}

impl Modal {
    /// Blocks input to the widgets outside the modal.
    ///
    /// On the first frame it remembers the focused widget so [`Modal::close`] can give focus back.
    /// An empty `scope_id` with a zero seed does nothing.
    ///
    /// # Panics
    /// Panics unless an active UI frame is open on the calling thread.
    #[inline]
    pub fn begin_frame<'a>(scope_id: impl Into<LayoutId<'a>>) {
        let scope_id = scope_id.into();
        let _frame = open_frame_guard("Modal::begin_frame");
        if modal_scope_is_empty(&scope_id) {
            return;
        }
        let raw_id = sys::LayoutId {
            name: sys::RawStr::borrow(&scope_id.name),
            id: scope_id.seed,
        };
        // SAFETY: `_frame` verified an active native UI frame on this thread, and
        // `fl_modal_begin_frame` hashes `raw_id.name` synchronously without retaining the pointer.
        unsafe { sys::fl_modal_begin_frame(raw_id) }
    }

    /// Starts the modal content, so the widgets you draw next receive input.
    ///
    /// It also does what [`Modal::begin_frame`] does. Use the same `scope_id` for both. An empty
    /// `scope_id` with a zero seed does nothing and returns an unarmed [`ModalScope`].
    ///
    /// # Panics
    /// Panics unless an active UI frame is open on the calling thread.
    #[inline]
    pub fn begin<'a>(scope_id: impl Into<LayoutId<'a>>) -> ModalScope {
        let scope_id = scope_id.into();
        let _frame = open_frame_guard("Modal::begin");
        if !modal_scope_is_valid(&scope_id) {
            return ModalScope {
                frame_epoch: 0,
                guard_cp: sys::LayoutCheckpoint::INVALID,
                _not_send: PhantomData,
            };
        }
        let raw_id = sys::LayoutId {
            name: sys::RawStr::borrow(&scope_id.name),
            id: scope_id.seed,
        };
        // SAFETY: `_frame` verified an active native UI frame on this thread, and
        // `fl_modal_begin` hashes `raw_id.name` synchronously without retaining the pointer.
        unsafe { sys::fl_modal_begin(raw_id) };
        // SAFETY: `fl_frame_epoch` reads calling-thread-local state only.
        let frame_epoch = unsafe { sys::fl_frame_epoch() };
        let guard_cp = guard_checkpoint();
        ModalScope {
            frame_epoch,
            guard_cp,
            _not_send: PhantomData,
        }
    }

    /// Ends the modal content started with [`Modal::begin`].
    ///
    /// The modal stays open until [`Modal::close`].
    #[inline]
    pub fn end(scope: ModalScope) {
        drop(scope);
    }

    /// Closes the modal and gives focus back to the widget that had it before the modal opened.
    ///
    /// Is a no-op when no [`Application`](crate::Application) UI context is live.
    ///
    /// # Panics
    /// Panics when called off the thread that owns the live [`Application`](crate::Application).
    #[inline]
    pub fn close() {
        let owner = frame_thread_guard("Modal::close");
        // SAFETY: `fl_frame_is_open` reads calling-thread-local state only.
        let has_ctx = owner.is_some_and(|o| o.has_ui_ctx) || unsafe { sys::fl_frame_is_open() };
        if !has_ctx {
            return;
        }
        // SAFETY: `has_ctx` proves a live UI context on this thread (either owned by the live
        // `Application` locked by `owner` or a C-driven frame open on this thread).
        unsafe { sys::fl_modal_close() };
    }
}
