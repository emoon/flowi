#include "layout.h"
#include <core/assert.h>
#include <core/log.h>
#include "external/clay/clay.h"
#include "painter.h"
#include "pixel_snap.h"
#include "ui_popup.h"
#include "ui_private.h"
#include "wheel_scope.h"
#include <ui/list/list_uniform.h>
#include <ui/list/ui_list.h>
#include "ui_tree.h"
#include <stddef.h>
#include <stdint.h>
#include <string.h>

// Painting-scope bracketing. Every layout element open/close pushes/pops a painter scope in lockstep, capturing
// the just-opened element's CUSTOM customData slot so painter calls inside the scope attach there. The
// direct-Clay element opens elsewhere (popups, submenus, the text cursor) neither push nor pop: they are not
// painted into and keep the stack balanced with tracked layout opens, which close via fl_layout_end or
// ui_layout_close_untracked (scroll areas and checkpoint unwinding).

static void ui_paint_scope_push(void) {
    painter_scope_push(g_ui_ctx->painter, Clay_GetOpenElementCustomDataSlot());
}

static void ui_paint_scope_pop(void) {
    painter_scope_pop(g_ui_ctx->painter);
}

static void ui_apply_sizing(Clay_Sizing* out, FlLayoutSizing sizing, float scale_x, float scale_y) {
    if (sizing.width.type == FlLayoutSizingType_Percent) {
        out->width.size.percent = sizing.width.size.percent;
    } else {
        out->width.size.minMax.min = sizing.width.size.min_max.min * scale_x;
        out->width.size.minMax.max = sizing.width.size.min_max.max * scale_x;
    }
    out->width.type = (Clay__SizingType)sizing.width.type;

    if (sizing.height.type == FlLayoutSizingType_Percent) {
        out->height.size.percent = sizing.height.size.percent;
    } else {
        out->height.size.minMax.min = sizing.height.size.min_max.min * scale_y;
        out->height.size.minMax.max = sizing.height.size.min_max.max * scale_y;
    }
    out->height.type = (Clay__SizingType)sizing.height.type;
}

static void ui_open_element_with_id(FlLayoutId id) {
    // Open with the full Clay element id, including its stringId, so Clay's hashmap retains the name.
    Clay_ElementId element_id
        = Clay__HashString((Clay_String) { .chars = id.name.data, .length = (u32)id.name.length }, id.id);
#ifndef NDEBUG
    u32 element_id_value = element_id.id;
    FlUiCtx* ctx = g_ui_ctx;
    ItemState* existing = hashmap_get(&ctx->shared->debug_id_tracker, element_id_value);
    if (existing) {
        log_error("DUPLICATE ID DETECTED: name='%.*s' id=%u (hash=0x%08X)", (int)id.name.length, id.name.data, id.id,
                  element_id_value);
        FL_ASSERT_FATAL(!existing);
    } else {
        // Only presence matters, not the value
        ItemState dummy = { 0 };
        hashmap_insert(&ctx->shared->debug_id_tracker, element_id_value, dummy);
    }
#endif

    Clay__OpenElementWithId(element_id);
}

static void ui_scope_grow(FlUiCtx* ctx) {
    u32 next_cap = ctx->scope_stack_capacity == 0 ? 64u : ctx->scope_stack_capacity * 2u;
    UiScopeEntry* next = arena_alloc_array(ctx->render_frame_allocator, UiScopeEntry, next_cap);
    if (ctx->scope_stack_depth > 0) {
        memcpy(next, ctx->scope_stack, ctx->scope_stack_depth * sizeof(UiScopeEntry));
    }
    ctx->scope_stack = next;
    ctx->scope_stack_capacity = next_cap;
}

static void ui_scope_push_entry(FlUiCtx* ctx, UiScopeEntry entry) {
    if (!ctx->frame_open) {
        return;
    }
    if (ctx->scope_stack_depth == ctx->scope_stack_capacity) {
        ui_scope_grow(ctx);
    }
    entry.seq = ctx->scope_next_seq++;
    ctx->scope_stack[ctx->scope_stack_depth++] = entry;
}

UiScopeFocusSnapshot ui_scope_capture_focus(const FlUiCtx* ctx) {
    return (UiScopeFocusSnapshot) {
        .focused_id = ctx->focused_id,
        .current_popup_scope_id = ctx->current_popup_scope_id,
        .popup_focus_scope_id = ctx->popup_focus_scope_id,
        .saved_focused_id = ctx->saved_focused_id,
        .modal_scope_id = ctx->modal_scope_id,
        .popup_open_frame = ctx->popup_open_frame,
        .rendering_popup = ctx->rendering_popup,
        .popup_needs_initial_focus = ctx->popup_needs_initial_focus,
        .popup_auto_close = ctx->popup_auto_close,
        .popup_focus_scope_emitted = ctx->popup_focus_scope_emitted,
        .popup_stack_count = ctx->popup_stack_count,
        .next_popup_panel_count = ctx->next_popup_panel_count,
        .next_anchored_overlay_count = ctx->next_anchored_overlay_count,
    };
}

void ui_scope_restore_focus(FlUiCtx* ctx, UiScopeFocusSnapshot snap) {
    ctx->current_popup_scope_id = snap.current_popup_scope_id;
    ctx->rendering_popup = snap.rendering_popup;
    if (snap.next_popup_panel_count < ctx->next_popup_panel_count) {
        ctx->next_popup_panel_count = snap.next_popup_panel_count;
    }
    if (snap.next_anchored_overlay_count < ctx->next_anchored_overlay_count) {
        ctx->next_anchored_overlay_count = snap.next_anchored_overlay_count;
    }

    bool armed_focus = ctx->popup_focus_scope_id != 0 && ctx->popup_focus_scope_id != snap.popup_focus_scope_id;
    bool armed_modal = ctx->modal_scope_id != 0 && ctx->modal_scope_id != snap.modal_scope_id;
    if (armed_focus || armed_modal) {
        ctx->focused_id = snap.focused_id;
        ctx->popup_focus_scope_id = snap.popup_focus_scope_id;
        ctx->saved_focused_id = snap.saved_focused_id;
        ctx->modal_scope_id = snap.modal_scope_id;
        ctx->popup_open_frame = snap.popup_open_frame;
        ctx->popup_needs_initial_focus = snap.popup_needs_initial_focus;
        ctx->popup_auto_close = snap.popup_auto_close;
        ctx->popup_focus_scope_emitted = snap.popup_focus_scope_emitted;
    }
}

void ui_scope_push(FlUiCtx* ctx, UiScopeKind kind) {
    ui_scope_push_entry(ctx, (UiScopeEntry) { .kind = (u8)kind });
}

void ui_scope_push_focus(FlUiCtx* ctx, UiScopeKind kind, UiScopeFocusSnapshot snap, bool installed_popup_scope) {
    ui_scope_push_entry(
        ctx, (UiScopeEntry) { .kind = (u8)kind, .installed_popup_scope = installed_popup_scope, .focus = snap });
}

void ui_scope_replace_top_focus(FlUiCtx* ctx, UiScopeKind kind, UiScopeFocusSnapshot snap) {
    if (ctx->scope_stack_depth == 0) {
        return;
    }
    UiScopeEntry* top = &ctx->scope_stack[ctx->scope_stack_depth - 1];
    if (top->kind == (u8)kind) {
        top->focus = snap;
    }
}

static bool ui_scope_checkpoint_target(const FlUiCtx* ctx, FlLayoutCheckpoint checkpoint, u32* out_seq) {
    if (checkpoint == FL_LAYOUT_CHECKPOINT_INVALID) {
        return false;
    }
    u32 tag = (u32)(checkpoint >> 32);
    u32 after_seq = (u32)checkpoint;
    if (tag != ctx->frame_tag || after_seq <= 1u) {
        return false;
    }
    *out_seq = after_seq - 1u;
    return true;
}

static bool ui_scope_find_seq(const FlUiCtx* ctx, u32 target_seq, u32* out_idx) {
    for (u32 i = ctx->scope_stack_depth; i > 0; i--) {
        u32 idx = i - 1;
        u32 seq = ctx->scope_stack[idx].seq;
        if (seq == target_seq) {
            if (out_idx != nullptr) {
                *out_idx = idx;
            }
            return true;
        }
        if (seq < target_seq) {
            return false;
        }
    }
    return false;
}

static bool ui_scope_tracks_popup_scope(UiScopeKind kind) {
    return kind == UiScope_Popup || kind == UiScope_Modal || kind == UiScope_Menubar;
}

static UiScopeEntry* ui_scope_next_render_entry(FlUiCtx* ctx, u32* cursor) {
    while (*cursor < ctx->scope_stack_depth) {
        UiScopeEntry* entry = &ctx->scope_stack[(*cursor)++];
        if (ui_scope_tracks_popup_scope((UiScopeKind)entry->kind)) {
            return entry;
        }
    }
    return nullptr;
}

static void ui_scope_handoff_popup_scope(FlUiCtx* ctx, u32 cursor, u32 restored_scope) {
    for (UiScopeEntry* above; (above = ui_scope_next_render_entry(ctx, &cursor)) != nullptr;) {
        above->focus.current_popup_scope_id = restored_scope;
        if (above->installed_popup_scope) {
            return;
        }
    }
    ctx->current_popup_scope_id = restored_scope;
}

static void ui_scope_handoff_rendering_popup(FlUiCtx* ctx, u32 cursor, bool restored_rendering) {
    for (UiScopeEntry* above; (above = ui_scope_next_render_entry(ctx, &cursor)) != nullptr;) {
        above->focus.rendering_popup = restored_rendering;
        if (above->kind == (u8)UiScope_Popup) {
            return;
        }
    }
    ctx->rendering_popup = restored_rendering;
}

static void ui_scope_release_render_scope(FlUiCtx* ctx, u32 removed_idx, UiScopeEntry entry) {
    if (entry.installed_popup_scope) {
        ui_scope_handoff_popup_scope(ctx, removed_idx, entry.focus.current_popup_scope_id);
    }
    if (entry.kind == (u8)UiScope_Popup) {
        ui_scope_handoff_rendering_popup(ctx, removed_idx, entry.focus.rendering_popup);
    }
}

static bool ui_scope_opens_clay_element(UiScopeKind kind) {
    return kind == UiScope_Layout || kind == UiScope_ScrollArea || kind == UiScope_Popup || kind == UiScope_Submenu;
}

static bool ui_scope_has_clay_above(const FlUiCtx* ctx, u32 idx) {
    for (u32 i = idx + 1; i < ctx->scope_stack_depth; i++) {
        if (ui_scope_opens_clay_element((UiScopeKind)ctx->scope_stack[i].kind)) {
            return true;
        }
    }
    return false;
}

static void ui_scope_remove_at(FlUiCtx* ctx, u32 idx, UiScopeEntry* out) {
    UiScopeEntry removed = ctx->scope_stack[idx];
    if (out != nullptr) {
        *out = removed;
    }
    u32 tail = ctx->scope_stack_depth - idx - 1;
    if (tail > 0) {
        memmove(&ctx->scope_stack[idx], &ctx->scope_stack[idx + 1], tail * sizeof(UiScopeEntry));
    }
    ctx->scope_stack_depth--;
    ui_scope_release_render_scope(ctx, idx, removed);
}

void ui_scope_flush_deferred_popups(FlUiCtx* ctx) {
    for (u32 i = ctx->scope_stack_depth; i > 0; i--) {
        u32 idx = i - 1;
        UiScopeKind kind = (UiScopeKind)ctx->scope_stack[idx].kind;
        if (!ui_scope_opens_clay_element(kind)) {
            continue;
        }
        if (kind != UiScope_Popup) {
            return;
        }
        if (!ctx->scope_stack[idx].pending_close) {
            return;
        }
        ui_scope_remove_at(ctx, idx, nullptr);
        Clay__CloseElement();
    }
}

bool ui_scope_pop(FlUiCtx* ctx, UiScopeKind kind, UiScopeEntry* out) {
    u32 depth = ctx->scope_stack_depth;
    while (depth > 0) {
        depth--;
        if (ctx->scope_stack[depth].kind != (u8)kind) {
            continue;
        }
        if (ctx->scope_stack[depth].pending_close) {
            continue;
        }
        ui_scope_remove_at(ctx, depth, out);
        return true;
    }
    return false;
}

static bool ui_scope_find_live_entry(const FlUiCtx* ctx, UiScopeKind kind, FlLayoutCheckpoint checkpoint,
                                     u32* out_idx) {
    u32 target_seq = 0;
    if (!ui_scope_checkpoint_target(ctx, checkpoint, &target_seq)) {
        return false;
    }
    u32 idx = 0;
    if (!ui_scope_find_seq(ctx, target_seq, &idx)) {
        return false;
    }
    if (ctx->scope_stack[idx].kind != (u8)kind) {
        return false;
    }
    if (ctx->scope_stack[idx].pending_close) {
        return false;
    }
    *out_idx = idx;
    return true;
}

bool ui_scope_pop_seq(FlUiCtx* ctx, UiScopeKind kind, FlLayoutCheckpoint checkpoint) {
    u32 idx = 0;
    if (!ui_scope_find_live_entry(ctx, kind, checkpoint, &idx)) {
        return false;
    }
    ui_scope_remove_at(ctx, idx, nullptr);
    return true;
}

void fl_popup_end_scope(FlLayoutCheckpoint checkpoint) {
    if (!fl_frame_is_open()) {
        return;
    }
    FlUiCtx* ctx = g_ui_ctx;
    u32 idx = 0;
    if (!ui_scope_find_live_entry(ctx, UiScope_Popup, checkpoint, &idx)) {
        return;
    }
    if (ui_scope_has_clay_above(ctx, idx)) {
        ctx->scope_stack[idx].pending_close = true;
        return;
    }
    ui_scope_remove_at(ctx, idx, nullptr);
    Clay__CloseElement();
    ui_scope_flush_deferred_popups(ctx);
}

void ui_layout_open_untracked(FlLayoutId id) {
    ui_open_element_with_id(id);
    ui_paint_scope_push();
}

void ui_layout_close_untracked(void) {
    ui_paint_scope_pop();
    Clay__CloseElement();
}

void fl_layout_start(FlLayoutId id) {
    ui_layout_open_untracked(id);
    ui_scope_push(g_ui_ctx, UiScope_Layout);
}

void fl_layout_start_auto(void) {
    Clay__OpenElement();
    ui_paint_scope_push();
    ui_scope_push(g_ui_ctx, UiScope_Layout);
}

void fl_floating_start(FlLayoutId id) {
    fl_layout_start(id);
}

static void register_anchored_overlay_if_capturing(FlUiCtx* ctx, FlFloatingConfig config) {
    if (config.pointer_capture != FlFloatingPointerCapture_Capture) {
        return;
    }
    ui_anchored_overlay_register(ctx, config.parent_id, Clay_GetOpenElementId());
}

void fl_floating_configure(FlFloatingConfig config) {
    FlUiCtx* ctx = g_ui_ctx;

    Clay_ElementDeclaration decl = { 0 };

    float scale_x = ui_scale_x(ctx);
    float scale_y = ui_scale_y(ctx);
    ui_apply_sizing(&decl.layout.sizing, config.sizing, scale_x, scale_y);

    switch (config.attach_to) {
        case FlFloatingAttachTo_None:
            decl.floating.attachTo = CLAY_ATTACH_TO_NONE;
            break;
        case FlFloatingAttachTo_Parent:
            decl.floating.attachTo = CLAY_ATTACH_TO_PARENT;
            break;
        case FlFloatingAttachTo_Element:
            decl.floating.attachTo = CLAY_ATTACH_TO_ELEMENT_WITH_ID;
            decl.floating.parentId = config.parent_id;
            register_anchored_overlay_if_capturing(ctx, config);
            break;
        case FlFloatingAttachTo_Root:
            decl.floating.attachTo = CLAY_ATTACH_TO_ROOT;
            break;
    }

    decl.floating.pointerCaptureMode = (config.pointer_capture == FlFloatingPointerCapture_Passthrough)
                                           ? CLAY_POINTER_CAPTURE_MODE_PASSTHROUGH
                                           : CLAY_POINTER_CAPTURE_MODE_CAPTURE;
    decl.floating.clipTo
        = (config.clip_to == FlFloatingClipTo_AttachedParent) ? CLAY_CLIP_TO_ATTACHED_PARENT : CLAY_CLIP_TO_NONE;

    decl.floating.zIndex = config.z_index;
    decl.floating.offset.x = config.offset.x * scale_x;
    decl.floating.offset.y = config.offset.y * scale_y;

    // The cast is safe: the enums have the same order.
    decl.floating.attachPoints.element = (Clay_FloatingAttachPointType)config.element_attach;
    decl.floating.attachPoints.parent = (Clay_FloatingAttachPointType)config.parent_attach;

    Clay__ConfigureOpenElement(decl);
}

void fl_layout_end(void) {
    ui_scope_pop(g_ui_ctx, UiScope_Layout, nullptr);
    ui_layout_close_untracked();
    ui_scope_flush_deferred_popups(g_ui_ctx);
}

static void ui_scope_unwind_submenu(FlUiCtx* ctx, UiScopeFocusSnapshot snap) {
    Clay__CloseElement();
    if (snap.next_popup_panel_count < ctx->next_popup_panel_count) {
        ctx->next_popup_panel_count = snap.next_popup_panel_count;
    }
    if (ctx->menu_frame.build_level > 0) {
        ctx->menu_frame.build_level--;
    }
}

static void ui_scope_unwind_theme(FlUiCtx* ctx) {
    if (ctx->theme_override_depth > 0) {
        ctx->theme_override_depth--;
    }
}

static void ui_scope_unwind_overlay(FlUiCtx* ctx, UiScopeEntry entry) {
    switch ((UiScopeKind)entry.kind) {
        case UiScope_Popup:
            if (entry.pending_close) {
                Clay__CloseElement();
                ui_scope_release_render_scope(ctx, ctx->scope_stack_depth, entry);
            } else {
                ui_popup_unwind_top(ctx, entry.focus);
            }
            break;
        case UiScope_Modal:
            ui_scope_restore_focus(ctx, entry.focus);
            break;
        case UiScope_Submenu:
            ui_scope_unwind_submenu(ctx, entry.focus);
            break;
        case UiScope_Menubar:
            ui_scope_restore_focus(ctx, entry.focus);
            ctx->menu_frame.menubar_scope = 0;
            break;
        default:
            break;
    }
}

static void ui_scope_unwind_entry(FlUiCtx* ctx, UiScopeEntry entry) {
    switch ((UiScopeKind)entry.kind) {
        case UiScope_Layout:
            ui_layout_close_untracked();
            break;
        case UiScope_ScrollArea:
            ui_scroll_area_unwind_top(ctx);
            ui_layout_close_untracked();
            break;
        case UiScope_Theme:
            ui_scope_unwind_theme(ctx);
            break;
        case UiScope_Wheel:
            wheel_scope_end_untracked(ctx);
            break;
        case UiScope_DockPanel:
            dock_panel_unwind_top();
            break;
        default:
            ui_scope_unwind_overlay(ctx, entry);
            break;
    }
}

FlLayoutCheckpoint fl_layout_checkpoint(void) {
    if (!fl_frame_is_open()) {
        return FL_LAYOUT_CHECKPOINT_INVALID;
    }
    FlUiCtx* ctx = g_ui_ctx;
    return ((u64)ctx->frame_tag << 32) | (u64)ctx->scope_next_seq;
}

bool fl_layout_scope_is_open(FlLayoutCheckpoint checkpoint) {
    if (!fl_frame_is_open()) {
        return false;
    }
    u32 target_seq = 0;
    if (!ui_scope_checkpoint_target(g_ui_ctx, checkpoint, &target_seq)) {
        return false;
    }
    u32 idx = 0;
    if (!ui_scope_find_seq(g_ui_ctx, target_seq, &idx)) {
        return false;
    }
    return !g_ui_ctx->scope_stack[idx].pending_close;
}

void fl_layout_unwind_to(FlLayoutCheckpoint checkpoint) {
    if (!fl_frame_is_open()) {
        return;
    }
    if (checkpoint == FL_LAYOUT_CHECKPOINT_INVALID) {
        return;
    }
    FlUiCtx* ctx = g_ui_ctx;
    u32 tag = (u32)(checkpoint >> 32);
    if (tag != ctx->frame_tag) {
        return;
    }
    u32 watermark = (u32)checkpoint;
    while (ctx->scope_stack_depth > 0) {
        UiScopeEntry top = ctx->scope_stack[ctx->scope_stack_depth - 1];
        if (top.seq < watermark) {
            break;
        }
        ctx->scope_stack_depth--;
        ui_scope_unwind_entry(ctx, top);
    }
    ui_scope_flush_deferred_popups(ctx);
    list_uniform_unwind_closed(ctx->list_uniform_ctx);
    ui_list_invalidate_if_unwound(ctx->ui_list_ctx);
}

void ui_layout_begin_frame(FlUiCtx* ctx) {
    list_uniform_begin_update(ctx->list_uniform_ctx);
    ui_list_reset_active_scope(ctx->ui_list_ctx);
    ui_tree_reset_frame_state(ctx->ui_tree_ctx);

    // The stack's memory went with the arena rewind above.
    ctx->popup_stack_count = 0;
    ctx->popup_focus_scope_emitted = false;
    ctx->next_popup_panel_count = 0;
    ctx->next_anchored_overlay_count = 0;
    ctx->wheel_scope_id = 0;
    ctx->scroll_area_stack_depth = 0;
    ctx->scroll_area_overflow = 0;
    ctx->scope_stack = nullptr;
    ctx->scope_stack_depth = 0;
    ctx->scope_stack_capacity = 0;
    ctx->scope_next_seq = 1;
}

void ui_layout_end_frame(FlUiCtx* ctx) {
    ui_list_reset_active_scope(ctx->ui_list_ctx);
    ui_tree_reset_frame_state(ctx->ui_tree_ctx);
}

FlVec2 ui_get_scroll_offset(void) {
    Clay_Vector2 offset = Clay_GetScrollOffset();
    return (FlVec2) { .x = offset.x, .y = offset.y };
}

FlScrollContainerExtent ui_get_scroll_container_extent(u32 element_id) {
    Clay_ScrollContainerData data = Clay_GetScrollContainerData((Clay_ElementId) { .id = element_id });
    if (!data.found) {
        return (FlScrollContainerExtent) { 0 };
    }
    return (FlScrollContainerExtent) {
        .viewport_size = { data.scrollContainerDimensions.width, data.scrollContainerDimensions.height },
        .content_extent = { data.contentDimensions.width, data.contentDimensions.height },
        .found = true,
    };
}

bool ui_get_element_layout_rect(u32 element_id, FlRect* out) {
    Clay_ElementData data = Clay_GetElementData((Clay_ElementId) { .id = element_id });
    if (!data.found) {
        return false;
    }
    *out = (FlRect) { data.boundingBox.x, data.boundingBox.y, data.boundingBox.width, data.boundingBox.height };
    return true;
}

static bool ui_border_has_width(const FlBorderWidthConfig* width) {
    const bool sides = width->left > 0 || width->right > 0 || width->top > 0 || width->bottom > 0;
    return sides || width->between_children > 0;
}

static void ui_apply_border(Clay_BorderElementConfig* out, const FlLayoutBorder* border, float scale_x, float scale_y,
                            FlLayoutDirection direction) {
    if (!ui_border_has_width(&border->width)) {
        return;
    }
    const float between_scale = (direction == LayoutDirection_LeftToRight) ? scale_x : scale_y;
    out->color = (Clay_Color) { border->color.r, border->color.g, border->color.b, border->color.a };
    out->width.left = ui_scale_and_snap_u16(border->width.left, scale_x);
    out->width.right = ui_scale_and_snap_u16(border->width.right, scale_x);
    out->width.top = ui_scale_and_snap_u16(border->width.top, scale_y);
    out->width.bottom = ui_scale_and_snap_u16(border->width.bottom, scale_y);
    out->width.betweenChildren = ui_scale_and_snap_u16(border->width.between_children, between_scale);
    // Dash lengths scale but do not snap.
    out->dashLen = border->stroke.dash_len * scale_y;
    out->gapLen = border->stroke.gap_len * scale_y;
}

static void ui_apply_clip(Clay_ClipElementConfig* out, const FlLayoutClip* clip, float scale_x, float scale_y) {
    out->horizontal = clip->horizontal;
    out->vertical = clip->vertical;

    // The caller sets manual_scroll when it owns scroll_pos; an offset of exactly zero is then still honored as
    // a manual offset.
    if (clip->manual_scroll) {
        out->childOffset.x = clip->scroll_pos.x * scale_x;
        out->childOffset.y = clip->scroll_pos.y * scale_y;
    } else if (clip->horizontal || clip->vertical) {
        // Clay-managed scrolling: the scroll position from the previous frame.
        Clay_Vector2 scroll_offset = Clay_GetScrollOffset();
        out->childOffset.x = scroll_offset.x;
        out->childOffset.y = scroll_offset.y;
    } else {
        out->childOffset.x = 0.0f;
        out->childOffset.y = 0.0f;
    }
}

void fl_layout_configure(FlLayoutConfig config) {
    float scale_x = ui_scale_x(g_ui_ctx);
    float scale_y = ui_scale_y(g_ui_ctx);
    float gap_scale = (config.direction == LayoutDirection_LeftToRight) ? scale_x : scale_y;
    float radius_scale = scale_x < scale_y ? scale_x : scale_y;

    Clay_ElementDeclaration temp = { 0 };

    ui_apply_sizing(&temp.layout.sizing, config.sizing, scale_x, scale_y);

    temp.layout.padding.left = ui_scale_and_snap_u16(config.padding.left, scale_x);
    temp.layout.padding.right = ui_scale_and_snap_u16(config.padding.right, scale_x);
    temp.layout.padding.top = ui_scale_and_snap_u16(config.padding.top, scale_y);
    temp.layout.padding.bottom = ui_scale_and_snap_u16(config.padding.bottom, scale_y);

    temp.layout.childGap = ui_scale_and_snap_u16(config.child_gap, gap_scale);

    temp.cornerRadius.topLeft = config.radius.tl * radius_scale;
    temp.cornerRadius.topRight = config.radius.tr * radius_scale;
    temp.cornerRadius.bottomLeft = config.radius.bl * radius_scale;
    temp.cornerRadius.bottomRight = config.radius.br * radius_scale;

    temp.layout.childAlignment = *(Clay_ChildAlignment*)&config.child_alignment;
    temp.layout.layoutDirection = (Clay_LayoutDirection)config.direction;
    temp.backgroundColor = (Clay_Color) { config.color.r, config.color.g, config.color.b, config.color.a };

    ui_apply_border(&temp.border, &config.border, scale_x, scale_y, config.direction);

    ui_apply_clip(&temp.clip, &config.clip, scale_x, scale_y);

    // Placed child (flowi divergence): when enabled, the engine positions this child at an explicit
    // content-space offset (scrolling and clipping with its parent) instead of by flex flow. The offset is
    // logical/reference pixels, so it scales like every other coordinate.
    temp.placed.enabled = config.placed.enabled;
    temp.placed.offset.x = config.placed.offset.x * scale_x;
    temp.placed.offset.y = config.placed.offset.y * scale_y;

    Clay__ConfigureOpenElement(temp);
}

// Static asserts pinning the Layout types to the Clay types they mirror.

_Static_assert(sizeof(FlLayoutDirection) == sizeof(Clay_LayoutDirection),
               "FlLayoutDirection size must match Clay_LayoutDirection");
_Static_assert(sizeof(FlLayoutAlignmentX) == sizeof(Clay_LayoutAlignmentX),
               "FlLayoutAlignmentX size must match Clay_LayoutAlignmentX");
_Static_assert(sizeof(FlLayoutAlignmentY) == sizeof(Clay_LayoutAlignmentY),
               "FlLayoutAlignmentY size must match Clay_LayoutAlignmentY");
_Static_assert(sizeof(FlLayoutSizingType) == sizeof(Clay__SizingType),
               "FlLayoutSizingType size must match Clay__SizingType");

_Static_assert((int)LayoutDirection_LeftToRight == (int)CLAY_LEFT_TO_RIGHT,
               "LayoutDirection_LeftToRight must match CLAY_LEFT_TO_RIGHT");
_Static_assert((int)LayoutDirection_TopToBottom == (int)CLAY_TOP_TO_BOTTOM,
               "LayoutDirection_TopToBottom must match CLAY_TOP_TO_BOTTOM");

_Static_assert((int)LayoutAlignmentX_Left == (int)CLAY_ALIGN_X_LEFT,
               "LayoutAlignmentX_Left must match CLAY_ALIGN_X_LEFT");
_Static_assert((int)LayoutAlignmentX_Right == (int)CLAY_ALIGN_X_RIGHT,
               "LayoutAlignmentX_Right must match CLAY_ALIGN_X_RIGHT");
_Static_assert((int)LayoutAlignmentX_Center == (int)CLAY_ALIGN_X_CENTER,
               "LayoutAlignmentX_Center must match CLAY_ALIGN_X_CENTER");

_Static_assert((int)LayoutAlignmentY_Top == (int)CLAY_ALIGN_Y_TOP, "LayoutAlignmentY_Top must match CLAY_ALIGN_Y_TOP");
_Static_assert((int)LayoutAlignmentY_Bottom == (int)CLAY_ALIGN_Y_BOTTOM,
               "LayoutAlignmentY_Bottom must match CLAY_ALIGN_Y_BOTTOM");
_Static_assert((int)LayoutAlignmentY_Center == (int)CLAY_ALIGN_Y_CENTER,
               "LayoutAlignmentY_Center must match CLAY_ALIGN_Y_CENTER");

_Static_assert((int)LayoutSizingType_Fit == (int)CLAY__SIZING_TYPE_FIT,
               "LayoutSizingType_Fit must match CLAY__SIZING_TYPE_FIT");
_Static_assert((int)LayoutSizingType_Grow == (int)CLAY__SIZING_TYPE_GROW,
               "LayoutSizingType_Grow must match CLAY__SIZING_TYPE_GROW");
_Static_assert((int)LayoutSizingType_Percent == (int)CLAY__SIZING_TYPE_PERCENT,
               "LayoutSizingType_Percent must match CLAY__SIZING_TYPE_PERCENT");
_Static_assert((int)LayoutSizingType_Fixed == (int)CLAY__SIZING_TYPE_FIXED,
               "LayoutSizingType_Fixed must match CLAY__SIZING_TYPE_FIXED");

_Static_assert(sizeof(FlLayoutChildAlignment) == sizeof(Clay_ChildAlignment),
               "FlLayoutChildAlignment size must match Clay_ChildAlignment");
_Static_assert(sizeof(FlLayoutSizingMinMax) == sizeof(Clay_SizingMinMax),
               "FlLayoutSizingMinMax size must match Clay_SizingMinMax");
_Static_assert(sizeof(FlLayoutSizingAxis) == sizeof(Clay_SizingAxis),
               "FlLayoutSizingAxis size must match Clay_SizingAxis");
_Static_assert(sizeof(FlLayoutSizing) == sizeof(Clay_Sizing), "FlLayoutSizing size must match Clay_Sizing");
_Static_assert(sizeof(FlLayoutPadding) == sizeof(Clay_Padding), "FlLayoutPadding size must match Clay_Padding");
_Static_assert(sizeof(FlCornerRadius) == sizeof(Clay_CornerRadius), "FlCornerRadius size must match Clay_CornerRadius");

// LayoutBorder has a different structure than Clay_BorderWidth, so only the basic members are verified.
_Static_assert(sizeof(uint16_t) == sizeof(((Clay_BorderWidth*)0)->left), "Border left member type must match");
_Static_assert(sizeof(uint16_t) == sizeof(((Clay_BorderWidth*)0)->right), "Border right member type must match");
_Static_assert(sizeof(uint16_t) == sizeof(((Clay_BorderWidth*)0)->top), "Border top member type must match");
_Static_assert(sizeof(uint16_t) == sizeof(((Clay_BorderWidth*)0)->bottom), "Border bottom member type must match");

_Static_assert(offsetof(FlLayoutChildAlignment, x) == offsetof(Clay_ChildAlignment, x),
               "FlLayoutChildAlignment.x offset must match Clay_ChildAlignment.x");
_Static_assert(offsetof(FlLayoutChildAlignment, y) == offsetof(Clay_ChildAlignment, y),
               "FlLayoutChildAlignment.y offset must match Clay_ChildAlignment.y");

_Static_assert(offsetof(FlLayoutSizingMinMax, min) == offsetof(Clay_SizingMinMax, min),
               "FlLayoutSizingMinMax.min offset must match Clay_SizingMinMax.min");
_Static_assert(offsetof(FlLayoutSizingMinMax, max) == offsetof(Clay_SizingMinMax, max),
               "FlLayoutSizingMinMax.max offset must match Clay_SizingMinMax.max");

_Static_assert(offsetof(FlLayoutSizingAxis, size) == offsetof(Clay_SizingAxis, size),
               "FlLayoutSizingAxis.size offset must match Clay_SizingAxis.size");
_Static_assert(offsetof(FlLayoutSizingAxis, type) == offsetof(Clay_SizingAxis, type),
               "FlLayoutSizingAxis.type offset must match Clay_SizingAxis.type");

_Static_assert(offsetof(FlLayoutSizing, width) == offsetof(Clay_Sizing, width),
               "FlLayoutSizing.width offset must match Clay_Sizing.width");
_Static_assert(offsetof(FlLayoutSizing, height) == offsetof(Clay_Sizing, height),
               "FlLayoutSizing.height offset must match Clay_Sizing.height");

_Static_assert(offsetof(FlLayoutPadding, left) == offsetof(Clay_Padding, left),
               "FlLayoutPadding.left offset must match Clay_Padding.left");
_Static_assert(offsetof(FlLayoutPadding, right) == offsetof(Clay_Padding, right),
               "FlLayoutPadding.right offset must match Clay_Padding.right");
_Static_assert(offsetof(FlLayoutPadding, top) == offsetof(Clay_Padding, top),
               "FlLayoutPadding.top offset must match Clay_Padding.top");
_Static_assert(offsetof(FlLayoutPadding, bottom) == offsetof(Clay_Padding, bottom),
               "FlLayoutPadding.bottom offset must match Clay_Padding.bottom");

// FlCornerRadius member offsets pin the generated type onto Clay's spelling so the
// pun (tl/tr/bl/br onto topLeft/topRight/bottomLeft/bottomRight) stays valid.
_Static_assert(offsetof(FlCornerRadius, tl) == offsetof(Clay_CornerRadius, topLeft),
               "FlCornerRadius.tl offset must match Clay_CornerRadius.topLeft");
_Static_assert(offsetof(FlCornerRadius, tr) == offsetof(Clay_CornerRadius, topRight),
               "FlCornerRadius.tr offset must match Clay_CornerRadius.topRight");
_Static_assert(offsetof(FlCornerRadius, bl) == offsetof(Clay_CornerRadius, bottomLeft),
               "FlCornerRadius.bl offset must match Clay_CornerRadius.bottomLeft");
_Static_assert(offsetof(FlCornerRadius, br) == offsetof(Clay_CornerRadius, bottomRight),
               "FlCornerRadius.br offset must match Clay_CornerRadius.bottomRight");
