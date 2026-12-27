use std::cell::Cell;
use std::panic::{catch_unwind, AssertUnwindSafe};
use std::rc::Rc;

use flowi::{col, grow, Application, Dock, Font, Image, WindowSettings};

// The app owns each window's state, so frames are counted through a shared cell. Element
// ids are app-global across every window of a tick, so each window names its root.
fn count_frame(root: &str, counter: &mut Rc<Cell<u32>>) {
    col! { root, width: grow!(), height: grow!() {} }
    counter.set(counter.get() + 1);
}

fn main_frame(counter: &mut Rc<Cell<u32>>) {
    count_frame("main_root", counter);
}

struct DropTracked {
    frames: Rc<Cell<u32>>,
    dropped: Rc<Cell<bool>>,
}

impl Drop for DropTracked {
    fn drop(&mut self) {
        self.dropped.set(true);
    }
}

fn second_frame(state: &mut DropTracked) {
    count_frame("second_root", &mut state.frames);
}

fn assert_repeated_open_close_reclaims_contexts(
    app: &mut Application,
    main_state: &mut Rc<Cell<u32>>,
) {
    // Repeated open/close past the 16-slot pool frees every closed window context cleanly.
    for i in 0..20 {
        let frames = Rc::new(Cell::new(0u32));
        let dropped = Rc::new(Cell::new(false));
        let win = app.open_window(
            WindowSettings::new("churn", 120, 90),
            DropTracked {
                frames: frames.clone(),
                dropped: dropped.clone(),
            },
            second_frame,
        );
        assert!(app.tick(main_state, main_frame));
        assert_eq!(frames.get(), 1, "window {i} ran once before close");
        assert!(!dropped.get(), "window {i} still live before close");
        app.close_window(win);
        assert!(app.tick(main_state, main_frame));
        assert!(
            dropped.get(),
            "window {i} context must drop immediately after closing"
        );
    }
}

fn assert_window_drop_guards_resource_loaders(mut app: Application) {
    // Resource loaders called from a secondary-window destructor during `Application::drop` panic.
    struct LoaderOnDrop(Rc<Cell<bool>>);
    impl Drop for LoaderOnDrop {
        fn drop(&mut self) {
            let font_refused = catch_unwind(|| Font::load_default(16)).is_err();
            let image_refused = catch_unwind(|| Image::load("missing.png")).is_err();
            self.0.set(font_refused && image_refused);
        }
    }
    let drop_guarded = Rc::new(Cell::new(false));
    let _kept_open = app.open_window(
        WindowSettings::new("drop_check", 120, 90),
        LoaderOnDrop(drop_guarded.clone()),
        |_| {},
    );
    drop(app);
    assert!(
        drop_guarded.get(),
        "resource loaders called from a window-state destructor during Application::drop must panic"
    );
}

#[test]
fn headless_multi_window_open_close() {
    let mut app = Application::new(200, 150, true);

    let main_frames = Rc::new(Cell::new(0u32));
    let sec_frames = Rc::new(Cell::new(0u32));
    let sec_dropped = Rc::new(Cell::new(false));

    // The secondary's frame context is heap-owned by the app and runs every
    // tick alongside main's.
    let second = app.open_window(
        WindowSettings::new("second", 160, 120),
        DropTracked {
            frames: sec_frames.clone(),
            dropped: sec_dropped.clone(),
        },
        second_frame,
    );

    // One tick runs both windows' callbacks, each against its own state: the main
    // window's is the one passed to tick, the second's is the one it was opened
    // with.
    let mut main_state = main_frames.clone();
    assert!(
        app.tick(&mut main_state, main_frame),
        "tick with two windows keeps running"
    );
    assert_eq!(main_frames.get(), 1, "main window's frame ran this tick");
    assert_eq!(
        sec_frames.get(),
        1,
        "second window's frame ran this tick (its own callback + state)"
    );
    assert!(
        !sec_dropped.get(),
        "live secondary window's context must stay alive"
    );

    // The secondary is torn down at the next tick boundary and its Rust context drops immediately.
    app.close_window(second);
    assert!(
        app.tick(&mut main_state, main_frame),
        "closing a non-main window leaves the app running"
    );
    assert_eq!(
        main_frames.get(),
        2,
        "main window keeps ticking after the secondary closed"
    );
    assert_eq!(
        sec_frames.get(),
        1,
        "closed secondary window's frame no longer runs (close hit only it)"
    );
    assert!(
        sec_dropped.get(),
        "closed secondary window's context must drop on the close tick, before Application drop"
    );

    assert_repeated_open_close_reclaims_contexts(&mut app, &mut main_state);

    assert!(
        catch_unwind(AssertUnwindSafe(|| {
            app.open_window(WindowSettings::new("zero", 0, 100), (), |_| {})
        }))
        .is_err(),
        "open_window with zero width must panic"
    );

    assert_window_drop_guards_resource_loaders(app);
    assert_promoted_dock_window_uses_current_tick_context();
}

#[derive(Default)]
struct PromoteProbe {
    built: bool,
    promoted: bool,
    panel_a_draws: u32,
    panel_b_draws: u32,
}

fn emit_promote_workspace(p: &mut PromoteProbe) {
    const PANEL_A: u64 = 101;
    const PANEL_B: u64 = 102;
    if !p.built {
        Dock::add_panel(PANEL_A);
        Dock::add_panel(PANEL_B);
        p.built = true;
    }
    Dock::workspace_begin();
    Dock::workspace_emit();
    if Dock::panel(PANEL_A, "Panel A") {
        p.panel_a_draws += 1;
        Dock::panel_end();
    }
    if Dock::panel(PANEL_B, "Panel B") {
        p.panel_b_draws += 1;
        Dock::panel_end();
    }
    Dock::workspace_end();
    if !p.promoted {
        Dock::promote_panel(PANEL_A);
        p.promoted = true;
    }
}

/// Drives a tick from a dedicated stack frame and closure type.
#[inline(never)]
fn tick_with_closure_a(app: &mut Application, probe: &mut PromoteProbe) {
    let mut marker = [0xA5u8; 256];
    assert!(app.tick(probe, |p| {
        marker[0] = marker[0].wrapping_add(1);
        emit_promote_workspace(p);
    }));
}

#[inline(never)]
fn tick_with_closure_b(app: &mut Application, probe: &mut PromoteProbe, extra_draws: &mut u32) {
    let mut clobber = [0x5Au8; 512];
    assert!(app.tick(probe, |p| {
        clobber[0] = clobber[0].wrapping_add(1);
        *extra_draws += 1;
        emit_promote_workspace(p);
    }));
}

fn assert_promoted_dock_window_uses_current_tick_context() {
    let mut app = Application::new(400, 300, true);
    let mut probe = PromoteProbe::default();

    // Tick 1 queues the promote; tick 2 flushes it and queues the OS window; tick 3 materializes it.
    tick_with_closure_a(&mut app, &mut probe);
    tick_with_closure_a(&mut app, &mut probe);

    let mut extra_draws = 0u32;
    tick_with_closure_b(&mut app, &mut probe, &mut extra_draws);
    tick_with_closure_b(&mut app, &mut probe, &mut extra_draws);

    assert_eq!(
        extra_draws, 4,
        "each post-promotion tick must run the current tick's callback for both main and promoted windows"
    );
    assert!(
        probe.panel_a_draws >= 2 && probe.panel_b_draws >= 2,
        "both the promoted panel and main panel must draw across ticks"
    );
}
