#include "ui_scroll.h"
#include "scroll_core.h"
#include <core/arena.h>
#include <core/assert.h>
#include <core/math.h>
#include <core/hashmap.h>
#include <core/log.h>
#include <core/sprintf.h>
#include "layout.h"
#include "pixel_snap.h"
#include "ui.h"
#include "ui_hit_test.h"
#include "ui_private.h"
#include "ui_tokens.h"
#include "ui_variant_helpers.h"
#include "ui_widget_internal.h"
#include "wheel_scope.h"

// Smooth scroll lerp factor: the shared scroll_core default (higher = faster)
#define SCROLL_SMOOTH_LERP_SPEED SCROLL_CORE_DEFAULT_SMOOTH_SPEED
#define SCROLL_DEFAULT_SPEED SCROLL_CORE_DEFAULT_WHEEL_SPEED
#define SCROLL_DEFAULT_MARGIN 20.0f    // Default margin when scrolling to widget
#define SCROLLBAR_WIDTH 12.0f          // Scrollbar track width
#define SCROLLBAR_MIN_THUMB_SIZE 40.0f // Minimum scrollbar thumb height
#define SCROLLBAR_PADDING 2.0f         // Padding around scrollbar

// Test-only: makes state creation report allocation failure so the begin-path fallback can be exercised.
// Only affects scroll areas without existing state; already-created states are returned as usual.
static bool g_force_state_alloc_failure = false;

void ui_scroll_test_force_state_alloc_failure(bool enable) {
    g_force_state_alloc_failure = enable;
}

static ScrollAreaState* get_or_create_scroll_state(u32 element_id, FlLayoutDirection direction) {
    FlUiCtx* ctx = g_ui_ctx;

    ScrollAreaState* state = hashmap_get(&ctx->shared->scroll_states, element_id);
    if (state != nullptr) {
        state->direction = direction;
        state->frame = ctx->shared->item_epoch;
        return state;
    }

    if (g_force_state_alloc_failure) {
        return nullptr;
    }

    ScrollAreaState new_state = {
        .scroll_offset = { 0, 0 },
        .scroll_target = { 0, 0 },
        .content_size = { 0, 0 },
        .viewport_size = { 0, 0 },
        .direction = direction,
        .frame = ctx->shared->item_epoch,
    };

    hashmap_insert(&ctx->shared->scroll_states, element_id, new_state);
    return hashmap_get(&ctx->shared->scroll_states, element_id);
}

static void update_smooth_scroll(ScrollAreaState* state, FlVec2 max_scroll, f32 delta_time) {
    state->scroll_offset.x = scroll_smooth_step(state->scroll_offset.x, state->scroll_target.x, max_scroll.x,
                                                SCROLL_SMOOTH_LERP_SPEED, delta_time);
    state->scroll_offset.y = scroll_smooth_step(state->scroll_offset.y, state->scroll_target.y, max_scroll.y,
                                                SCROLL_SMOOTH_LERP_SPEED, delta_time);
}

static FlVec2 calculate_max_scroll(FlVec2 content_size, FlVec2 viewport_size) {
    return (FlVec2) {
        .x = scroll_max(content_size.x, viewport_size.x),
        .y = scroll_max(content_size.y, viewport_size.y),
    };
}

// Containers must be registered with ui_track_element for get_element_bounds to find them (scroll areas do so
// in _begin).

static bool get_element_bounds(u32 element_id, FlVec2* out_pos, FlVec2* out_size) {
    FlElementState state = ui_get_element_state_by_id(element_id);
    if (!state.found) {
        return false;
    }
    *out_pos = state.pos;
    *out_size = state.size;
    return true;
}

static f32 scroll_axis_scale(const FlUiCtx* ctx, bool is_vertical) {
    f32 scale_y = ui_scale_or_one(ctx->ui_scale);
    return is_vertical ? scale_y : scale_y * ctx->pixel_aspect;
}

static void handle_mouse_wheel(ScrollAreaState* state, FlVec2 max_scroll, f32 scroll_speed, bool smooth_scroll) {
    FlVec2 wheel = ui_get_mouse_wheel();
    if (wheel.x == 0.0f && wheel.y == 0.0f) {
        return;
    }

    // Apply the scroll-speed multiplier in physical pixels (scroll_speed is authored logical px/notch).
    // wheel.y is positive when scrolling up, and scrolling content up decreases the offset.
    const FlUiCtx* ctx = g_ui_ctx;
    FlVec2 scroll_delta = {
        .x = -wheel.x * scroll_speed * scroll_axis_scale(ctx, false),
        .y = -wheel.y * scroll_speed * scroll_axis_scale(ctx, true),
    };

    if (smooth_scroll) {
        state->scroll_target.x += scroll_delta.x;
        state->scroll_target.y += scroll_delta.y;

        state->scroll_target.x = clamp(state->scroll_target.x, 0.0f, max_scroll.x);
        state->scroll_target.y = clamp(state->scroll_target.y, 0.0f, max_scroll.y);
    } else {
        state->scroll_offset.x += scroll_delta.x;
        state->scroll_offset.y += scroll_delta.y;

        state->scroll_offset.x = clamp(state->scroll_offset.x, 0.0f, max_scroll.x);
        state->scroll_offset.y = clamp(state->scroll_offset.y, 0.0f, max_scroll.y);

        state->scroll_target = state->scroll_offset;
    }
}

typedef struct ScrollbarThumb {
    f32 offset;      // Track space before the thumb
    f32 size;        // Thumb length along the track
    f32 space_after; // Track space after the thumb
    FlColor color;
} ScrollbarThumb;

typedef struct ScrollbarTrack {
    f32 length;
    f32 width;
    u16 inset_near;
    u16 inset_far;
    u16 end_pad;
} ScrollbarTrack;

static f32 positive_or(f32 value, f32 fallback) {
    return value > 0.0f ? value : fallback;
}

static FlLayoutId scrollbar_layout_id(const FlScrollbarConfig* cfg, const float* value) {
    if (cfg->widget.id_override.length > 0 || cfg->widget.id_index != 0) {
        return resolve_widget_id(FL_S("_scrollbar"), cfg->widget.id_override, cfg->widget.id_index);
    }
    // Auto-generate the ID from the bound value pointer, a stable per-instance key.
    return ID_INT("_scrollbar", (int)(uintptr_t)value);
}

static FlItemFlags scrollbar_item_flags(const FlScrollbarConfig* cfg) {
    FlItemFlags flags
        = FlItemFlags_clickable | FlItemFlags_draggable | FlItemFlags_hot_animation | FlItemFlags_active_animation;
    // The scrollbar takes focus only on an explicit FlFocusable_Yes, never on Default.
    if (cfg->widget.focusable == FlFocusable_Yes) {
        flags |= FlItemFlags_focusable | FlItemFlags_focus_animation;
    }
    return flags;
}

static f32 vec2_along(FlVec2 v, bool is_vertical) {
    return is_vertical ? v.y : v.x;
}

static f32 scrollbar_track_length(const FlUiCtx* ctx, const ItemState* item, bool is_vertical) {
    f32 measured = vec2_along(item->state.size, is_vertical) / scroll_axis_scale(ctx, is_vertical);
    return positive_or(measured, 100.0f); // Fallback for first frame
}

// The thumb is grabbed while dragged, or on the click that lands on the track.
static bool scrollbar_grabbed(FlSignal signal) {
    return signal.dragging || (signal.clicked && signal.hovered);
}

// Thumb position in [0, 1] that puts the thumb's grabbed point on the mouse. usable_track must be positive.
static f32 scrollbar_normalized_at_mouse(f32 mouse_pos, f32 track_start, f32 grab_offset, f32 usable_track) {
    f32 relative_pos = mouse_pos - track_start - grab_offset;
    return clamp(relative_pos / usable_track, 0.0f, 1.0f);
}

static f32 scrollbar_grab_fraction(f32 mouse_pos, f32 thumb_start, f32 thumb_size) {
    f32 fraction = (mouse_pos - thumb_start) / thumb_size;
    bool on_thumb = fraction >= 0.0f && fraction <= 1.0f;
    return on_thumb ? fraction : 0.5f;
}

// Sizing from an extent across the track and one along it.
static FlLayoutSizing scrollbar_sizing(bool is_vertical, FlLayoutSizingAxis across, FlLayoutSizingAxis along) {
    return is_vertical ? (FlLayoutSizing) { .width = across, .height = along }
                       : (FlLayoutSizing) { .width = along, .height = across };
}

static void scrollbar_spacer(bool is_vertical, f32 length) {
    if (length > 0.0f) {
        ui_layout_area(.sizing = scrollbar_sizing(is_vertical, sizing_grow(0), sizing_fixed(length))) {}
    }
}

static FlLayoutPadding scrollbar_inset(bool is_vertical, ScrollbarTrack track) {
    u16 near = track.inset_near;
    u16 far = track.inset_far;
    u16 end = track.end_pad;
    return is_vertical ? (FlLayoutPadding) { .left = near, .right = far, .top = end, .bottom = end }
                       : (FlLayoutPadding) { .left = end, .right = end, .top = near, .bottom = far };
}

static void scrollbar_emit(FlLayoutId id, bool is_vertical, ScrollbarThumb thumb, ScrollbarTrack track) {
    u16 corner_rad = (u16)((track.width - (f32)track.inset_near - (f32)track.inset_far) / 2.0f);
    FlLayoutDirection direction = is_vertical ? LayoutDirection_TopToBottom : LayoutDirection_LeftToRight;

    ui_layout_area_id(id, .sizing = scrollbar_sizing(is_vertical, sizing_fixed(track.width), sizing_grow(0)),
                      .direction = direction, .color = UI_HIT_TEST_FILL(1),
                      .padding = scrollbar_inset(is_vertical, track),
                      .clip = { .horizontal = !is_vertical, .vertical = is_vertical, .manual_scroll = true }) {
        scrollbar_spacer(is_vertical, thumb.offset);

        ui_layout_area(.sizing = scrollbar_sizing(is_vertical, sizing_grow(0), sizing_fixed(thumb.size)),
                       .color = thumb.color, .radius = corner_radius(corner_rad)) {}

        scrollbar_spacer(is_vertical, thumb.space_after);
    }
}

static FlSignal scrollbar_on_track(float* value, FlScrollbarConfig cfg, ScrollbarTrack track) {
    FlUiCtx* ctx = g_ui_ctx;
    FL_VALIDATE_RET(value != nullptr, (FlSignal) { 0 });

    f32 scrollbar_width = positive_or(cfg.width, (f32)FlSpacing_SM);
    f32 min_thumb_size = positive_or(cfg.min_thumb_size, SCROLLBAR_MIN_THUMB_SIZE);
    f32 viewport_ratio = positive_or(cfg.viewport_ratio, 0.2f);
    bool is_vertical = (cfg.orientation == FlScrollbarOrientation_Vertical);

    *value = clamp(*value, cfg.min, cfg.max);

    FlLayoutId scrollbar_id = scrollbar_layout_id(&cfg, value);
    FlSignal signal = ui_item_behavior(scrollbar_id, scrollbar_item_flags(&cfg), cfg.widget);

    ItemState* item = hashmap_get(&ctx->shared->item_state, ui_layout_id_to_clay_id(scrollbar_id));
    if (item == nullptr) {
        return signal;
    }

    f32 track_length = track.length > 0.0f ? track.length : scrollbar_track_length(ctx, item, is_vertical);
    f32 thumb_size = max(min_thumb_size, track_length * viewport_ratio);
    f32 usable_track = track_length - thumb_size;

    // Current normalized position [0, 1]
    f32 range = cfg.max - cfg.min;
    f32 normalized = range > 0.0f ? (*value - cfg.min) / range : 0.0f;

    f32 scale_x = scroll_axis_scale(ctx, false);
    f32 scale_y = scroll_axis_scale(ctx, true);
    FlVec2 mouse = { ctx->input_state.mouse.x / scale_x, ctx->input_state.mouse.y / scale_y };
    f32 mouse_pos = vec2_along(mouse, is_vertical);
    f32 track_start
        = vec2_along(item->state.pos, is_vertical) / scroll_axis_scale(ctx, is_vertical) + (f32)track.end_pad;

    if (signal.pressed) {
        f32 thumb_start = track_start + normalized * usable_track;
        item->drag_grab_fraction = scrollbar_grab_fraction(mouse_pos, thumb_start, thumb_size);
    }

    if (scrollbar_grabbed(signal) && usable_track > 0.0f) {
        f32 grab_fraction = signal.activated ? 0.5f : item->drag_grab_fraction;
        normalized = scrollbar_normalized_at_mouse(mouse_pos, track_start, grab_fraction * thumb_size, usable_track);
        *value = clamp(cfg.min + normalized * range, cfg.min, cfg.max);
    }

    f32 thumb_offset = normalized * usable_track;
    ScrollbarThumb thumb = {
        .offset = max(0.0f, thumb_offset),
        .size = thumb_size,
        .space_after = max(0.0f, usable_track - thumb_offset),
        .color = ui_apply_state_color(ui_get_theme_colors(ctx)->text.secondary, item),
    };
    track.width = scrollbar_width;
    scrollbar_emit(scrollbar_id, is_vertical, thumb, track);

    return signal;
}

FlSignal ui_scrollbar_impl(float* value, FlScrollbarConfig cfg) {
    return scrollbar_on_track(value, cfg, (ScrollbarTrack) { 0 });
}

static FlLayoutId overlay_bar_id(FlUiCtx* ctx, u32 owner_id, bool horizontal) {
    const char* fmt = horizontal ? "_sbh_%u" : "_sb_%u";
    return (FlLayoutId) { .name = fl_sprintf_arena(ctx->render_frame_allocator, fmt, owner_id) };
}

static bool overlay_bar_shown(const FlUiCtx* ctx, u32 owner_id, FlScrollbarDisplayMode mode, FlLayoutId bar_id) {
    if (mode != FlScrollbarDisplayMode_Auto) {
        return mode == FlScrollbarDisplayMode_Always;
    }
    const ItemState* bar = hashmap_get(&ctx->shared->item_state, ui_layout_id_to_clay_id(bar_id));
    return wheel_scope_hovered(ctx, owner_id) || (bar != nullptr && bar->state.active);
}

float ui_scroll_overlay_bar_reserve(void) {
    return SCROLLBAR_WIDTH + 4.0f;
}

static ScrollbarTrack overlay_bar_track(f32 strip, f32 track_length) {
    return (ScrollbarTrack) {
        .length = track_length,
        .inset_near = (u16)(strip - SCROLLBAR_WIDTH + SCROLLBAR_PADDING),
        .inset_far = (u16)SCROLLBAR_PADDING,
        .end_pad = (u16)SCROLLBAR_PADDING,
    };
}

typedef struct OverlayBarFloatLayout {
    FlLayoutId float_id;
    FlFloatingAttachPoint attach;
    FlVec2 offset;
    FlLayoutSizing sizing;
} OverlayBarFloatLayout;

static OverlayBarFloatLayout overlay_bar_float_layout(ScrollOverlayBarSpec spec, f32 bar_length, f32 strip) {
    if (spec.horizontal) {
        return (OverlayBarFloatLayout) {
            .float_id = { .name = FL_S("_scrollbar_h_float"), .id = (int)spec.owner_id },
            .attach = FlFloatingAttachPoint_LeftBottom,
            .offset = { spec.bar_offset_logical, 0.0f },
            .sizing = { sizing_fixed(bar_length), sizing_fixed(strip) },
        };
    }
    return (OverlayBarFloatLayout) {
        .float_id = { .name = FL_S("_scrollbar_float"), .id = (int)spec.owner_id },
        .attach = FlFloatingAttachPoint_RightTop,
        .offset = { 0.0f, spec.bar_offset_logical },
        .sizing = { sizing_fixed(strip), sizing_fixed(bar_length) },
    };
}

ScrollOverlayBarResult ui_scroll_overlay_bar_axis(ScrollOverlayBarSpec spec, float* normalized) {
    ScrollOverlayBarResult result = { 0 };
    if (spec.extent.content <= spec.extent.viewport || spec.mode == FlScrollbarDisplayMode_Never) {
        return result;
    }
    FlUiCtx* ctx = g_ui_ctx;
    FlLayoutId bar_id = overlay_bar_id(ctx, spec.owner_id, spec.horizontal);
    if (!overlay_bar_shown(ctx, spec.owner_id, spec.mode, bar_id)) {
        return result;
    }

    f32 strip = max(spec.extent.bar_strip, SCROLLBAR_WIDTH);
    f32 bar_length = spec.bar_length_px / scroll_axis_scale(ctx, !spec.horizontal);
    if (bar_length <= SCROLLBAR_PADDING * 2.0f) {
        return result;
    }
    f32 track_len = bar_length - SCROLLBAR_PADDING * 2.0f;
    ScrollbarTrack track = overlay_bar_track(strip, track_len);
    FlScrollbarConfig cfg = {
        .orientation = spec.horizontal ? FlScrollbarOrientation_Horizontal : FlScrollbarOrientation_Vertical,
        .min = 0.0f,
        .max = 1.0f,
        .viewport_ratio = (f32)(spec.extent.viewport / spec.extent.content),
        .width = strip,
        .min_thumb_size = spec.horizontal ? min(SCROLLBAR_MIN_THUMB_SIZE, track_len * 0.5f) : SCROLLBAR_MIN_THUMB_SIZE,
        .widget = { .id_override = bar_id.name },
    };

    OverlayBarFloatLayout fl = overlay_bar_float_layout(spec, bar_length, strip);
    ui_floating_area_id(fl.float_id, .attach_to = FlFloatingAttachTo_Parent, .parent_attach = fl.attach,
                        .element_attach = fl.attach, .offset = fl.offset,
                        .pointer_capture = FlFloatingPointerCapture_Passthrough, .sizing = fl.sizing) {
        result.signal = scrollbar_on_track(normalized, cfg, track);
    }
    result.shown = true;
    return result;
}

FlSignal ui_scroll_overlay_bar(u32 owner_id, FlScrollbarDisplayMode mode, ScrollExtent extent, float* normalized) {
    return ui_scroll_overlay_bar_axis(
               (ScrollOverlayBarSpec) {
                   .owner_id = owner_id,
                   .mode = mode,
                   .extent = extent,
                   .bar_length_px = (f32)extent.viewport,
                   .horizontal = false,
               },
               normalized)
        .signal;
}

void ui_scroll_overlay_corner(u32 owner_id, f32 strip) {
    f32 size = strip > SCROLLBAR_WIDTH ? strip : SCROLLBAR_WIDTH;
    ui_floating_area_id(
        ID_INT("_scrollbar_corner", (int)owner_id), .attach_to = FlFloatingAttachTo_Parent,
        .parent_attach = FlFloatingAttachPoint_RightBottom, .element_attach = FlFloatingAttachPoint_RightBottom,
        .pointer_capture = FlFloatingPointerCapture_Capture, .sizing = { sizing_fixed(size), sizing_fixed(size) }) {
        ui_layout_area(.sizing = { sizing_grow(0), sizing_grow(0) }, .color = UI_HIT_TEST_FILL(1)) {}
    }
}

static void render_vertical_scrollbar(ScrollAreaState* state, FlScrollbarDisplayMode scrollbar_mode,
                                      u32 scroll_area_id) {
    ScrollExtent extent = { .viewport = state->viewport_size.y, .content = state->content_size.y };
    f32 max_scroll = (f32)scroll_max(extent.content, extent.viewport);
    f32 normalized = max_scroll > 0.0f ? state->scroll_target.y / max_scroll : 0.0f;

    FlSignal signal = ui_scroll_overlay_bar(scroll_area_id, scrollbar_mode, extent, &normalized);

    // If user dragged scrollbar, sync offset immediately for responsiveness
    if (signal.dragging || signal.clicked) {
        state->scroll_target.y = normalized * max_scroll;
        state->scroll_offset.y = state->scroll_target.y;
    }
}

// Pushes one entry. Past SCROLL_AREA_STACK_MAX_DEPTH the area is counted in scroll_area_overflow instead, so
// the matching fl_scroll_area_end retires it without popping an enclosing area's entry.
static void scroll_stack_push(FlUiCtx* ctx, ScrollAreaStackEntry entry) {
    if (ctx->scroll_area_stack == nullptr) {
        return;
    }
    if (ctx->scroll_area_stack_depth >= SCROLL_AREA_STACK_MAX_DEPTH) {
        static bool s_overflow_logged;
        if (!s_overflow_logged) {
            s_overflow_logged = true;
            log_error("scroll area: more than %d nested scroll areas - inner areas do not track scrolling",
                      SCROLL_AREA_STACK_MAX_DEPTH);
        }
        ctx->scroll_area_overflow++;
        return;
    }
    ctx->scroll_area_stack[ctx->scroll_area_stack_depth++] = entry;
}

static bool scroll_area_has_bar(const FlScrollAreaConfig* config) {
    return config->show_scrollbar && config->direction == FlLayoutDirection_TopToBottom;
}

void fl_scroll_area_begin(FlLayoutId id, FlScrollAreaConfig config) {
    FlUiCtx* ctx = g_ui_ctx;

    u32 element_id = ui_layout_id_to_clay_id(id);
    bool owns_wheel = wheel_scope_owns_wheel(ctx, element_id);
    wheel_scope_begin_untracked(ctx, element_id, true);

    ScrollAreaState* state = get_or_create_scroll_state(element_id, config.direction);
    if (state == nullptr) {
        // Fallback: render without scroll. Still push a stack entry with a nullptr state (every stack consumer treats
        // it as "no scroll tracking") so the paired fl_scroll_area_end pops this entry.
        scroll_stack_push(ctx, (ScrollAreaStackEntry) {
                                   .scroll_area_id = element_id,
                                   .state = nullptr,
                                   .viewport_pos = { 0, 0 },
                                   .viewport_size = { 0, 0 },
                                   .config = config,
                               });

        ui_layout_open_untracked(id);
        ui_scope_push(ctx, UiScope_ScrollArea);
        fl_layout_configure((FlLayoutConfig) {
            .sizing = config.sizing,
            .padding = config.padding,
            .child_gap = config.child_gap,
            .radius = config.corner_radius,
            .direction = config.direction,
            .color = config.background_color,
        });
        return;
    }

    // Calculate max scroll based on previous frame's content/viewport sizes
    FlVec2 max_scroll = calculate_max_scroll(state->content_size, state->viewport_size);

    // Wheel input goes to the innermost scroll area under the cursor.
    f32 scroll_speed = positive_or(config.scroll_speed, SCROLL_DEFAULT_SPEED);
    bool smooth = config.smooth_scroll;
    if (owns_wheel) {
        handle_mouse_wheel(state, max_scroll, scroll_speed, smooth);
    }

    update_smooth_scroll(state, max_scroll, ctx->delta_time);

    scroll_stack_push(ctx, (ScrollAreaStackEntry) {
                               .scroll_area_id = element_id,
                               .state = state,
                               .viewport_pos = { 0, 0 },  // Will be updated after layout
                               .viewport_size = { 0, 0 }, // Will be updated after layout
                               .config = config,
                           });

    ui_layout_open_untracked(id);
    ui_scope_push(ctx, UiScope_ScrollArea);

    // Track the container in item_state so ui_is_widget_visible / ui_scroll_to_widget can read its screen rect.
    ui_track_element(id);

    // scroll_pos is negative logical pixels: the content is offset up/left.
    FlVec2 scroll_pos = ui_to_logical(ctx, -state->scroll_offset.x, -state->scroll_offset.y);

    FlLayoutClip clip = {
        .horizontal = config.direction == FlLayoutDirection_LeftToRight,
        .vertical = config.direction == FlLayoutDirection_TopToBottom,
        .manual_scroll = true,
        .scroll_pos = scroll_pos,
    };

    // Add extra right padding when scrollbar is shown to prevent content overlapping
    FlLayoutPadding padding = config.padding;
    if (scroll_area_has_bar(&config)) {
        u16 scrollbar_space = (u16)ui_scroll_overlay_bar_reserve();
        padding.right = (u16)(padding.right + scrollbar_space);
    }

    FlLayoutConfig layout_config = {
        .sizing = config.sizing,
        .padding = padding,
        .child_gap = config.child_gap,
        .radius = config.corner_radius,
        .direction = config.direction,
        .color = config.background_color,
        .clip = clip,
    };

    fl_layout_configure(layout_config);
}

// Retires the innermost open area: an overflowed area is uncounted, otherwise the top stack entry is popped. Returns
// the popped entry, or nullptr when there is none.
static ScrollAreaStackEntry* scroll_stack_pop(FlUiCtx* ctx) {
    if (ctx->scroll_area_overflow > 0) {
        ctx->scroll_area_overflow--;
        return nullptr;
    }
    if (ctx->scroll_area_stack_depth == 0) {
        return nullptr;
    }
    ctx->scroll_area_stack_depth--;
    return &ctx->scroll_area_stack[ctx->scroll_area_stack_depth];
}

// The extent query reads the previous frame's layout data.
static void scroll_area_update_extent(ScrollAreaState* state, u32 scroll_area_id) {
    FlScrollContainerExtent extent = ui_get_scroll_container_extent(scroll_area_id);
    if (extent.found) {
        state->viewport_size = extent.viewport_size;
        state->content_size = extent.content_extent;
        return;
    }

    // Fallback to the container's element rect (size only)
    FlVec2 pos, size;
    if (get_element_bounds(scroll_area_id, &pos, &size)) {
        state->viewport_size = size;
    }
}

void ui_scroll_area_unwind_top(FlUiCtx* ctx) {
    ScrollAreaStackEntry* entry = scroll_stack_pop(ctx);
    wheel_scope_end_untracked(ctx);
    if (entry != nullptr && entry->state != nullptr) {
        scroll_area_update_extent(entry->state, entry->scroll_area_id);
    }
}

void fl_scroll_area_end(void) {
    FlUiCtx* ctx = g_ui_ctx;
    ui_scope_pop(ctx, UiScope_ScrollArea, nullptr);
    ScrollAreaStackEntry* entry = scroll_stack_pop(ctx);
    wheel_scope_end_untracked(ctx);

    if (entry != nullptr && entry->state != nullptr) {
        scroll_area_update_extent(entry->state, entry->scroll_area_id);

        if (scroll_area_has_bar(&entry->config)) {
            // If show_scrollbar is true but mode is Never (default 0), treat as Always
            FlScrollbarDisplayMode mode = entry->config.scrollbar_mode;
            if (mode == FlScrollbarDisplayMode_Never) {
                mode = FlScrollbarDisplayMode_Always;
            }
            render_vertical_scrollbar(entry->state, mode, entry->scroll_area_id);
        }
    }

    ui_layout_close_untracked();
}

// The scroll area that contains the widget, or 0 when it is not in one.
static u32 widget_scroll_area_id(FlUiCtx* ctx, u32 widget_clay_id) {
    WidgetScrollInfo* info = hashmap_get(&ctx->shared->widget_scroll_map, widget_clay_id);
    return info != nullptr ? info->scroll_area_id : 0;
}

bool ui_is_widget_visible(FlLayoutId widget_id) {
    FlUiCtx* ctx = g_ui_ctx;

    u32 id = ui_layout_id_to_clay_id(widget_id);
    u32 scroll_area_id = widget_scroll_area_id(ctx, id);
    if (scroll_area_id == 0) {
        return true; // Not in a scroll area = always visible
    }

    FlRect viewport, widget;
    if (!ui_get_element_layout_rect(scroll_area_id, &viewport)) {
        return true; // Can't determine the viewport; assume visible
    }
    if (!ui_get_element_layout_rect(id, &widget)) {
        return false;
    }

    bool visible_x = (widget.x + widget.w > viewport.x) && (widget.x < viewport.x + viewport.w);
    bool visible_y = (widget.y + widget.h > viewport.y) && (widget.y < viewport.y + viewport.h);
    return visible_x && visible_y;
}

void ui_scroll_to_widget(FlLayoutId widget_id) {
    ui_scroll_to_widget_ex(widget_id, (FlScrollToOptions) { .margin = SCROLL_DEFAULT_MARGIN });
}

// Single-axis extents in content space, plus the scroll position the area is heading for.
typedef struct ScrollToGeometry {
    f32 widget_start;
    f32 widget_size;
    f32 widget_screen_start;
    f32 visible_start; // Current scroll target
    f32 viewport_size;
    f32 max_scroll;
    f32 current_target;
    f32 margin;
} ScrollToGeometry;

static f32 scroll_target_for_align(FlScrollAlignment align, ScrollToGeometry g) {
    f32 widget_end = g.widget_start + g.widget_size;
    f32 visible_end = g.visible_start + g.viewport_size;

    switch (align) {
        case FlScrollAlign_Nearest:
            if (g.widget_start - g.margin < g.visible_start) {
                return g.widget_start - g.margin;
            }
            if (widget_end + g.margin > visible_end) {
                return widget_end + g.margin - g.viewport_size;
            }
            break;
        case FlScrollAlign_Top:
            return g.widget_start - g.margin;
        case FlScrollAlign_Center:
            return g.widget_start + g.widget_size / 2.0f - g.viewport_size / 2.0f;
        case FlScrollAlign_Bottom:
            return widget_end + g.margin - g.viewport_size;
    }
    return g.current_target;
}

static bool scroll_has_focusable_beyond(FlUiCtx* ctx, u32 scroll_area_id, f32 edge, bool before, bool horizontal) {
    for_count(i, ctx->focus_order_count) {
        u32 id = ctx->focus_order[i];
        FlRect r;
        if (widget_scroll_area_id(ctx, id) != scroll_area_id || !ui_get_element_layout_rect(id, &r)) {
            continue;
        }
        f32 pos = horizontal ? r.x : r.y;
        f32 len = horizontal ? r.w : r.h;
        if (before ? (pos < edge - 1.0f) : (pos + len > edge + 1.0f)) {
            return true;
        }
    }
    return false;
}

// Reveals non-focusable headers before the first focusable item and trailing content after the last.
static f32 snap_edge_scroll_target(FlUiCtx* ctx, u32 scroll_area_id, ScrollToGeometry g, f32 target, bool horizontal) {
    bool fits_start = target > 0.0f && g.widget_start + g.widget_size + g.margin <= g.viewport_size;
    if (fits_start && !scroll_has_focusable_beyond(ctx, scroll_area_id, g.widget_screen_start, true, horizontal)) {
        return 0.0f;
    }
    bool fits_end = target < g.max_scroll && g.widget_start - g.margin >= g.max_scroll;
    if (fits_end
        && !scroll_has_focusable_beyond(ctx, scroll_area_id, g.widget_screen_start + g.widget_size, false,
                                        horizontal)) {
        return g.max_scroll;
    }
    return target;
}

static f32 scroll_content_extent(const ScrollAreaState* scroll, u32 scroll_area_id, bool horizontal) {
    FlScrollContainerExtent extent = ui_get_scroll_container_extent(scroll_area_id);
    if (extent.found) {
        f32 live = vec2_along(extent.content_extent, !horizontal);
        if (live > 0.0f) {
            return live;
        }
    }
    return vec2_along(scroll->content_size, !horizontal);
}

static f32 rect_axis_pos(FlRect r, bool horizontal) {
    return horizontal ? r.x : r.y;
}

static f32 rect_axis_size(FlRect r, bool horizontal) {
    return horizontal ? r.w : r.h;
}

static f32* vec2_axis_ptr(FlVec2* v, bool horizontal) {
    return horizontal ? &v->x : &v->y;
}

// Takes the raw Clay id; used by ui_scroll_auto_to_focused.
static void scroll_to_widget_internal(u32 widget_clay_id, FlScrollToOptions opts) {
    FlUiCtx* ctx = g_ui_ctx;

    u32 scroll_area_id = widget_scroll_area_id(ctx, widget_clay_id);
    if (scroll_area_id == 0) {
        return;
    }
    ScrollAreaState* scroll = hashmap_get(&ctx->shared->scroll_states, scroll_area_id);
    if (scroll == nullptr) {
        return;
    }
    FlRect widget, viewport;
    if (!ui_get_element_layout_rect(widget_clay_id, &widget)
        || !ui_get_element_layout_rect(scroll_area_id, &viewport)) {
        return;
    }

    bool horizontal = (scroll->direction == FlLayoutDirection_LeftToRight);
    f32 widget_pos = rect_axis_pos(widget, horizontal);
    f32 vp_pos = rect_axis_pos(viewport, horizontal);
    f32 vp_len = rect_axis_size(viewport, horizontal);
    f32* offset_axis = vec2_axis_ptr(&scroll->scroll_offset, horizontal);
    f32* target_axis = vec2_axis_ptr(&scroll->scroll_target, horizontal);

    f32 max_scroll = max(0.0f, scroll_content_extent(scroll, scroll_area_id, horizontal) - vp_len);
    ScrollToGeometry geometry = {
        .widget_start = (widget_pos - vp_pos) + *offset_axis,
        .widget_size = rect_axis_size(widget, horizontal),
        .widget_screen_start = widget_pos,
        .visible_start = *target_axis,
        .viewport_size = vp_len,
        .max_scroll = max_scroll,
        .current_target = *target_axis,
        .margin = positive_or(opts.margin, SCROLL_DEFAULT_MARGIN) * scroll_axis_scale(ctx, !horizontal),
    };
    f32 new_scroll = scroll_target_for_align(opts.align, geometry);
    if (opts.align == FlScrollAlign_Nearest) {
        new_scroll = snap_edge_scroll_target(ctx, scroll_area_id, geometry, new_scroll, horizontal);
    }
    new_scroll = clamp(new_scroll, 0.0f, max_scroll);

    *target_axis = new_scroll;
    if (opts.immediate) {
        *offset_axis = new_scroll;
    }
}

void ui_scroll_to_widget_ex(FlLayoutId widget_id, FlScrollToOptions opts) {
    u32 id = ui_layout_id_to_clay_id(widget_id);
    scroll_to_widget_internal(id, opts);
}

void ui_scroll_auto_to_focused(void) {
    FlUiCtx* ctx = g_ui_ctx;

    // Only scroll when focus changed via navigation or programmatic focus (fl_set_focus / fl_set_focus_id).
    if (!ctx->should_scroll_to_focused) {
        return;
    }

    if (ctx->focused_id == 0) {
        return;
    }

    // ctx->focused_id is the Clay element hash, not an FlLayoutId.
    scroll_to_widget_internal(ctx->focused_id, (FlScrollToOptions) { .margin = SCROLL_DEFAULT_MARGIN });
}
