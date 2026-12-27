//! The one thread that drives the C toolkit's global frame context.
//!
//! The C toolkit keeps a single process-wide UI context, so two applications, or an
//! application and a widget call from another thread, would race it. A live
//! [`Application`](crate::Application) holds a [`FrameClaim`]: no second application can be
//! created while it is held, and the frame entry points refuse to run on any other thread. Each
//! holds the claim lock for its whole C call, so an application cannot come up under them.
//!
//! Generated forwarders of `#[frame_context]` api blocks open with [`open_frame_guard`]
//! (`open_frame`, required for frame-arena lowering and per-frame UI emission),
//! [`ui_context_or_open_frame_guard`] (`live_context`, for queries and setup requiring a live UI
//! context), or [`frame_thread_guard`] (bare `[frame]`, for queries with a defined fallback when
//! no UI context is current). Hand-written entry points use the same guards according to their
//! preconditions. Each runs the caller's own conversions first, then takes the guard, then
//! converts into the C types.

use std::marker::PhantomData;
use std::sync::{Mutex, MutexGuard, PoisonError};
use std::thread::{self, ThreadId};

use crate::sys;

use crate::generated::popup::PopupConfig;
use crate::generated::widget_config::TextInputConfig;
use crate::{
    Dock, Font, Icon, ImageFormat, ImageLoadOptions, Layout, LayoutId, ListUniform, Menu, MenuBar,
    Mount, Popup, Scroll, TextInput, Theme, ThemeColors, UiMenubarMenu, UiSubmenu,
};

pub(crate) fn frame_is_open() -> bool {
    // SAFETY: `fl_frame_is_open` reads calling-thread-local state only.
    unsafe { sys::fl_frame_is_open() }
}

fn guard_checkpoint() -> sys::LayoutCheckpoint {
    // SAFETY: `fl_layout_checkpoint` checks thread-local `fl_frame_is_open` before reading
    // `g_ui_ctx` and returns `INVALID` when no frame is open.
    unsafe { sys::fl_layout_checkpoint() }
}

pub(crate) fn scope_is_open(guard_cp: sys::LayoutCheckpoint) -> bool {
    if guard_cp == sys::LayoutCheckpoint::INVALID {
        return false;
    }
    // SAFETY: `fl_layout_scope_is_open` verifies `fl_frame_is_open` (thread-local) before reading
    // the active frame's `scope_stack`.
    unsafe { sys::fl_layout_scope_is_open(guard_cp) }
}

fn noop_scope_close(_: sys::LayoutCheckpoint) {}

fn popup_end_scope(guard_cp: sys::LayoutCheckpoint) {
    let _frame = frame_thread_guard("Popup::end");
    // SAFETY: `_frame` holds the frame thread guard and `ScopeGuard` confirmed the opening frame
    // is still active and this scope is still open on C's `scope_stack`.
    unsafe { sys::fl_popup_end_scope(guard_cp) };
}

fn modal_end_scope(guard_cp: sys::LayoutCheckpoint) {
    let _frame = frame_thread_guard("Modal::end");
    // SAFETY: `_frame` holds the frame lock and `ScopeGuard` confirmed the opening frame is still
    // active and this scope is still open on C's `scope_stack`.
    unsafe { sys::fl_modal_end_scope(guard_cp) };
}

/// Unified `!Send` RAII scope guard that runs a C teardown callback on drop only when the opening
/// frame epoch is still current on this thread and the scope checkpoint is still open on C's
/// `scope_stack`.
pub(crate) struct ScopeGuard {
    frame_epoch: u64,
    guard_cp: sys::LayoutCheckpoint,
    close: fn(sys::LayoutCheckpoint),
    _not_send: PhantomData<*const ()>,
}

impl ScopeGuard {
    pub(crate) fn arm(close: fn(sys::LayoutCheckpoint)) -> Self {
        // SAFETY: `fl_frame_epoch` reads calling-thread-local state only.
        let frame_epoch = unsafe { sys::fl_frame_epoch() };
        let guard_cp = guard_checkpoint();
        Self {
            frame_epoch,
            guard_cp,
            close,
            _not_send: PhantomData,
        }
    }

    pub(crate) const fn unarmed() -> Self {
        Self {
            frame_epoch: 0,
            guard_cp: sys::LayoutCheckpoint::INVALID,
            close: noop_scope_close,
            _not_send: PhantomData,
        }
    }

    pub(crate) fn frame_epoch(&self) -> u64 {
        self.frame_epoch
    }

    pub(crate) fn checkpoint(&self) -> sys::LayoutCheckpoint {
        self.guard_cp
    }

    /// Disarms the guard and returns whether its opening frame and scope checkpoint are still live.
    pub(crate) fn disarm(&mut self) -> bool {
        let epoch = self.frame_epoch;
        self.frame_epoch = 0;
        if epoch == 0 {
            return false;
        }
        // SAFETY: `fl_frame_epoch` reads calling-thread-local state only, so an expired token
        // discards itself without racing or panicking against another thread's Application.
        if unsafe { sys::fl_frame_epoch() } != epoch {
            return false;
        }
        scope_is_open(self.guard_cp)
    }
}

impl Drop for ScopeGuard {
    fn drop(&mut self) {
        if self.disarm() {
            (self.close)(self.guard_cp);
        }
    }
}

/// Defines `!Send` RAII closers backed by [`ScopeGuard`]: hidden guards whose drop runs the given
/// end call only while the opening frame epoch is still current and the scope is still on C's
/// `scope_stack`.
macro_rules! end_guards {
    ($($(#[$doc:meta])* $name:ident => $end:path;)+) => {
        $(
            $(#[$doc])*
            #[doc(hidden)]
            pub struct $name {
                _guard: ScopeGuard,
            }

            impl $name {
                #[allow(clippy::new_without_default)]
                pub fn new() -> $name {
                    $name {
                        _guard: ScopeGuard::arm(|_| $end()),
                    }
                }
            }
        )+
    };
}

end_guards! {
    /// RAII closer emitted by the layout-container macros ([`crate::layout!`], [`crate::row!`],
    /// [`crate::col!`], [`crate::placed!`], [`crate::floating!`]): [`Layout::end`] runs on drop, so
    /// the container closes even when the body panics or returns early.
    LayoutEndGuard => Layout::end;

    /// RAII closer emitted by [`crate::scroll!`]: [`Scroll::area_end`] runs on drop. See
    /// [`LayoutEndGuard`].
    ScrollEndGuard => Scroll::area_end;

    /// RAII closer emitted by [`crate::menu!`]: [`Menu::end`] runs on drop. See [`LayoutEndGuard`].
    MenuEndGuard => Menu::end;

    /// RAII closer emitted by [`crate::menu_region!`]: [`Menu::region_end`] runs on drop. See
    /// [`LayoutEndGuard`].
    MenuRegionEndGuard => Menu::region_end;

    /// RAII closer emitted by [`crate::menubar!`]: [`MenuBar::end`] runs on drop. See
    /// [`LayoutEndGuard`].
    MenuBarEndGuard => MenuBar::end;

    /// RAII closer emitted by [`crate::submenu!`]: [`UiSubmenu::end`] runs on drop. See
    /// [`LayoutEndGuard`].
    SubmenuEndGuard => UiSubmenu::end;

    /// RAII closer emitted by [`crate::menubar_menu!`]: [`UiMenubarMenu::end`] runs on drop. See
    /// [`LayoutEndGuard`].
    MenubarMenuEndGuard => UiMenubarMenu::end;

    /// RAII closer emitted by [`crate::dock_panel!`]: [`Dock::panel_end`] runs on drop. See
    /// [`LayoutEndGuard`].
    DockPanelEndGuard => Dock::panel_end;
}

/// Run a mount-relative resource loader under `ui_context_or_open_frame_guard`.
fn with_mount_loader<M, R>(
    entry_point: &str,
    mount: &Mount,
    relative_path: impl AsRef<str>,
    f: impl FnOnce(*mut M, sys::RawStr) -> R,
) -> R {
    let relative_path = relative_path.as_ref();
    let _frame = ui_context_or_open_frame_guard(entry_point);
    f(mount.as_raw().cast(), sys::RawStr::borrow(relative_path))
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

impl ListUniform {
    /// Ends the list and returns the measured viewport, scroll offsets and exact visible row range
    /// for this frame.
    ///
    /// # Panics
    /// Panics unless an active UI frame is open on the calling thread.
    #[inline]
    pub fn end() -> sys::ListUniformResult {
        Self::end_result()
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

    /// Mount-relative font loading, over the same [`Mount`] handle the VFS operations borrow. A host
    /// that serves its assets out of its own data mount uses these instead of [`Font::load`] and
    /// [`Icon::get`], which resolve against flowi's hidden working-directory asset mount.
    ///
    /// Start loading a TTF from relative_path within mount at default_size (unscaled px; 0 selects a
    /// built-in default). Returns the font id to poll with [`Font::is_loaded`], or a zero (invalid) handle.
    ///
    /// # Panics
    /// Panics unless a live [`Application`](crate::Application) with a UI context or an active UI
    /// frame owns the calling thread.
    #[inline]
    pub fn load_mount(
        mount: &Mount,
        relative_path: impl AsRef<str>,
        default_size: u16,
    ) -> sys::FontId {
        with_mount_loader("Font::load_mount", mount, relative_path, |m, p| {
            // SAFETY: `with_mount_loader` holds the UI-context guard and borrows `mount` and `path`.
            unsafe { sys::fl_font_load_mount(m, p, default_size) }
        })
    }

    /// Register the face at relative_path within mount as the fallback flowi draws glyphs from when the
    /// primary font lacks them (typically Noto Sans, for full Latin Extended coverage). False on failure.
    ///
    /// # Panics
    /// Panics unless a live [`Application`](crate::Application) with a UI context or an active UI
    /// frame owns the calling thread.
    #[inline]
    pub fn load_fallback(mount: &Mount, relative_path: impl AsRef<str>) -> bool {
        with_mount_loader("Font::load_fallback", mount, relative_path, |m, p| {
            // SAFETY: `with_mount_loader` holds the UI-context guard and borrows `mount` and `path`.
            unsafe { sys::fl_font_load_fallback(m, p) }
        })
    }
}

impl Icon {
    /// Load the standard toolkit icon set (checkmark, chevron, warning) from mount, so flowi's own chrome
    /// has images to draw. Fetch an individual one afterwards with [`Icon::get`].
    ///
    /// # Panics
    /// Panics unless a live [`Application`](crate::Application) with a UI context or an active UI
    /// frame owns the calling thread.
    #[inline]
    pub fn load(mount: &Mount) {
        let _frame = ui_context_or_open_frame_guard("Icon::load");
        // SAFETY: `_frame` verified a live UI context on this thread; the opaque FlVfsMount pointer
        // cast borrows a live mount for the call.
        unsafe { sys::fl_icon_load(mount.as_raw().cast()) };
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

    /// Mount-relative image loading, over the same [`Mount`] handle the VFS operations borrow.
    ///
    /// Start an asynchronous image load of relative_path within mount, applying options. Returns the
    /// image handle to poll with [`Image::status`], or 0 when the request could not be started. The load
    /// keeps reading through mount after this returns, so keep the mount open until the load completes.
    ///
    /// # Panics
    /// Panics unless a live [`Application`](crate::Application) with a UI context or an active UI
    /// frame owns the calling thread.
    #[inline]
    pub fn load_mount(
        mount: &Mount,
        relative_path: impl AsRef<str>,
        options: ImageLoadOptions,
    ) -> sys::ImageHandle {
        with_mount_loader("Image::load_mount", mount, relative_path, |m, p| {
            // SAFETY: `with_mount_loader` holds the UI-context guard and borrows `mount` and `path`.
            unsafe { sys::fl_image_load_mount(m, p, options) }
        })
    }

    /// Upload pixels as a static image and return a handle that is ready immediately. Use it for an
    /// image a program generates (a rendered waveform, a plotted curve, a procedural texture), which has no
    /// file to [`Image::load`]. The buffer is copied during the call, so the caller may drop it on return.
    ///
    /// pixels must hold exactly width × height pixels tightly packed, at the byte width format implies:
    /// 1 for [`ImageFormat::Alpha`], 3 for [`ImageFormat::RGB`], 4 for [`ImageFormat::RGBA`] and
    /// [`ImageFormat::XRGB`]. There is no stride parameter: a buffer with padded rows must be repacked first.
    ///
    /// # Panics
    ///
    /// When `pixels.len()` is not that exact size, when `width` or `height` is negative, when
    /// `format` is one the raw upload path does not accept ([`ImageFormat::Default`],
    /// [`ImageFormat::Deinterleaved`]), or when no live [`Application`](crate::Application) with a
    /// UI context or active UI frame owns the calling thread.
    pub fn from_pixels(
        pixels: &[u8],
        width: i32,
        height: i32,
        format: ImageFormat,
    ) -> sys::ImageHandle {
        let bytes_per_pixel = match format {
            ImageFormat::Alpha => 1usize,
            ImageFormat::RGB => 3,
            ImageFormat::RGBA | ImageFormat::XRGB => 4,
            ImageFormat::Default | ImageFormat::Deinterleaved => {
                panic!(
                    "Image::from_pixels does not accept {format:?}; use Alpha, RGB, RGBA or XRGB"
                )
            }
        };
        assert!(
            width >= 0 && height >= 0,
            "Image::from_pixels got a negative size ({width}x{height})"
        );
        let expected = (width as usize) * (height as usize) * bytes_per_pixel;
        assert!(
            pixels.len() == expected,
            "Image::from_pixels got {} bytes for a {width}x{height} {format:?} image, expected {expected}",
            pixels.len()
        );
        let _frame = ui_context_or_open_frame_guard("Image::from_pixels");

        // SAFETY: `_frame` verified a live UI context on this thread and serializes access to the
        // image system; the pointer addresses expected initialised bytes, which the assert above
        // established is exactly the extent the C side reads for this size and format, and the
        // image system copies them out before returning.
        unsafe { sys::fl_image_create_from_pixels(pixels.as_ptr().cast(), width, height, format) }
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

    /// Returns true if the text field lost keyboard focus on the current frame.
    ///
    /// Fires for a single frame when focus moves away (for example via Tab, Escape with
    /// [`TextInputConfig::revert_on_cancel`](crate::TextInputConfig#structfield.revert_on_cancel),
    /// or a click outside the field and its anchored overlays). Call this after [`TextInput::show`]
    /// on the same frame while a UI context is active.
    ///
    /// # Panics
    /// Panics when called without a live [`Application`](crate::Application) or an active native
    /// host frame on the calling thread, or off the thread that owns the live context.
    #[inline]
    pub fn blurred(&self) -> bool {
        let _frame = ui_context_or_open_frame_guard("TextInput::blurred");
        // SAFETY: self.handle is the live handle fl_text_input_create returned, and _frame
        // guarantees a live `g_ui_ctx` on the calling thread.
        unsafe { sys::fl_text_input_blurred(self.handle) }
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

    /// The active theme palette flowi is painting with. The read counterpart of [`Theme::update`]: a widget
    /// deriving its own colors (a selection tint, a perceptually adjusted hover) starts from these.
    ///
    /// # Panics
    /// Panics when called off the thread that owns the live [`Application`](crate::Application).
    #[inline]
    pub fn colors() -> ThemeColors {
        let _frame = frame_thread_guard("Theme::colors");
        // SAFETY: flowi always has a resolved palette, so fl_theme_colors returns a valid, aligned pointer
        // to it; the read copies the Copy struct out and the pointer does not escape. _frame keeps
        // Theme::update from overwriting the palette during the read.
        unsafe { sys::fl_theme_colors().read() }
    }
}

/// RAII scope guard returned by [`Popup::begin`]. The scope it opens closes when this guard drops
/// (running `fl_popup_end_scope` if the scope is still open on C's `scope_stack`); bind it
/// (`let _guard = Popup::begin(...)`) so it lives for the duration of the scoped content. Close it
/// explicitly instead by handing it to [`Popup::end`].
#[must_use = "the scope closes when this guard drops; bind it for the duration of the scoped content"]
pub struct PopupScope {
    _guard: ScopeGuard,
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
        PopupScope {
            _guard: ScopeGuard::arm(popup_end_scope),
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
        let has_ctx = owner.is_some_and(|o| o.has_ui_ctx) || frame_is_open();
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
/// drops (running `fl_modal_end_scope` if the guard is armed and its scope is still open in the
/// opening frame); bind it (`let _guard = Modal::begin(...)`) so it lives for the duration of the
/// modal content. Close it explicitly instead by passing it to [`Modal::end`].
#[must_use = "the scope closes when this guard drops; bind it for the duration of the scoped content"]
pub struct ModalScope {
    _guard: ScopeGuard,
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
                _guard: ScopeGuard::unarmed(),
            };
        }
        let raw_id = sys::LayoutId {
            name: sys::RawStr::borrow(&scope_id.name),
            id: scope_id.seed,
        };
        // SAFETY: `_frame` verified an active native UI frame on this thread, and
        // `fl_modal_begin` hashes `raw_id.name` synchronously without retaining the pointer.
        unsafe { sys::fl_modal_begin(raw_id) };
        ModalScope {
            _guard: ScopeGuard::arm(modal_end_scope),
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
        let has_ctx = owner.is_some_and(|o| o.has_ui_ctx) || frame_is_open();
        if !has_ctx {
            return;
        }
        // SAFETY: `has_ctx` proves a live UI context on this thread (either owned by the live
        // `Application` locked by `owner` or a C-driven frame open on this thread).
        unsafe { sys::fl_modal_close() };
    }
}
