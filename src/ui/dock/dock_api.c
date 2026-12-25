// Dock API: hand-written bodies for the public fl_dock_* prototypes api_gen emits into flowi/ui/dock.h. They forward
// to the internal docking API on the active window's workspace. dock_workspace_current() never returns nullptr.

#include "dock_shared.h"
#include "dock_workspace.h"

#include <flowi/ui/dock.h> // generated fl_dock_* prototypes; the bodies below must match them

void fl_dock_workspace_begin(void) {
    dock_workspace_begin(dock_workspace_current());
}

void fl_dock_workspace_end(void) {
    dock_workspace_end(dock_workspace_current());
}

void fl_dock_workspace_emit(void) {
    dock_workspace_emit(dock_workspace_current());
}

bool fl_dock_panel(uint64_t id, FlString title) {
    return dock_panel_scope_begin(id, title);
}

void fl_dock_panel_end(void) {
    dock_panel_scope_end();
}

void fl_dock_add_panel(uint64_t panel) {
    FlDockTree* tree = dock_workspace_current()->tree;
    FlDockRequest req = { .kind = FlDockRequest_Tab, .panel = panel, .target_node = tree->root->id };
    dock_tree_apply(tree, &req);
}

void fl_dock_dock_outer(uint64_t panel, FlDockSide side) {
    FlDockTree* tree = dock_workspace_current()->tree;
    FlDockRequest req = { .kind = FlDockRequest_Outer, .panel = panel, .side = side };
    dock_tree_apply(tree, &req);
}

void fl_dock_dock_outer_share(uint64_t panel, FlDockSide side, float share) {
    FlDockTree* tree = dock_workspace_current()->tree;
    FlDockRequest req = { .kind = FlDockRequest_Outer, .panel = panel, .side = side, .ratio = share };
    dock_tree_apply(tree, &req);
}

static bool apply_on_panel_leaf(uint64_t target_panel, FlDockRequest req) {
    FlDockTree* tree = dock_workspace_current()->tree;
    FlDockNode* target = dock_tree_find_leaf_with_panel(tree, target_panel);
    if (target == nullptr) {
        return false;
    }
    req.target_node = target->id;
    return dock_tree_apply(tree, &req);
}

bool fl_dock_split_panel(uint64_t panel, uint64_t target_panel, FlDockSide side, float share) {
    return apply_on_panel_leaf(
        target_panel, (FlDockRequest) { .kind = FlDockRequest_Split, .panel = panel, .side = side, .ratio = share });
}

bool fl_dock_tab_panel(uint64_t panel, uint64_t target_panel) {
    return apply_on_panel_leaf(target_panel, (FlDockRequest) { .kind = FlDockRequest_Tab, .panel = panel });
}

bool fl_dock_close_panel(uint64_t panel) {
    FlDockTree* tree = dock_workspace_current()->tree;
    FlDockRequest req = { .kind = FlDockRequest_Close, .panel = panel };
    return dock_tree_apply(tree, &req);
}

void fl_dock_promote_panel(uint64_t panel) {
    dock_promote_panel(panel); // resolves the current workspace itself
}

bool fl_dock_panel_should_emit(uint64_t id) {
    return dock_workspace_panel_should_emit(dock_workspace_current(), id);
}

void fl_dock_set_panel_visible(uint64_t id, bool visible) {
    dock_workspace_set_panel_visible(dock_workspace_current(), id, visible);
}

bool fl_dock_panel_visible(uint64_t id) {
    return dock_workspace_panel_visible(dock_workspace_current(), id);
}

uint32_t fl_dock_panel_leaf(uint64_t id) {
    return dock_workspace_panel_leaf(dock_workspace_current(), id);
}

bool fl_dock_is_dragging(void) {
    return dock_drag_active(&dock_workspace_current()->drag);
}

bool fl_dock_panel_reserved(uint64_t id) {
    return dock_workspace_panel_reserved(dock_workspace_current(), id);
}

void fl_dock_set_panel_family(uint64_t id, uint32_t family) {
    dock_workspace_set_panel_family(dock_workspace_current(), id, family);
}

uint32_t fl_dock_panel_family(uint64_t id) {
    return dock_workspace_panel_family(dock_workspace_current(), id);
}

void fl_dock_set_family_filter(uint32_t family) {
    dock_workspace_current()->family_filter = family;
}

uint32_t fl_dock_family_filter(void) {
    return dock_workspace_current()->family_filter;
}

uint64_t fl_dock_active_panel(void) {
    return dock_workspace_current()->active_panel;
}

void fl_dock_set_active_panel(uint64_t id) {
    dock_workspace_set_active_panel(dock_workspace_current(), id);
}

FlVec2 fl_dock_panel_size(uint64_t id) {
    return dock_workspace_panel_size(dock_workspace_current(), id);
}
