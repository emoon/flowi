#include "ui_popup.h"
#include <core/math.h>
#include <math.h>
#include <string.h>
#include "external/clay/clay.h"
#include "input_actions.h"
#include "menu/ui_menu_core.h"
#include "ui_hit_test.h"
#include "ui_private.h"

// Seed mask mixed into non-focus-stealing popup panel element ids.
#define POPUP_PASSIVE_ID_SALT 0x504f5055u

static bool popup_overflows(float pos, float size, float screen) {
    return size > 0.0f && screen > 0.0f && pos + size > screen;
}

// Slide a popup back so its far edge sits on-screen, never pushing the near edge past 0.
static float popup_clamp_axis(float pos, float size, float screen) {
    if (!popup_overflows(pos, size, screen)) {
        return pos;
    }
    return fmaxf(screen - size, 0.0f);
}

static bool popup_flips_up(float py, float h, float sh) {
    return h > 0.0f && py + h > sh && py - h >= 0.0f;
}

// Point anchoring: position the popup at an absolute screen coordinate (root-attached + offset), with
// off-screen avoidance computed here. Sizing is FIT, so the popup's measured box is only known one frame
// late: the previous frame's box drives flip/clamp. On the very first frame the size is unknown and the
// popup opens downward from the point; it corrects on the next frame.
static Clay_FloatingElementConfig popup_point_floating(const FlUiCtx* ctx, const FlPopupConfig* config,
                                                       Clay_ElementId popup_element_id,
                                                       Clay_PointerCaptureMode capture) {
    Clay_ElementData prev = Clay_GetElementData(popup_element_id);
    float w = prev.found ? prev.boundingBox.width : 0.0f;
    float h = prev.found ? prev.boundingBox.height : 0.0f;
    float scale_x = ui_scale_x(ctx);
    float scale_y = ui_scale_y(ctx);

    float px = popup_clamp_axis((config->point.x + config->offset.x) * scale_x, w, ctx->layout_width);
    float py = (config->point.y + config->offset.y) * scale_y;

    // Vertical flip-on-overflow: if opening downward would overflow the bottom edge and there is room above,
    // anchor the popup's bottom-left to the point so it opens upward instead. Otherwise clamp downward.
    Clay_FloatingAttachPointType elem_y = CLAY_ATTACH_POINT_LEFT_TOP;
    if (popup_flips_up(py, h, ctx->layout_height)) {
        elem_y = CLAY_ATTACH_POINT_LEFT_BOTTOM; // bottom-left of popup sits at the point, so it opens upward
    } else {
        py = popup_clamp_axis(py, h, ctx->layout_height);
    }

    return (Clay_FloatingElementConfig) { .attachTo = CLAY_ATTACH_TO_ROOT,
                                          .attachPoints = { .element = elem_y, .parent = CLAY_ATTACH_POINT_LEFT_TOP },
                                          .offset = { .x = px, .y = py },
                                          .zIndex = config->z_index,
                                          .pointerCaptureMode = capture };
}

static bool popup_anchored_should_flip_up(const FlUiCtx* ctx, u32 anchor_widget_id, Clay_ElementId popup_element_id,
                                          float offset_y) {
    Clay_ElementData prev = Clay_GetElementData(popup_element_id);
    if (!prev.found) {
        return false;
    }
    Clay_ElementData anchor = Clay_GetElementData((Clay_ElementId) { .id = anchor_widget_id });
    if (!anchor.found) {
        return false;
    }
    float h = prev.boundingBox.height;
    float down_y = anchor.boundingBox.y + anchor.boundingBox.height + offset_y;
    float up_y = anchor.boundingBox.y - offset_y - h;
    return popup_overflows(down_y, h, ctx->layout_height) && up_y >= 0.0f;
}

static Clay_FloatingElementConfig popup_anchored_floating(const FlUiCtx* ctx, const FlPopupConfig* config,
                                                          u32 anchor_widget_id, Clay_ElementId popup_element_id,
                                                          Clay_PointerCaptureMode capture) {
    float ox = config->offset.x * ui_scale_x(ctx);
    float oy = config->offset.y * ui_scale_y(ctx);
    Clay_FloatingAttachPointType elem_attach = CLAY_ATTACH_POINT_LEFT_TOP;
    Clay_FloatingAttachPointType parent_attach = CLAY_ATTACH_POINT_LEFT_BOTTOM;

    if (popup_anchored_should_flip_up(ctx, anchor_widget_id, popup_element_id, oy)) {
        elem_attach = CLAY_ATTACH_POINT_LEFT_BOTTOM;
        parent_attach = CLAY_ATTACH_POINT_LEFT_TOP;
        oy = -oy;
    }

    return (Clay_FloatingElementConfig) {
        .attachTo = CLAY_ATTACH_TO_ELEMENT_WITH_ID,
        .parentId = anchor_widget_id,
        .attachPoints = { .element = elem_attach, .parent = parent_attach },
        .offset = { .x = ox, .y = oy },
        .zIndex = config->z_index,
        .pointerCaptureMode = capture,
    };
}

static bool popup_matches_active_scope(const FlUiCtx* ctx, u32 anchor_widget_id) {
    return ctx->popup_focus_scope_id == 0 || anchor_widget_id == ctx->popup_focus_scope_id;
}

static void popup_mark_emitted(FlUiCtx* ctx, u32 popup_id, bool matches_active_scope) {
    if (matches_active_scope && ctx->popup_focus_scope_id == popup_id) {
        ctx->popup_focus_scope_emitted = true;
    }
}

static const UiAnchoredOverlay* find_active_overlay(const FlUiCtx* ctx, u32 anchor_id, u32 element_id) {
    for_count(i, ctx->anchored_overlay_count) {
        const UiAnchoredOverlay* o = &ctx->anchored_overlays[i];
        if (o->anchor_id == anchor_id && o->element_id == element_id) {
            return o;
        }
    }
    return nullptr;
}

static bool overlay_list_try_add(FlUiCtx* ctx, UiAnchoredOverlay entry) {
    if (entry.element_id == 0) {
        return true;
    }
    for_count(i, ctx->next_anchored_overlay_count) {
        UiAnchoredOverlay* slot = &ctx->next_anchored_overlays[i];
        if (slot->anchor_id == entry.anchor_id && slot->element_id == entry.element_id) {
            *slot = entry;
            return true;
        }
    }
    if (ctx->next_anchored_overlay_count >= UI_POPUP_MAX_PANELS) {
        return false;
    }
    ctx->next_anchored_overlays[ctx->next_anchored_overlay_count++] = entry;
    return true;
}

static void overlay_register_entry(FlUiCtx* ctx, UiAnchoredOverlay entry) {
    if (overlay_list_try_add(ctx, entry)) {
        return;
    }
    if (entry.anchor_id == 0 || entry.anchor_id != ctx->focused_id) {
        return;
    }
    for_count(i, UI_POPUP_MAX_PANELS) {
        if (ctx->next_anchored_overlays[i].anchor_id != ctx->focused_id) {
            ctx->next_anchored_overlays[i] = entry;
            return;
        }
    }
}

static u32 resolve_passive_parent_scope(const FlUiCtx* ctx, u32 anchor_widget_id) {
    if (ctx->current_popup_scope_id != 0) {
        return ctx->current_popup_scope_id;
    }
    if (ctx->popup_focus_scope_id == 0 || anchor_widget_id == 0) {
        return 0;
    }
    const ItemState* anchor = hashmap_get(&ctx->shared->item_state, anchor_widget_id);
    return anchor != nullptr ? anchor->popup_scope_id : 0;
}

static void popup_configure_element(const FlUiCtx* ctx, const FlPopupConfig* config, u32 anchor_widget_id,
                                    Clay_ElementId popup_element_id) {
    Clay__OpenElementWithId(popup_element_id);

    Clay_PointerCaptureMode capture
        = config->capture_input ? CLAY_POINTER_CAPTURE_MODE_CAPTURE : CLAY_POINTER_CAPTURE_MODE_PASSTHROUGH;

    Clay_ElementDeclaration decl = { .layout = { .sizing = { .width = { .type = CLAY__SIZING_TYPE_FIT },
                                                             .height = { .type = CLAY__SIZING_TYPE_FIT } } } };

    decl.floating = config->anchor == FlPopupAnchor_Point
                        ? popup_point_floating(ctx, config, popup_element_id, capture)
                        : popup_anchored_floating(ctx, config, anchor_widget_id, popup_element_id, capture);

    Clay__ConfigureOpenElement(decl);
}

static void popup_begin_passive(FlUiCtx* ctx, FlLayoutId anchor_id, u32 anchor_widget_id, const FlPopupConfig* config) {
    UiScopeFocusSnapshot snap = ui_scope_capture_focus(ctx);

    u32 parent_scope = resolve_passive_parent_scope(ctx, anchor_widget_id);
    bool installed_scope = parent_scope != ctx->current_popup_scope_id;
    if (installed_scope) {
        ctx->current_popup_scope_id = parent_scope;
    }

    FlLayoutId popup_layout_id = { .name = anchor_id.name, .id = (i32)(anchor_widget_id ^ POPUP_PASSIVE_ID_SALT) };
    u32 popup_element_id_value = fl_input_hashed_id(popup_layout_id);
    const UiAnchoredOverlay* prev = find_active_overlay(ctx, anchor_widget_id, popup_element_id_value);

    UiAnchoredOverlay entry = {
        .anchor_id = anchor_widget_id,
        .element_id = popup_element_id_value,
        .parent_scope_id = parent_scope,
        .open_frame = prev != nullptr ? prev->open_frame : ctx->frame_counter,
        .capture_input = config->capture_input,
        .auto_close = prev != nullptr ? prev->auto_close : config->auto_close,
    };
    overlay_register_entry(ctx, entry);

    Clay_ElementId popup_element_id = { .id = popup_element_id_value };
    popup_configure_element(ctx, config, anchor_widget_id, popup_element_id);
    ui_scope_push_focus(ctx, UiScope_Popup, snap, installed_scope);
}

void fl_popup_begin(FlLayoutId anchor_id, FlPopupConfig config) {
    FlUiCtx* ctx = g_ui_ctx;

    u32 anchor_widget_id = fl_input_hashed_id(anchor_id);

    if (config.preserve_focus) {
        popup_begin_passive(ctx, anchor_id, anchor_widget_id, &config);
        return;
    }

    // An already-open popup keeps its scope id; a fresh one takes the anchor's.
    u32 popup_id = ctx->popup_focus_scope_id ? ctx->popup_focus_scope_id : anchor_widget_id;
    bool matches_active_scope = popup_matches_active_scope(ctx, anchor_widget_id);

    UiScopeFocusSnapshot snap = ui_scope_capture_focus(ctx);

    ctx->popup_stack_count++;

    ctx->current_popup_scope_id = popup_id;
    ctx->rendering_popup = true;

    // The first popup saves the focus it displaces.
    if (ui_focus_scope_arm(ctx, popup_id, false, config.auto_close)) {
        ctx->popup_open_frame = ctx->frame_counter;
        ctx->popup_needs_initial_focus = true;
    }

    popup_mark_emitted(ctx, popup_id, matches_active_scope);

    FlLayoutId popup_layout_id = { .name = anchor_id.name, .id = (i32)popup_id };
    u32 popup_element_id_value = fl_input_hashed_id(popup_layout_id);
    ui_popup_register_panel(ctx, popup_id, popup_element_id_value);
    Clay_ElementId popup_element_id = { .id = popup_element_id_value };
    popup_configure_element(ctx, &config, anchor_widget_id, popup_element_id);
    ui_scope_push_focus(ctx, UiScope_Popup, snap, true);
}

void ui_popup_unwind_top(FlUiCtx* ctx, UiScopeFocusSnapshot snap) {
    Clay__CloseElement();

    ui_scope_restore_focus(ctx, snap);
    ctx->popup_stack_count = snap.popup_stack_count;
}

void fl_popup_end(void) {
    FlUiCtx* ctx = g_ui_ctx;
    bool found = ui_scope_pop(ctx, UiScope_Popup, nullptr);
    if (ctx->frame_open && !found) {
        return;
    }

    Clay__CloseElement();

    if (!found) {
        ctx->current_popup_scope_id = 0;
        ctx->rendering_popup = false;
    }
    ui_scope_flush_deferred_popups(ctx);
}

bool fl_popup_was_closed(void) {
    return g_ui_ctx->popup_closed_this_frame;
}

FlElementId fl_popup_closed_scope_id(void) {
    return g_ui_ctx->popup_closed_scope_id;
}

FlElementId fl_popup_active_scope_id(void) {
    return g_ui_ctx->popup_focus_scope_id;
}

void fl_popup_close_scope(FlLayoutId anchor_id) {
    FlUiCtx* ctx = g_ui_ctx;
    u32 scope = fl_input_hashed_id(anchor_id);
    if (scope == 0 || ctx->popup_focus_scope_id != scope) {
        return;
    }
    if (ctx->modal_scope_id == scope) {
        return;
    }
    if (menu_owned_by(ctx, scope)) {
        menu_close_internal(ctx);
    } else {
        ui_popup_close_internal(ctx);
    }
}

void ui_popup_register_panel(FlUiCtx* ctx, u32 scope_id, u32 element_id) {
    if (scope_id == 0 || element_id == 0) {
        return;
    }
    for_count(i, ctx->next_popup_panel_count) {
        const UiPopupPanel* p = &ctx->next_popup_panels[i];
        if (p->scope_id == scope_id && p->element_id == element_id) {
            return;
        }
    }
    if (ctx->next_popup_panel_count < UI_POPUP_MAX_PANELS) {
        ctx->next_popup_panels[ctx->next_popup_panel_count++]
            = (UiPopupPanel) { .scope_id = scope_id, .element_id = element_id };
    }
}

void ui_anchored_overlay_register(FlUiCtx* ctx, u32 parent_id, u32 element_id) {
    if (parent_id == 0 || element_id == 0) {
        return;
    }
    UiAnchoredOverlay entry = {
        .anchor_id = parent_id,
        .element_id = element_id,
        .parent_scope_id = ctx->current_popup_scope_id,
        .open_frame = ctx->frame_counter,
        .capture_input = true,
        .auto_close = false,
    };
    overlay_register_entry(ctx, entry);
}

void ui_popup_promote_panels(FlUiCtx* ctx) {
    u32 active_scope = ctx->popup_focus_scope_id;
    u32 count = 0;
    if (active_scope != 0) {
        for_count(i, ctx->next_popup_panel_count) {
            if (ctx->next_popup_panels[i].scope_id == active_scope) {
                ctx->popup_panels[count++] = ctx->next_popup_panels[i];
            }
        }
    }
    ctx->popup_panel_count = count;

    for_count(i, ctx->next_anchored_overlay_count) {
        ctx->anchored_overlays[i] = ctx->next_anchored_overlays[i];
    }
    ctx->anchored_overlay_count = ctx->next_anchored_overlay_count;
    ctx->next_anchored_overlay_count = 0;
}

static bool box_contains_point(Clay_BoundingBox b, Vec2 point) {
    bool in_x = point.x >= b.x && point.x <= b.x + b.width;
    bool in_y = point.y >= b.y && point.y <= b.y + b.height;
    return b.width > 0.0f && b.height > 0.0f && in_x && in_y;
}

static bool point_in_clay_element(u32 element_id, Vec2 point) {
    Clay_ElementData ed = Clay_GetElementData((Clay_ElementId) { .id = element_id });
    return ed.found && box_contains_point(ed.boundingBox, point);
}

static bool item_hit_ready(const FlUiCtx* ctx, const ItemState* item) {
    return item != nullptr && item->hit_pass == ctx->last_hit_test_pass && item->state.found;
}

static bool point_in_element_box(const FlUiCtx* ctx, u32 element_id, Vec2 point) {
    if (element_id == 0) {
        return false;
    }
    const ItemState* item = hashmap_get(&ctx->shared->item_state, element_id);
    if (item_hit_ready(ctx, item)) {
        return ui_item_hit_contains(item, point);
    }
    return point_in_clay_element(element_id, point);
}

static bool popup_panel_in_scope(const FlUiCtx* ctx, u32 scope_id, Vec2 point) {
    for_count(i, ctx->popup_panel_count) {
        const UiPopupPanel* p = &ctx->popup_panels[i];
        if (p->scope_id == scope_id && point_in_clay_element(p->element_id, point)) {
            return true;
        }
    }
    return false;
}

static bool overlay_hits_anchor(const UiAnchoredOverlay* o, u32 parent_id, Vec2 point) {
    return o->capture_input && o->anchor_id == parent_id && point_in_clay_element(o->element_id, point);
}

bool ui_anchored_overlay_click_inside(const FlUiCtx* ctx, u32 parent_id) {
    if (parent_id == 0) {
        return false;
    }
    Vec2 mouse = { ctx->input_state.mouse.x, ctx->input_state.mouse.y };
    for_count(i, ctx->anchored_overlay_count) {
        if (overlay_hits_anchor(&ctx->anchored_overlays[i], parent_id, mouse)) {
            return true;
        }
    }
    return false;
}

static bool hot_item_in_scope(const FlUiCtx* ctx, u32 scope_id, Vec2 point) {
    if (ctx->hot_id == 0) {
        return false;
    }
    const ItemState* hot_item = hashmap_get(&ctx->shared->item_state, ctx->hot_id);
    if (hot_item == nullptr || hot_item->popup_scope_id != scope_id) {
        return false;
    }
    return ui_item_hit_contains(hot_item, point);
}

static bool overlay_belongs_to_scope(const FlUiCtx* ctx, const UiAnchoredOverlay* o, u32 scope_id) {
    if (o->parent_scope_id == scope_id) {
        return true;
    }
    if (o->anchor_id == 0) {
        return false;
    }
    const ItemState* anchor = hashmap_get(&ctx->shared->item_state, o->anchor_id);
    return anchor != nullptr && anchor->popup_scope_id == scope_id;
}

static bool overlay_hits_scope(const FlUiCtx* ctx, const UiAnchoredOverlay* o, u32 scope_id, Vec2 point) {
    return o->capture_input && overlay_belongs_to_scope(ctx, o, scope_id)
           && point_in_clay_element(o->element_id, point);
}

static bool anchored_overlay_in_scope(const FlUiCtx* ctx, u32 scope_id, Vec2 point) {
    for_count(i, ctx->anchored_overlay_count) {
        if (overlay_hits_scope(ctx, &ctx->anchored_overlays[i], scope_id, point)) {
            return true;
        }
    }
    return false;
}

bool ui_popup_click_inside(const FlUiCtx* ctx, u32 scope_id) {
    if (scope_id == 0) {
        return false;
    }
    Vec2 mouse = { ctx->input_state.mouse.x, ctx->input_state.mouse.y };
    if (popup_panel_in_scope(ctx, scope_id, mouse)) {
        return true;
    }
    if (hot_item_in_scope(ctx, scope_id, mouse)) {
        return true;
    }
    return anchored_overlay_in_scope(ctx, scope_id, mouse);
}

static bool overlay_contains_point(const FlUiCtx* ctx, const UiAnchoredOverlay* o, Vec2 point) {
    return point_in_clay_element(o->element_id, point) || point_in_element_box(ctx, o->anchor_id, point);
}

static bool overlay_outside_click(const FlUiCtx* ctx, const UiAnchoredOverlay* o) {
    if (!ctx->mouse_pressed_this_frame || ctx->frame_counter <= o->open_frame) {
        return false;
    }
    Vec2 mouse = { ctx->input_state.mouse.x, ctx->input_state.mouse.y };
    return !overlay_contains_point(ctx, o, mouse);
}

static void overlay_dismiss_at(FlUiCtx* ctx, u32 idx) {
    ctx->popup_closed_scope_id = ctx->anchored_overlays[idx].anchor_id;
    ctx->popup_closed_this_frame = true;
    u32 tail = ctx->anchored_overlay_count - idx - 1;
    if (tail > 0) {
        memmove(&ctx->anchored_overlays[idx], &ctx->anchored_overlays[idx + 1], tail * sizeof(UiAnchoredOverlay));
    }
    ctx->anchored_overlay_count--;
}

static bool overlay_in_active_scope(const FlUiCtx* ctx, const UiAnchoredOverlay* o) {
    return ctx->popup_focus_scope_id == 0 || overlay_belongs_to_scope(ctx, o, ctx->popup_focus_scope_id);
}

static bool ui_popup_check_auto_close_overlays(FlUiCtx* ctx) {
    const bool cancel = ui_action_pressed(ctx, FlAction_Cancel);
    for (u32 i = ctx->anchored_overlay_count; i > 0; i--) {
        const u32 idx = i - 1;
        const UiAnchoredOverlay* o = &ctx->anchored_overlays[idx];
        if (!o->auto_close || !overlay_in_active_scope(ctx, o)) {
            continue;
        }
        if (cancel || overlay_outside_click(ctx, o)) {
            overlay_dismiss_at(ctx, idx);
            return true;
        }
    }
    return false;
}

// Click outside, skipped on the frame the popup opened (the click that opened it shouldn't close it).
static bool popup_outside_click(const FlUiCtx* ctx) {
    return ctx->mouse_pressed_this_frame && ctx->frame_counter > ctx->popup_open_frame
           && !ui_popup_click_inside(ctx, ctx->popup_focus_scope_id);
}

// Auto-close, called from ui_update_begin after ui_input_update captures mouse state.
void ui_popup_check_auto_close(FlUiCtx* ctx) {
    if (ui_popup_check_auto_close_overlays(ctx)) {
        return;
    }
    if (ctx->popup_focus_scope_id == 0 || !ctx->popup_auto_close) {
        return;
    }

    // ESC key, Gamepad B button.
    if (ui_action_pressed(ctx, FlAction_Cancel) || popup_outside_click(ctx)) {
        ui_popup_close_internal(ctx);
    }
}

void ui_popup_close_internal(FlUiCtx* ctx) {
    ctx->popup_closed_scope_id = ctx->popup_focus_scope_id;
    ui_focus_scope_release(ctx);

    ctx->popup_open_frame = 0;
    ctx->rendering_popup = false;
    ctx->popup_closed_this_frame = true;
}

bool ui_focus_scope_arm(FlUiCtx* ctx, u32 scope_id, bool take_over, bool auto_close) {
    bool arm = take_over ? ctx->popup_focus_scope_id != scope_id : ctx->popup_focus_scope_id == 0;
    if (arm) {
        ctx->saved_focused_id = ctx->focused_id;
        ctx->popup_focus_scope_id = scope_id;
        ctx->popup_auto_close = auto_close;
    }
    return arm;
}

void ui_focus_scope_release(FlUiCtx* ctx) {
    ctx->focused_id = ctx->saved_focused_id;
    ctx->popup_focus_scope_id = 0;
    ctx->current_popup_scope_id = 0;
    ctx->popup_auto_close = false;
    ctx->popup_focus_scope_emitted = false;
    ctx->popup_stack_count = 0;
    ctx->popup_panel_count = 0;
    ctx->next_popup_panel_count = 0;
}
