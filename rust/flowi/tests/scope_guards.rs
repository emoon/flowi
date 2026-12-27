//! Cross-frame epoch safety, SelectionSet invalidation, and RAII teardown for unified `!Send`
//! scope guards (`LayoutEndGuard`, `ScrollEndGuard`, `PopupScope`, `ModalScope`, `ListScope`,
//! `TreeScope`).

use std::panic::{catch_unwind, AssertUnwindSafe};

use flowi::{
    col, fixed, Application, EmbeddedSettings, Layout, LayoutConfig, LayoutEndGuard, List,
    ListConfig, ListOpts, ListScope, Popup, PopupConfig, PopupScope, Scroll, ScrollAreaConfig,
    ScrollEndGuard, SelectionSet, Tree, TreeConfig, TreeRow, TreeScope,
};

const IDS: [u64; 3] = [1, 2, 3];
const ROWS: [TreeRow; 1] = [TreeRow {
    id: 1,
    depth: 0,
    has_children: false,
    expanded: false,
}];

struct StaleGuards {
    layout: LayoutEndGuard,
    scroll: ScrollEndGuard,
    popup: PopupScope,
    list: ListScope<'static>,
    tree: TreeScope<'static>,
}

fn assert_begin_requires_open_frame() {
    assert!(catch_unwind(|| {
        let _ = List::begin("no_frame", &IDS, None, ListConfig::default());
    })
    .is_err());
    assert!(catch_unwind(|| {
        let _ = Tree::begin("no_frame", &ROWS, None, TreeConfig::default());
    })
    .is_err());
    assert!(catch_unwind(|| {
        let _ = Tree::begin_virtual("no_frame", 1, &[], None, TreeConfig::default());
    })
    .is_err());
}

fn capture_unwound_guards(app: &mut Application, prefix: &str) -> StaleGuards {
    app.begin_frame(1.0 / 60.0);
    let popup_id = format!("{prefix}_popup");
    let layout_id = format!("{prefix}_layout");
    let scroll_id = format!("{prefix}_scroll");
    let list_id = format!("{prefix}_list");
    let tree_id = format!("{prefix}_tree");

    col! { popup_id.as_str(), width: fixed!(20.0), height: fixed!(20.0) {} }
    let cp = Layout::checkpoint();
    Layout::start(layout_id.as_str());
    Layout::configure(LayoutConfig::default());
    let layout = LayoutEndGuard::new();

    Scroll::area_begin(scroll_id.as_str(), ScrollAreaConfig::default());
    let scroll = ScrollEndGuard::new();

    let popup = Popup::begin(popup_id.as_str(), PopupConfig::default());
    let list = List::begin(list_id.as_str(), &IDS, None, ListConfig::default());
    Layout::unwind_to(cp);

    let cp_tree = Layout::checkpoint();
    let tree = Tree::begin(tree_id.as_str(), &ROWS, None, TreeConfig::default());
    Layout::unwind_to(cp_tree);
    app.end_frame();

    StaleGuards {
        layout,
        scroll,
        popup,
        list,
        tree,
    }
}

fn exercise_live_scopes_against_stale(stale: StaleGuards) {
    assert!(!List::item_begin(1).selected);
    List::item_end();
    assert!(!Tree::item_begin(0).selected);
    Tree::item_end();

    drop(stale.layout);
    drop(stale.scroll);
    drop(stale.popup);

    let mut live_set = SelectionSet::new();
    live_set.set(1, true);
    let live_list = List::begin(
        "live_list",
        &IDS,
        Some(&mut live_set),
        ListConfig::default(),
    );
    assert_eq!(List::end(stale.list).activated_id(), 0);
    assert!(catch_unwind(AssertUnwindSafe(|| {
        let _ = Tree::begin("overlap_tree", &ROWS, None, TreeConfig::default());
    }))
    .is_err());
    assert!(catch_unwind(AssertUnwindSafe(|| {
        let _ = List::show("overlap_show", &[], None, ListOpts::default());
    }))
    .is_err());
    assert!(List::item_begin(1).selected);
    List::item_end();
    let _ = List::end(live_list);

    let live_tree = Tree::begin(
        "live_tree",
        &ROWS,
        Some(&mut live_set),
        TreeConfig::default(),
    );
    assert!(Tree::end(stale.tree).toggle().is_none());
    assert!(Tree::item_begin(0).selected);
    Tree::item_end();
    let _ = Tree::end(live_tree);
}

fn exercise_open_row_drop_and_repeated_unwind() {
    {
        let mut set = SelectionSet::new();
        let _drop_list = List::begin("drop_list", &IDS, Some(&mut set), ListConfig::default());
        let _ = List::item_begin(1);
    }
    {
        let mut set = SelectionSet::new();
        let _drop_tree = Tree::begin("drop_tree", &ROWS, Some(&mut set), TreeConfig::default());
        let _ = Tree::item_begin(0);
    }
    for i in 0..12 {
        let rep_cp = Layout::checkpoint();
        let name = format!("rep_list_{i}");
        let scope = List::begin(name.as_str(), &IDS, None, ListConfig::default());
        Layout::unwind_to(rep_cp);
        let _ = List::end(scope);
    }
}

fn exercise_tree_list_isolation_and_uaf_regressions() {
    {
        let mut set = SelectionSet::new();
        set.set(1, true);
        let tree_cp = Layout::checkpoint();
        let unwound_tree =
            Tree::begin("unwound_tree_then_list", &ROWS, None, TreeConfig::default());
        Layout::unwind_to(tree_cp);
        let _ = Tree::end(unwound_tree);

        let list_scope = List::begin("list_not_tree", &IDS, Some(&mut set), ListConfig::default());
        assert!(!Tree::item_begin(0).selected);
        Tree::item_end();
        let _ = List::end(list_scope);
    }
    {
        let tree_scope = Tree::begin("unwind_tree_row", &ROWS, None, TreeConfig::default());
        let row_cp = Layout::checkpoint();
        let _ = Tree::item_begin(0);
        Layout::unwind_to(row_cp);
        Tree::item_end();
        let _ = Tree::end(tree_scope);
    }
    {
        let mut set = SelectionSet::new();
        set.set(1, true);
        let unwind_cp = Layout::checkpoint();
        let scope = List::begin("unwind_list", &IDS, Some(&mut set), ListConfig::default());
        Layout::unwind_to(unwind_cp);
        let _ = List::end(scope);
        drop(set);
        assert!(!List::item_begin(1).selected);
        List::item_end();
    }
    {
        let mut set = SelectionSet::new();
        set.set(1, true);
        let unwind_cp = Layout::checkpoint();
        let scope = Tree::begin("unwind_tree", &ROWS, Some(&mut set), TreeConfig::default());
        Layout::unwind_to(unwind_cp);
        let _ = Tree::end(scope);
        drop(set);
        assert!(!Tree::item_begin(0).selected);
        Tree::item_end();
    }
    {
        let mut set = SelectionSet::new();
        set.set(1, true);
        let forget_cp = Layout::checkpoint();
        let scope = List::begin("forget_list", &IDS, Some(&mut set), ListConfig::default());
        std::mem::forget(scope);
        drop(set);
        assert!(!List::item_begin(1).selected);
        List::item_end();
        Layout::unwind_to(forget_cp);
    }
}

fn assert_expired_guards_safe_after_app_drop(app: Application, after_drop: StaleGuards) {
    drop(app);
    let (tx_ready, rx_ready) = std::sync::mpsc::channel();
    let (tx_done, rx_done) = std::sync::mpsc::channel();
    let worker = std::thread::spawn(move || {
        let _other_app =
            Application::embedded(EmbeddedSettings::new(160, 120)).expect("other thread flowi");
        tx_ready.send(()).unwrap();
        rx_done.recv().unwrap();
    });
    rx_ready.recv().unwrap();
    drop(after_drop);
    tx_done.send(()).unwrap();
    worker.join().unwrap();
}

#[test]
fn stale_guards_selection_invalidation_and_raii_teardown() {
    let mut app = Application::embedded(EmbeddedSettings::new(320, 240)).expect("embedded flowi");
    assert_begin_requires_open_frame();

    let stale = capture_unwound_guards(&mut app, "stale");

    app.begin_frame(1.0 / 60.0);
    Layout::start("live_layout");
    Layout::configure(LayoutConfig::default());
    let live_layout = LayoutEndGuard::new();

    exercise_live_scopes_against_stale(stale);
    exercise_open_row_drop_and_repeated_unwind();
    exercise_tree_list_isolation_and_uaf_regressions();

    std::thread::spawn(|| {
        let mut s = SelectionSet::new();
        s.set(42, true);
        drop(s);
    })
    .join()
    .unwrap();

    drop(live_layout);
    app.end_frame();

    let after_drop = capture_unwound_guards(&mut app, "after_drop");
    assert_expired_guards_safe_after_app_drop(app, after_drop);
}
