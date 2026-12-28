#pragma once

#include <core/types.h>
#include <ui/ui_types.h>
#include <flowi/core/platform.h>
#include <flowi/ui/layout.h> // @generated FlLayoutId (api_gen)
#include <flowi/ui/popup.h>  // @generated FlPopupConfig / FlMessageBoxConfig / FlDialogResult / fl_popup_* (api_gen)

typedef struct FlUiCtx FlUiCtx;

// The rest is used only by the UI system.

// Check for auto-close triggers (ESC, B button)
void ui_popup_check_auto_close(FlUiCtx* ctx);

// Close the active popup (restores focus, clears scope)
void ui_popup_close_internal(FlUiCtx* ctx);

// Register a floating panel's Clay element id for `scope_id`'s next-frame click-inside hit test.
void ui_popup_register_panel(FlUiCtx* ctx, u32 scope_id, u32 element_id);

// Promote this frame's registered popup panels for the active focus scope so next frame's click checks test them.
void ui_popup_promote_panels(FlUiCtx* ctx);

// True when the current pointer position lies inside `scope_id` (either over one of its previous-frame panels or over
// an interactive item belonging to `scope_id`).
bool ui_popup_click_inside(const FlUiCtx* ctx, u32 scope_id);

// Register a capturing element-attached floating overlay for the current frame without touching popup_panels.
void ui_anchored_overlay_register(FlUiCtx* ctx, u32 parent_id, u32 element_id);

// True when the current pointer position lies inside any capturing floating overlay anchored to `parent_id`.
bool ui_anchored_overlay_click_inside(const FlUiCtx* ctx, u32 parent_id);

// Claim the popup focus scope for scope_id, saving the focus it displaces and recording its auto-close policy.
// Without take_over the scope is claimed only when none is armed; with take_over it replaces any other armed scope.
// Returns true when the focus was saved (the scope was newly claimed).
bool ui_focus_scope_arm(FlUiCtx* ctx, u32 scope_id, bool take_over, bool auto_close);

// Hand focus back to the saved widget and drop the armed scope and the current popup scope. Callers add their own
// resets (saved_focused_id, popup_open_frame, ...).
void ui_focus_scope_release(FlUiCtx* ctx);

// Scope-based macro (follows ui_layout_area pattern)

static int UI_POPUP_LATCH UNUSED_VARIABLE = 0;

// clang-format off
#define ui_popup(anchor_id, ...)  \
    for ( \
         UI_POPUP_LATCH = ((fl_popup_begin)(anchor_id, (FlPopupConfig) { __VA_ARGS__ }), 0); \
         UI_POPUP_LATCH < 1; \
         UI_POPUP_LATCH = 1, fl_popup_end())
// clang-format on
