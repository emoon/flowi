//! Tree views ([`Tree`]) over rows the app owns, and the value types they exchange ([`TreeConfig`],
//! [`TreeResult`], [`TreeToggle`]).

use std::marker::PhantomData;

use crate::sys;

use crate::frame_thread::{open_frame_guard, ScopeGuard};
use crate::list::{
    assert_no_active_list_scope, clear_active_list_scope, frame_copy, frame_labels,
    record_active_list_scope, set_handle,
};
use crate::{
    LayoutId, ListConfig, ListRange, ListResult, SelectionSet, Tree, TreeExpanded, TreeRow,
};

fn tree_end_on_drop(guard_cp: sys::LayoutCheckpoint) {
    let _frame = open_frame_guard("Tree::end");
    clear_active_list_scope();
    // SAFETY: `ScopeGuard` confirmed the opening frame is still active and this tree's scope is
    // still open on C's `scope_stack`. Unwinding to `guard_cp` closes any unclosed row or child
    // scopes (and retires any nested `ListUniform` frames opened inside them) before finalizing.
    unsafe {
        sys::fl_layout_unwind_to(guard_cp);
        let _ = sys::fl_tree_end();
    }
}

/// RAII scope guard returned by [`Tree::begin`] and [`Tree::begin_virtual`]. Borrows the optional
/// [`SelectionSet`] until [`TreeScope::end`] / [`Tree::end`] consumes it or the scope drops,
/// preventing the set from being dropped while C holds its pointer.
#[must_use = "the tree closes when this scope drops; call `end()` or `Tree::end(scope)` to read the result"]
pub struct TreeScope<'a> {
    range: ListRange,
    guard: ScopeGuard,
    _selection: PhantomData<Option<&'a mut SelectionSet>>,
}

impl TreeScope<'_> {
    /// The visible index window `[start, end)` to emit this frame.
    #[inline]
    pub fn range(&self) -> ListRange {
        self.range
    }

    /// Ends the tree and returns the result for this frame.
    ///
    /// Returns an empty [`TreeResult`] if the scope is stale (its opening frame already ended or
    /// unwound).
    pub fn end(mut self) -> TreeResult {
        let guard_cp = self.guard.checkpoint();
        if !self.guard.disarm() {
            return TreeResult::empty();
        }
        let _frame = open_frame_guard("Tree::end");
        clear_active_list_scope();
        // SAFETY: `guard.disarm()` verified the opening frame is still active and this tree's
        // scope is still open on C's `scope_stack`; `_frame` holds the frame lock. Unwinding to
        // `guard_cp` closes any unclosed row scopes (and retires nested `ListUniform` frames)
        // before finalizing, and `from_sys` copies all frame-arena slices out before returning.
        unsafe {
            sys::fl_layout_unwind_to(guard_cp);
            TreeResult::from_sys(sys::fl_tree_end())
        }
    }
}

impl Drop for TreeScope<'_> {
    fn drop(&mut self) {
        // Explicit `Drop` enforces dropck on `'a`; `self.guard` runs C teardown in field drop glue.
    }
}

impl Tree {
    /// Starts a tree and returns a [`TreeScope`] carrying the range of rows to draw.
    ///
    /// `rows` holds every visible row, top to bottom. Each id must be unique and not 0. Selection goes into
    /// `set`, which stays borrowed by the returned [`TreeScope`] until [`Tree::end`] or drop. With `None`,
    /// read the changes from [`List::requests`](crate::List::requests) on [`TreeResult::list`] and draw your
    /// own highlight.
    ///
    /// # Panics
    ///
    /// Panics if `rows` holds more than `u32::MAX` rows, if another `List` or `Tree` scope is
    /// already open, or unless an active UI frame is open on the calling thread.
    pub fn begin<'id, 'sel>(
        id: impl Into<LayoutId<'id>>,
        rows: &[TreeRow],
        set: Option<&'sel mut SelectionSet>,
        config: TreeConfig<'_>,
    ) -> TreeScope<'sel> {
        let count = u32::try_from(rows.len()).expect("a Tree holds at most u32::MAX rows");
        let id: LayoutId<'_> = id.into();
        let _frame = open_frame_guard("Tree::begin");
        assert_no_active_list_scope("Tree::begin");
        let labels = if config.list.labels.len() == rows.len() {
            frame_labels(config.list.labels)
        } else {
            std::ptr::null()
        };
        // SAFETY: frame_copy copies rows into the frame arena, which outlives the Tree's begin..end
        // scope, so the pointer the Tree keeps until Tree::end never reaches the caller's slice.
        // The set pointer is null or the handle of the &'sel mut SelectionSet borrowed by
        // TreeScope<'sel> (whose Drop impl enforces the borrow on both explicit end and implicit
        // drop, while C also clears self->set on list_end, layout unwind, frame end, and
        // fl_selection_set_destroy). config.to_sys carries only frame-arena pointers, and _frame
        // verifies an open frame on the owning thread.
        let range = unsafe {
            sys::fl_tree_begin(
                id.into_sys(),
                frame_copy(rows),
                count,
                set_handle(set),
                config.to_sys(labels),
            )
        };
        let guard = ScopeGuard::arm(tree_end_on_drop);
        record_active_list_scope(&guard);
        TreeScope {
            range,
            guard,
            _selection: PhantomData,
        }
    }

    /// Starts a tree that can hold millions of rows, and returns a [`TreeScope`] carrying the range of rows
    /// to draw.
    ///
    /// `root_count` is the number of top-level rows and `expanded` holds the expanded nodes in the order they
    /// appear on screen. For each row in the range, call [`Tree::row_at`] to find out which child it is, then
    /// [`Tree::item_begin_virtual`] and [`Tree::item_end`].
    ///
    /// Rows have no ids of their own. The id of a row is its row number plus one, in `set` and in the result.
    /// `set` stays borrowed by the returned [`TreeScope`] until [`Tree::end`] or drop. Type-ahead is off and
    /// [`ListConfig::labels`] is not read.
    ///
    /// Right can ask you to expand a row that has no children. Ignore that toggle.
    ///
    /// # Panics
    ///
    /// Panics if `expanded` holds more than `u32::MAX` nodes, if another `List` or `Tree` scope is
    /// already open, or unless an active UI frame is open on the calling thread.
    pub fn begin_virtual<'id, 'sel>(
        id: impl Into<LayoutId<'id>>,
        root_count: u32,
        expanded: &[TreeExpanded],
        set: Option<&'sel mut SelectionSet>,
        config: TreeConfig<'_>,
    ) -> TreeScope<'sel> {
        let count =
            u32::try_from(expanded.len()).expect("a Tree holds at most u32::MAX expanded nodes");
        let id: LayoutId<'_> = id.into();
        let _frame = open_frame_guard("Tree::begin_virtual");
        assert_no_active_list_scope("Tree::begin_virtual");
        // SAFETY: frame_copy copies expanded into the frame arena, which outlives the Tree's begin..end
        // scope and Tree::row_at calls later in the frame. The set pointer is null or the handle of the
        // &'sel mut SelectionSet borrowed by TreeScope<'sel> (whose Drop impl enforces the borrow on
        // both explicit end and implicit drop, while C also clears self->set on list_end, layout
        // unwind, frame end, and fl_selection_set_destroy). The config carries no label pointer, and
        // _frame verifies an open frame on the owning thread.
        let range = unsafe {
            sys::fl_tree_begin_virtual(
                id.into_sys(),
                root_count,
                frame_copy(expanded),
                count,
                set_handle(set),
                config.to_sys(std::ptr::null()),
            )
        };
        let guard = ScopeGuard::arm(tree_end_on_drop);
        record_active_list_scope(&guard);
        TreeScope {
            range,
            guard,
            _selection: PhantomData,
        }
    }

    /// Ends the tree opened by [`Tree::begin`] or [`Tree::begin_virtual`] and returns the result for this
    /// frame.
    #[inline]
    pub fn end(scope: TreeScope<'_>) -> TreeResult {
        scope.end()
    }
}

/// Options for [`Tree::begin`] and [`Tree::begin_virtual`].
///
/// [`Default`] uses the Tree's own row height, gap and indent.
#[derive(Copy, Clone, Debug, Default)]
pub struct TreeConfig<'a> {
    /// The row height, gap, scrollbar and type-ahead labels, as for a List.
    ///
    /// Type-ahead needs one label for each row passed to [`Tree::begin`]. With any other number of labels it
    /// is off.
    pub list: ListConfig<'a>,
    /// The indent of each nesting level, in logical pixels (0 uses 16). The arrow is this wide too.
    pub indent: f32,
}

impl TreeConfig<'_> {
    fn to_sys(self, labels: *const sys::RawStr) -> sys::TreeConfig {
        sys::TreeConfig {
            list: self.list.to_sys(labels),
            indent: self.indent,
        }
    }
}

/// A request to expand or collapse a row, from [`TreeResult::toggle`].
///
/// The Tree does not remember which rows are expanded. Change your own data and pass the new rows next frame.
#[derive(Copy, Clone, Debug, PartialEq, Eq)]
pub struct TreeToggle {
    /// The id of the row.
    pub id: u64,
    /// The row number of that row this frame.
    pub row: u32,
    /// Whether the row should expand (true) or collapse (false).
    pub expanded: bool,
}

/// The outcome of a tree for one frame, returned by [`Tree::end`].
#[derive(Clone, Debug, PartialEq)]
pub struct TreeResult {
    list: ListResult,
    toggle: Option<TreeToggle>,
}

impl TreeResult {
    fn empty() -> Self {
        TreeResult {
            list: ListResult::empty(),
            toggle: None,
        }
    }

    fn from_sys(raw: sys::TreeResult) -> Self {
        let toggle = (raw.toggled_id != 0).then_some(TreeToggle {
            id: raw.toggled_id,
            row: raw.toggled_row,
            expanded: raw.toggle_expanded,
        });
        TreeResult {
            list: ListResult::from_sys(raw.list),
            toggle,
        }
    }

    /// The selection, activation and focus, as for a List. Rows cannot be dragged, so there is never a
    /// reorder.
    pub fn list(&self) -> &ListResult {
        &self.list
    }

    /// The row the user asked to expand or collapse, or `None`.
    pub fn toggle(&self) -> Option<TreeToggle> {
        self.toggle
    }
}
