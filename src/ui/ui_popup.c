#include "ui_popup.h"
#include <core/math.h>
#include <math.h>
#include "external/clay/clay.h"
#include "input_actions.h"
#include "menu/ui_menu_core.h"
#include "ui_hit_test.h"
#include "ui_private.h"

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

static Clay_FloatingElementConfig popup_anchored_floating(const FlUiCtx* ctx, const FlPopupConfig* config,
                                                          u32 anchor_widget_id, Clay_PointerCaptureMode capture) {
    return (Clay_FloatingElementConfig) {
        .attachTo = CLAY_ATTACH_TO_ELEMENT_WITH_ID,
        .parentId = anchor_widget_id,
        .attachPoints = { .element = CLAY_ATTACH_POINT_LEFT_TOP, .parent = CLAY_ATTACH_POINT_LEFT_BOTTOM },
        .offset = { .x = config->offset.x * ui_scale_x(ctx), .y = config->offset.y * ui_scale_y(ctx) },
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

void fl_popup_begin(FlLayoutId anchor_id, FlPopupConfig config) {
    FlUiCtx* ctx = g_ui_ctx;

    u32 anchor_widget_id = fl_input_hashed_id(anchor_id);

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

    FlLayoutId popup_layout_id = { .name = anchor_id.name, .id = popup_id };
    u32 popup_element_id_value = fl_input_hashed_id(popup_layout_id);
    ui_popup_register_panel(ctx, popup_id, popup_element_id_value);
    Clay_ElementId popup_element_id = { .id = popup_element_id_value };
    Clay__OpenElementWithId(popup_element_id);

    Clay_PointerCaptureMode capture
        = config.capture_input ? CLAY_POINTER_CAPTURE_MODE_CAPTURE : CLAY_POINTER_CAPTURE_MODE_PASSTHROUGH;

    Clay_ElementDeclaration decl = { .layout = { .sizing = { .width = { .type = CLAY__SIZING_TYPE_FIT },
                                                             .height = { .type = CLAY__SIZING_TYPE_FIT } } } };

    decl.floating = config.anchor == FlPopupAnchor_Point
                        ? popup_point_floating(ctx, &config, popup_element_id, capture)
                        : popup_anchored_floating(ctx, &config, anchor_widget_id, capture);

    Clay__ConfigureOpenElement(decl);
    ui_scope_push_focus(ctx, UiScope_Popup, snap, true);
}

void ui_popup_unwind_top(FlUiCtx* ctx, UiScopeFocusSnapshot snap) {
    Clay__CloseElement();

    ui_scope_restore_focus(ctx, snap);
    if (ctx->popup_stack_count > 0) {
        ctx->popup_stack_count--;
    }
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

static bool panel_list_try_add(UiPopupPanel* panels, u32* count, u32 scope_id, u32 element_id) {
    if (scope_id == 0 || element_id == 0) {
        return true;
    }
    for_count(i, *count) {
        if (panels[i].scope_id == scope_id && panels[i].element_id == element_id) {
            return true;
        }
    }
    if (*count >= UI_POPUP_MAX_PANELS) {
        return false;
    }
    panels[(*count)++] = (UiPopupPanel) { .scope_id = scope_id, .element_id = element_id };
    return true;
}

void ui_popup_register_panel(FlUiCtx* ctx, u32 scope_id, u32 element_id) {
    panel_list_try_add(ctx->next_popup_panels, &ctx->next_popup_panel_count, scope_id, element_id);
}

void ui_anchored_overlay_register(FlUiCtx* ctx, u32 parent_id, u32 element_id) {
    if (panel_list_try_add(ctx->next_anchored_overlays, &ctx->next_anchored_overlay_count, parent_id, element_id)) {
        return;
    }
    if (parent_id != ctx->focused_id) {
        return;
    }
    for_count(i, UI_POPUP_MAX_PANELS) {
        if (ctx->next_anchored_overlays[i].scope_id != ctx->focused_id) {
            ctx->next_anchored_overlays[i] = (UiPopupPanel) { .scope_id = parent_id, .element_id = element_id };
            return;
        }
    }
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

static bool point_in_panel_list(const UiPopupPanel* panels, u32 count, u32 scope_id, Vec2 point) {
    for_count(i, count) {
        const UiPopupPanel* p = &panels[i];
        if (p->scope_id != scope_id) {
            continue;
        }
        Clay_ElementData ed = Clay_GetElementData((Clay_ElementId) { .id = p->element_id });
        if (ed.found && box_contains_point(ed.boundingBox, point)) {
            return true;
        }
    }
    return false;
}

bool ui_anchored_overlay_click_inside(const FlUiCtx* ctx, u32 parent_id) {
    if (parent_id == 0) {
        return false;
    }
    Vec2 mouse = { ctx->input_state.mouse.x, ctx->input_state.mouse.y };
    return point_in_panel_list(ctx->anchored_overlays, ctx->anchored_overlay_count, parent_id, mouse);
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

static bool anchored_overlay_in_scope(const FlUiCtx* ctx, u32 scope_id, Vec2 point) {
    if (ctx->focused_id == 0) {
        return false;
    }
    const ItemState* focused = hashmap_get(&ctx->shared->item_state, ctx->focused_id);
    if (focused == nullptr || focused->popup_scope_id != scope_id) {
        return false;
    }
    return point_in_panel_list(ctx->anchored_overlays, ctx->anchored_overlay_count, ctx->focused_id, point);
}

bool ui_popup_click_inside(const FlUiCtx* ctx, u32 scope_id) {
    if (scope_id == 0) {
        return false;
    }
    Vec2 mouse = { ctx->input_state.mouse.x, ctx->input_state.mouse.y };
    if (point_in_panel_list(ctx->popup_panels, ctx->popup_panel_count, scope_id, mouse)) {
        return true;
    }
    if (hot_item_in_scope(ctx, scope_id, mouse)) {
        return true;
    }
    return anchored_overlay_in_scope(ctx, scope_id, mouse);
}

// Click outside, skipped on the frame the popup opened (the click that opened it shouldn't close it).
static bool popup_outside_click(const FlUiCtx* ctx) {
    return ctx->mouse_pressed_this_frame && ctx->frame_counter > ctx->popup_open_frame
           && !ui_popup_click_inside(ctx, ctx->popup_focus_scope_id);
}

// Auto-close, called from ui_update_begin after ui_input_update captures mouse state.
void ui_popup_check_auto_close(FlUiCtx* ctx) {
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
