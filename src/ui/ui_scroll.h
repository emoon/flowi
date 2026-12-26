#pragma once

#include <core/string.h>
#include <core/types.h>
#include <flowi/ui/scroll.h>        // @generated FlScrollAreaConfig (api_gen)
#include <flowi/ui/signal.h>        // @generated FlSignal (api_gen)
#include <flowi/ui/ui_scroll.h>     // @generated fl_scroll_area_begin / fl_scroll_area_end prototypes (api_gen)
#include <flowi/ui/widget_config.h> // @generated FlScrollbarConfig (api_gen)
#include <ui/ui_types.h>
#include "scroll_core.h"

// Scroll area: a reusable scrolling container that keeps its own state.
//
// Usage:
//   ui_scroll_area_id(ID("my_scroll"),
//       .sizing = { sizing_grow(0), sizing_grow(0) },
//       .direction = LayoutDirection_TopToBottom,
//       .show_scrollbar = true,
//       .smooth_scroll = true)
//   {
//       // Content here
//   }

// Scroll state, stored per ID in FlUiCtx.

typedef struct ScrollAreaState {
    FlVec2 scroll_offset; // Current scroll position (pixels)
    FlVec2 scroll_target; // Target for smooth scrolling
    FlVec2 content_size;
    FlVec2 viewport_size;
    FlLayoutDirection direction;
    u64 frame; // UiShared.item_epoch when last updated
} ScrollAreaState;

typedef enum FlScrollAlignment {
    FlScrollAlign_Nearest = 0, // Minimum scroll to make visible (default)
    FlScrollAlign_Top,         // Align widget to top of viewport
    FlScrollAlign_Center,      // Center widget in viewport
    FlScrollAlign_Bottom,      // Align widget to bottom of viewport
} FlScrollAlignment;

typedef struct FlScrollToOptions {
    float margin;            // Extra space around widget (default: 20.0f)
    bool immediate;          // Skip smooth scroll animation
    FlScrollAlignment align; // Alignment mode (default: Nearest)
} FlScrollToOptions;

// One entry per open scroll area.

#define SCROLL_AREA_STACK_MAX_DEPTH 8

typedef struct ScrollAreaStackEntry {
    u32 scroll_area_id;
    ScrollAreaState* state;
    FlVec2 viewport_pos; // Screen position of viewport
    FlVec2 viewport_size;
    FlScrollAreaConfig config;
} ScrollAreaStackEntry;

// A widget's position within its scroll area.

typedef struct WidgetScrollInfo {
    u32 scroll_area_id;    // Containing scroll area (0 if none)
    FlVec2 pos_in_content; // Position relative to scroll content origin
    FlVec2 size;
    u64 frame; // UiShared.item_epoch when last registered
} WidgetScrollInfo;

// Returns true if the widget is not in a scroll area, or if it is visible in the viewport.
bool ui_is_widget_visible(FlLayoutId widget_id);

// Scroll to make a widget visible (with default margin of 20px)
void ui_scroll_to_widget(FlLayoutId widget_id);

void ui_scroll_to_widget_ex(FlLayoutId widget_id, FlScrollToOptions opts);

typedef struct ScrollOverlayBarSpec {
    u32 owner_id;
    FlScrollbarDisplayMode mode;
    ScrollExtent extent;
    f32 bar_length_px;
    f32 bar_offset_logical; // Offset along the bar's axis from the attach edge, in logical pixels
    bool horizontal;
} ScrollOverlayBarSpec;

typedef struct ScrollOverlayBarResult {
    FlSignal signal;
    bool shown;
} ScrollOverlayBarResult;

FlSignal ui_scroll_overlay_bar(u32 owner_id, FlScrollbarDisplayMode mode, ScrollExtent extent, float* normalized);

ScrollOverlayBarResult ui_scroll_overlay_bar_axis(ScrollOverlayBarSpec spec, float* normalized);

void ui_scroll_overlay_corner(u32 owner_id, f32 strip);

float ui_scroll_overlay_bar_reserve(void);

// Scrollbar widget. signal.changed reports value changes.

FlSignal ui_scrollbar_impl(float* value, FlScrollbarConfig cfg);
#define ui_scrollbar(value, ...) ui_scrollbar_impl(value, (FlScrollbarConfig) { __VA_ARGS__ })

// Auto-scroll to focused widget if it's off-screen (called at end of frame)
void ui_scroll_auto_to_focused(void);

// Test-only: force scroll-state creation to report allocation failure, driving fl_scroll_area_begin down its
// no-state fallback path. Existing states are unaffected.
void ui_scroll_test_force_state_alloc_failure(bool enable);
