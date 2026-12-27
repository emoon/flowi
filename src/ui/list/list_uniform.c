// A virtualized scrollable list where all items have the same height. Callers render arbitrary content inside
// each item using a begin/end pattern.

#include "list_uniform.h"
#include <core/arena.h>
#include <core/math.h>
#include <core/hashmap.h>
#include <core/log.h>
#include "../layout.h"
#include "list_geometry.h"
#include "list_ids.h"
#include "../pixel_snap.h"
#include "../scroll_core.h"
#include "../ui.h"
#include "../ui_private.h"
#include "../ui_scroll.h"
#include "../wheel_scope.h"
#include <float.h>
#include <math.h>
#include <string.h>

#define LIST_UNIFORM_SCROLL_SPEED 12.0f // Smooth scroll lerp factor (per-caller override)
#define LIST_UNIFORM_VISIBLE_BUFFER 2   // Extra items to render outside viewport
#define LIST_UNIFORM_MAX_DEPTH 8        // Nested list save stack depth (e.g. Dropdown/List inside a ListUniform row)
#define LIST_UNIFORM_ZONE_FLAGS (FlItemFlags_clickable | FlItemFlags_double_click | FlItemFlags_right_click)

typedef enum ListUniformPendingScrollKind {
    ListUniformPendingScroll_None = 0,
    ListUniformPendingScroll_Row,
    ListUniformPendingScroll_EnsureVisible,
} ListUniformPendingScrollKind;

typedef enum ListUniformItemPhase {
    ListUniformItemPhase_None = 0,
    ListUniformItemPhase_Plain,
    ListUniformItemPhase_PlainHScroll,
    ListUniformItemPhase_Split,
    ListUniformItemPhase_SplitGutter,
    ListUniformItemPhase_SplitBody,
} ListUniformItemPhase;

typedef struct ListUniformPendingScroll {
    ListUniformPendingScrollKind kind;
    u32 row;
    f32 align_fraction; // Clamped to [0.0, 1.0] (used for Row)
    f32 margin;         // Logical pixels (used for EnsureVisible)
} ListUniformPendingScroll;

typedef struct ListUniformState {
    f64 scroll_offset;    // Current vertical scroll position (physical pixels)
    f64 scroll_target;    // Target for smooth vertical scrolling (physical pixels)
    f64 scroll_offset_x;  // Current horizontal scroll position (physical pixels)
    f64 scroll_target_x;  // Target for smooth horizontal scrolling (physical pixels)
    f32 container_width;  // Actual container width from layout (physical pixels)
    f32 container_height; // Actual container height from layout (physical pixels)
    f32 viewport_height;  // Usable vertical viewport height (container_height minus H-bar reserve, physical pixels)
    f32 content_width;    // Width rows get (container width minus the scrollbar reserve) from previous frame
    ListRowGeometry rows; // Row Geometry the list was last begun with
    FlString gutter_id_prefix;
    FlString body_id_prefix;
    FlString body_content_id_prefix;
    FlString rows_clip_name;
    ListUniformPendingScroll pending_scroll;
    bool pending_clamp_target;
    bool pending_clamp_target_x;
    bool scrollbar_engaged;
} ListUniformState;

typedef struct ListUniformBarLayout {
    bool has_v_bar;
    bool has_h_bar;
    f32 v_bar_reserve;
    f32 h_bar_reserve;
    f32 viewport_height_px;
    f32 viewport_width_px;
    f32 body_viewport_width_px;
    f32 effective_gutter_logical;
    f64 max_scroll_y;
    f64 max_scroll_x;
} ListUniformBarLayout;

typedef struct ListUniformFrame {
    FlString current_id;
    ListRowGeometry current_rows;
    FlScrollbarDisplayMode current_scrollbar_mode;
    FlScrollbarDisplayMode current_h_scrollbar_mode;
    FlLayoutAlignmentY current_row_align_y;
    ListUniformState* current_state;

    u32 visible_start;
    u32 visible_end;

    f32 viewport_height;
    f32 body_viewport_width;
    f32 effective_gutter_logical;
    f64 effective_body_content_logical;
    f64 content_height;
    f64 content_width_px;
    f64 max_scroll_x;
    bool has_rows_clip;

    ListUniformItemPhase item_phase;
    u32 current_item_index;
    u32 current_layout_id;
    FlLayoutCheckpoint checkpoint;
} ListUniformFrame;

struct FlListUniformContext {
    FlArena* arena;
    FlUiCtx* ui_ctx;

    hashmap(FlString, ListUniformState) states;

    ListUniformFrame saved_stack[LIST_UNIFORM_MAX_DEPTH];
    u32 saved_depth;
    ListUniformFrame active;
};

FlListUniformContext* list_uniform_create(FlArena* arena) {
    FlListUniformContext* ctx = arena_alloc_zero(arena, FlListUniformContext);
    ctx->arena = arena;
    ctx->ui_ctx = g_ui_ctx;

    hashmap_new(&ctx->states, arena, 16);

    log_info("Uniform list context created");
    return ctx;
}

void list_uniform_destroy(FlListUniformContext* self) {
    (void)self;
    // Arena-allocated, nothing to free
}

static ListUniformState* get_or_create_state(FlListUniformContext* self, FlString id) {
    ListUniformState* state = hashmap_string_get(&self->states, id);
    if (state != nullptr) {
        return state;
    }
    ListUniformState new_state = { 0 };
    return hashmap_string_insert(&self->states, id, new_state);
}

static f32 sanitize_positive_f32(f32 value) {
    return (isfinite(value) && value > 0.0f) ? value : 0.0f;
}

static f64 sanitize_positive_f64(f64 value) {
    return (isfinite(value) && value > 0.0) ? value : 0.0;
}

static f64 logical_to_physical_scroll(f64 offset, f64 scale) {
    f64 clamped = sanitize_positive_f64(offset);
    f64 physical = clamped * scale;
    return isfinite(physical) ? physical : DBL_MAX;
}

static bool is_measured(const ListUniformState* state) {
    return state->container_width > 0.0f && state->container_height > 0.0f;
}

static void refresh_measured_viewport(FlListUniformContext* self) {
    ListUniformFrame* f = &self->active;
    FlElementState elem = fl_input_get_element_state_by_id(f->current_layout_id);
    if (!elem.found) {
        return;
    }
    f->current_state->container_height = elem.size.y > 0.0f ? elem.size.y : 0.0f;
    f->current_state->container_width = elem.size.x > 0.0f ? elem.size.x : 0.0f;
}

static FlString append_id_suffix(FlArena* arena, FlString id, FlString suffix) {
    u64 total = id.length + suffix.length;
    char* buf = arena_alloc_array(arena, char, total);
    if (id.length > 0) {
        memcpy(buf, id.data, id.length);
    }
    memcpy(buf + id.length, suffix.data, suffix.length);
    return (FlString) { .data = buf, .length = total, .is_static = 0 };
}

static void ensure_zone_id_prefixes(FlListUniformContext* self) {
    ListUniformState* state = self->active.current_state;
    if (state->body_id_prefix.length > 0) {
        return;
    }
    FlString id = self->active.current_id;
    state->gutter_id_prefix = append_id_suffix(self->arena, id, FL_S("#lu_gutter"));
    state->body_id_prefix = append_id_suffix(self->arena, id, FL_S("#lu_body"));
    state->body_content_id_prefix = append_id_suffix(self->arena, id, FL_S("#lu_content"));
    state->rows_clip_name = append_id_suffix(self->arena, id, FL_S("#lu_rows"));
}

static f32 align_enum_to_fraction(FlListUniformAlign align) {
    switch (align) {
        case FlListUniformAlign_Top:
            return 0.0f;
        case FlListUniformAlign_Center:
            return 0.5f;
        case FlListUniformAlign_Bottom:
            return 1.0f;
    }
    return 0.0f;
}

static f64 scroll_target_for_row(ListRowGeometry rows, u32 row, f32 align_fraction, f64 viewport) {
    f64 row_top = list_geometry_row_top(rows, row);
    f64 row_height = (f64)rows.row_px;
    return row_top + (row_height - viewport) * (f64)align_fraction;
}

static bool scroll_target_ensure_visible(const ListUniformFrame* f, u32 row, f64 max_scroll, f64 margin_px,
                                         f64* out_target) {
    f64 current = clamp(f->current_state->scroll_offset, 0.0, max_scroll);
    f64 viewport = (f64)f->viewport_height;
    f64 row_top = list_geometry_row_top(f->current_rows, row);
    f64 row_height = (f64)f->current_rows.row_px;
    f64 row_bottom = row_top + row_height;

    if (row_height >= viewport) {
        if (row_top <= current && row_bottom >= current + viewport) {
            return false;
        }
        *out_target = row_top;
        return true;
    }

    f64 max_margin = (viewport - row_height) * 0.5;
    f64 m = min(margin_px, max_margin);
    if (row_top < current + m) {
        *out_target = row_top - m;
        return true;
    }
    if (row_bottom > current + viewport - m) {
        *out_target = row_bottom + m - viewport;
        return true;
    }
    return false;
}

static bool pending_scroll_target(const FlListUniformContext* self, ListUniformPendingScroll pending, f64 max_scroll,
                                  f64* out_target) {
    const ListUniformFrame* f = &self->active;
    if (pending.kind == ListUniformPendingScroll_Row) {
        *out_target
            = scroll_target_for_row(f->current_rows, pending.row, pending.align_fraction, (f64)f->viewport_height);
        return true;
    }
    f64 margin_logical = (isfinite(pending.margin) && pending.margin > 0.0f) ? (f64)pending.margin : 0.0;
    f64 margin_px = margin_logical * (f64)ui_scale_y(self->ui_ctx);
    return scroll_target_ensure_visible(f, pending.row, max_scroll, margin_px, out_target);
}

static void apply_pending_scroll(FlListUniformContext* self, f64 max_scroll) {
    ListUniformFrame* f = &self->active;
    ListUniformState* state = f->current_state;
    if (!is_measured(state) || state->pending_scroll.kind == ListUniformPendingScroll_None) {
        return;
    }

    ListUniformPendingScroll pending = state->pending_scroll;
    state->pending_scroll.kind = ListUniformPendingScroll_None;
    if (pending.row >= f->current_rows.count) {
        return;
    }

    f64 target = 0.0;
    if (!pending_scroll_target(self, pending, max_scroll, &target)) {
        return;
    }

    target = clamp(target, 0.0, max_scroll);
    state->scroll_offset = target;
    state->scroll_target = target;
    state->pending_clamp_target = false;
}

static void update_scroll_for_selection(FlListUniformContext* self, u32 selected) {
    ListUniformFrame* f = &self->active;
    f64 item_top = list_geometry_row_top(f->current_rows, selected);

    // Always position the selected item at 1/3 from the top of the viewport.
    f32 target_position = f->viewport_height * 0.33f;
    f64 target = item_top - (f64)target_position;

    f64 max_scroll = scroll_max(list_geometry_content_height(f->current_rows), f->viewport_height);

    f->current_state->scroll_target = clamp(target, 0.0, max_scroll);
}

static bool apply_wheel_axis(f64 step_px, f64 max_scroll, bool immediate, f64* offset, f64* target) {
    if (step_px == 0.0 || max_scroll <= 0.0) {
        return false;
    }
    f64 base = immediate ? *offset : *target;
    *target = clamp(base - step_px, 0.0, max_scroll);
    if (immediate) {
        *offset = *target;
    }
    return true;
}

static void scroll_by_wheel(FlListUniformContext* self, f64 max_scroll_y, f64 max_scroll_x, bool immediate) {
    ListUniformFrame* f = &self->active;
    FlVec2 wheel = fl_input_mouse_wheel();
    bool has_wheel = wheel.x != 0.0f || wheel.y != 0.0f;
    if (!has_wheel || !wheel_scope_owns_wheel(self->ui_ctx, f->current_layout_id)) {
        return;
    }
    ListUniformState* state = f->current_state;
    f64 step_y = (f64)(wheel.y * SCROLL_CORE_DEFAULT_WHEEL_SPEED * ui_scale_y(self->ui_ctx));
    f64 step_x = (f64)(wheel.x * SCROLL_CORE_DEFAULT_WHEEL_SPEED * ui_scale_x(self->ui_ctx));
    apply_wheel_axis(step_y, max_scroll_y, immediate, &state->scroll_offset, &state->scroll_target);
    if (apply_wheel_axis(step_x, max_scroll_x, immediate, &state->scroll_offset_x, &state->scroll_target_x)) {
        state->pending_clamp_target_x = false;
    }
}

typedef struct AxisBarOutcome {
    bool engaged;
    bool changed;
    bool shown;
} AxisBarOutcome;

static AxisBarOutcome update_axis_scrollbar(ScrollOverlayBarSpec spec, f64 max_scroll, f64* offset, f64* target) {
    AxisBarOutcome out = { 0 };
    if (spec.mode == FlScrollbarDisplayMode_Never || max_scroll <= 0.0) {
        return out;
    }
    f32 shown = (f32)(*offset / max_scroll);
    f32 normalized = shown;
    ScrollOverlayBarResult bar = ui_scroll_overlay_bar_axis(spec, &normalized);
    out.shown = bar.shown;
    out.engaged = bar.signal.hovered || bar.signal.dragging;
    bool grabbed = bar.signal.dragging || (bar.signal.clicked && bar.signal.hovered);
    if (grabbed && normalized != shown) {
        *offset = (f64)normalized * max_scroll;
        *target = *offset;
        out.changed = true;
    }
    return out;
}

static void scrollbar_update(FlListUniformContext* self) {
    ListUniformFrame* f = &self->active;
    ListUniformState* state = f->current_state;
    f32 reserve = ui_scroll_overlay_bar_reserve();

    ScrollExtent v_extent = { .viewport = f->viewport_height, .content = f->content_height, .bar_strip = reserve };
    f64 max_y = scroll_max(v_extent.content, v_extent.viewport);
    ScrollOverlayBarSpec v_spec = {
        .owner_id = f->current_layout_id,
        .mode = f->current_scrollbar_mode,
        .extent = v_extent,
        .bar_length_px = f->viewport_height,
        .horizontal = false,
    };
    AxisBarOutcome v = update_axis_scrollbar(v_spec, max_y, &state->scroll_offset, &state->scroll_target);
    if (v.changed) {
        state->pending_scroll.kind = ListUniformPendingScroll_None;
    }

    ScrollExtent h_extent
        = { .viewport = f->body_viewport_width, .content = f->content_width_px, .bar_strip = reserve };
    ScrollOverlayBarSpec h_spec = {
        .owner_id = f->current_layout_id,
        .mode = f->current_h_scrollbar_mode,
        .extent = h_extent,
        .bar_length_px = f->body_viewport_width,
        .bar_offset_logical = f->effective_gutter_logical,
        .horizontal = true,
    };
    AxisBarOutcome h = update_axis_scrollbar(h_spec, f->max_scroll_x, &state->scroll_offset_x, &state->scroll_target_x);
    if (h.changed) {
        state->pending_clamp_target_x = false;
    }

    if (v.shown && h.shown) {
        ui_scroll_overlay_corner(f->current_layout_id, reserve);
    }
    state->scrollbar_engaged = v.engaged || h.engaged;
}

typedef struct ListUniformViewportMetrics {
    f64 scroll_offset_y;
    f64 scroll_offset_x;
    f32 viewport_width;
    f32 body_viewport_width;
    f32 viewport_height;
    f64 max_scroll_x;
    ScrollRange exact_visible;
    bool measured;
} ListUniformViewportMetrics;

static ListUniformViewportMetrics compute_viewport_metrics(const FlListUniformContext* self) {
    const ListUniformFrame* f = &self->active;
    const ListUniformState* state = f->current_state;
    const f64 scale_y = (f64)ui_scale_y(self->ui_ctx);
    const f64 scale_x = (f64)ui_scale_x(self->ui_ctx);
    const bool measured = is_measured(state);
    ListUniformViewportMetrics m = {
        .scroll_offset_y = state->scroll_offset / scale_y,
        .scroll_offset_x = state->scroll_offset_x / scale_x,
        .measured = measured,
    };
    if (!measured) {
        return m;
    }

    const FlVec2 outer_vp = ui_to_logical(self->ui_ctx, state->container_width, f->viewport_height);
    const FlVec2 body_vp = ui_to_logical(self->ui_ctx, f->body_viewport_width, f->viewport_height);
    m.viewport_width = outer_vp.x;
    m.body_viewport_width = body_vp.x;
    m.viewport_height = outer_vp.y;
    m.max_scroll_x = f->max_scroll_x / scale_x;

    const f64 stride = (f64)(f->current_rows.row_px + f->current_rows.gap_px);
    m.exact_visible = scroll_exact_visible_range(state->scroll_offset, (f64)f->viewport_height,
                                                 (f64)f->current_rows.row_px, stride, f->current_rows.count);
    return m;
}

static FlListUniformBeginInfo build_begin_info(const FlListUniformContext* self) {
    const ListUniformViewportMetrics m = compute_viewport_metrics(self);
    return (FlListUniformBeginInfo) {
        .scroll_offset_y = m.scroll_offset_y,
        .scroll_offset_x = m.scroll_offset_x,
        .viewport_height = m.viewport_height,
        .body_viewport_width = m.body_viewport_width,
        .max_scroll_x = m.max_scroll_x,
        .first_visible_row = m.exact_visible.end > m.exact_visible.start ? m.exact_visible.start : 0u,
        .visible_row_count = m.exact_visible.end - m.exact_visible.start,
        .viewport_measured = m.measured,
    };
}

static FlListUniformResult build_uniform_result(const FlListUniformContext* self) {
    const ListUniformViewportMetrics m = compute_viewport_metrics(self);
    return (FlListUniformResult) {
        .scroll_offset = m.scroll_offset_y,
        .viewport_width = m.viewport_width,
        .viewport_height = m.viewport_height,
        .visible_start = m.exact_visible.start,
        .visible_end = m.exact_visible.end,
        .viewport_measured = m.measured,
        .scroll_offset_x = m.scroll_offset_x,
        .max_scroll_x = m.max_scroll_x,
    };
}

ListRowGeometry list_uniform_geometry(const FlUiCtx* ctx, f32 row_height, f32 gap, u32 count) {
    return list_row_geometry(row_height, gap, ui_scale_y(ctx), count);
}

void list_uniform_begin_update(FlListUniformContext* self) {
    self->saved_depth = 0;
    self->active = (ListUniformFrame) { .viewport_height = self->ui_ctx->layout_height };
}

static bool uniform_frame_was_unwound(const ListUniformFrame* frame) {
    if (frame->current_state == nullptr || frame->checkpoint == FL_LAYOUT_CHECKPOINT_INVALID) {
        return false;
    }
    return !fl_layout_scope_is_open(frame->checkpoint);
}

void list_uniform_unwind_closed(FlListUniformContext* self) {
    if (self == nullptr) {
        return;
    }
    while (uniform_frame_was_unwound(&self->active)) {
        if (self->saved_depth > 0) {
            self->active = self->saved_stack[--self->saved_depth];
        } else {
            self->active = (ListUniformFrame) { .viewport_height = self->ui_ctx->layout_height };
        }
    }
}

static f64 resolve_axis_step_max(bool measured, f64 max_scroll, f64 unmeasured_limit, f64* target,
                                 bool* pending_clamp) {
    if (measured) {
        *target = clamp(*target, 0.0, max_scroll);
        *pending_clamp = false;
        return max_scroll;
    }
    return *pending_clamp ? unmeasured_limit : max_scroll;
}

static ListUniformBarLayout resolve_unmeasured_bar_layout(const ListUniformFrame* f, ListRowGeometry rows,
                                                          ListUniformScroll scroll, f32 req_gutter_logical) {
    f32 vp_h = list_geometry_span_height(rows, 5);
    f64 max_y = scroll_max(f->content_height, vp_h);
    bool has_v = scroll.scrollbar_mode != FlScrollbarDisplayMode_Never && max_y > 0.0;
    return (ListUniformBarLayout) {
        .has_v_bar = has_v,
        .v_bar_reserve = has_v ? ui_scroll_overlay_bar_reserve() : 0.0f,
        .viewport_height_px = vp_h,
        .effective_gutter_logical = req_gutter_logical,
        .max_scroll_y = max_y,
    };
}

static void compute_measured_bar_extents(const FlListUniformContext* self, f32 req_gutter_logical, f32 reserve,
                                         ListUniformBarLayout* out) {
    const ListUniformFrame* f = &self->active;
    const ListUniformState* state = f->current_state;
    f32 scale_x = ui_scale_x(self->ui_ctx);
    f32 scale_y = ui_scale_y(self->ui_ctx);
    f32 v_px = out->has_v_bar ? ui_scale_and_snap((f32)(u16)reserve, scale_x) : 0.0f;
    f32 h_px = out->has_h_bar ? ui_scale_and_snap((f32)(u16)reserve, scale_y) : 0.0f;

    out->viewport_height_px = max(0.0f, state->container_height - h_px);
    out->viewport_width_px = max(0.0f, state->container_width - v_px);
    out->effective_gutter_logical = min(req_gutter_logical, out->viewport_width_px / scale_x);
    out->body_viewport_width_px = max(0.0f, out->viewport_width_px - out->effective_gutter_logical * scale_x);
    out->max_scroll_y = scroll_max(f->content_height, out->viewport_height_px);
    out->max_scroll_x = scroll_max(f->content_width_px, out->body_viewport_width_px);
}

// Keep an already-shown bar latched so the V/H scrollbar fixed point settles monotonically.
static bool bar_needed(bool already_shown, FlScrollbarDisplayMode mode, f64 max_scroll) {
    if (already_shown) {
        return true;
    }
    return mode != FlScrollbarDisplayMode_Never && max_scroll > 0.0;
}

static ListUniformBarLayout resolve_measured_bar_layout(const FlListUniformContext* self, ListUniformScroll scroll,
                                                        f32 req_gutter_logical) {
    f32 reserve = ui_scroll_overlay_bar_reserve();
    ListUniformBarLayout out = { 0 };
    for_count(pass, 3) {
        compute_measured_bar_extents(self, req_gutter_logical, reserve, &out);
        bool next_v = bar_needed(out.has_v_bar, scroll.scrollbar_mode, out.max_scroll_y);
        bool next_h = bar_needed(out.has_h_bar, scroll.horizontal_scrollbar_mode, out.max_scroll_x);
        if (next_v == out.has_v_bar && next_h == out.has_h_bar) {
            break;
        }
        out.has_v_bar = next_v;
        out.has_h_bar = next_h;
    }
    out.v_bar_reserve = out.has_v_bar ? reserve : 0.0f;
    out.h_bar_reserve = out.has_h_bar ? reserve : 0.0f;
    return out;
}

static void open_list_containers(FlListUniformContext* self, FlLayoutId layout_id, ListRowGeometry rows,
                                 const ListUniformBarLayout* bars, FlVec2 scroll_pos) {
    ListUniformFrame* f = &self->active;
    fl_layout_start(layout_id);
    // Track the container so list_uniform_begin_rows can read its measured rect from item_state next frame.
    ui_track_element(layout_id);

    if (bars->has_h_bar) {
        ensure_zone_id_prefixes(self);
        FlVec2 inner_vp = ui_to_logical(self->ui_ctx, bars->viewport_width_px, bars->viewport_height_px);
        fl_layout_configure((FlLayoutConfig) {
            .sizing = { sizing_grow(), sizing_grow() },
            .padding = { .right = (u16)bars->v_bar_reserve, .bottom = (u16)bars->h_bar_reserve },
            .direction = LayoutDirection_TopToBottom,
            .clip = { .horizontal = true, .vertical = true, .manual_scroll = true },
        });
        fl_layout_start((FlLayoutId) { .name = f->current_state->rows_clip_name, .id = 0 });
        fl_layout_configure((FlLayoutConfig) {
            .sizing = { sizing_fixed(inner_vp.x), sizing_fixed(inner_vp.y) },
            .direction = LayoutDirection_TopToBottom,
            .child_gap = rows.gap,
            .clip = { .horizontal = true, .vertical = true, .manual_scroll = true, .scroll_pos = scroll_pos },
        });
        f->has_rows_clip = true;
        f->checkpoint = fl_layout_checkpoint();
        return;
    }

    f->has_rows_clip = false;
    fl_layout_configure((FlLayoutConfig) {
        .sizing = { sizing_grow(), sizing_grow() },
        .padding = { .right = (u16)bars->v_bar_reserve },
        .direction = LayoutDirection_TopToBottom,
        .child_gap = rows.gap,
        .clip = { .vertical = true, .manual_scroll = true, .scroll_pos = scroll_pos },
    });
    f->checkpoint = fl_layout_checkpoint();
}

static void step_scroll_offsets(FlListUniformContext* self, const ListUniformBarLayout* bars) {
    ListUniformFrame* f = &self->active;
    ListUniformState* state = f->current_state;
    bool measured = is_measured(state);
    f64 step_max_y = resolve_axis_step_max(measured, bars->max_scroll_y, f->content_height, &state->scroll_target,
                                           &state->pending_clamp_target);
    state->scroll_offset = scroll_smooth_step(state->scroll_offset, state->scroll_target, step_max_y,
                                              LIST_UNIFORM_SCROLL_SPEED, self->ui_ctx->delta_time);

    f64 unmeasured_x = f->content_width_px > 0.0 ? f->content_width_px : state->scroll_target_x;
    f64 step_max_x = resolve_axis_step_max(measured, bars->max_scroll_x, unmeasured_x, &state->scroll_target_x,
                                           &state->pending_clamp_target_x);
    state->scroll_offset_x = scroll_smooth_step(state->scroll_offset_x, state->scroll_target_x, step_max_x,
                                                LIST_UNIFORM_SCROLL_SPEED, self->ui_ctx->delta_time);
}

static void push_active_frame(FlListUniformContext* self) {
    if (self->active.current_state != nullptr) {
        FL_ASSERT(self->saved_depth < LIST_UNIFORM_MAX_DEPTH);
        if (self->saved_depth < LIST_UNIFORM_MAX_DEPTH) {
            self->saved_stack[self->saved_depth++] = self->active;
        }
    }
    self->active = (ListUniformFrame) { 0 };
}

FlListUniformRange list_uniform_begin_rows(FlListUniformContext* self, FlString id, ListRowGeometry rows,
                                           ListUniformScroll scroll) {
    push_active_frame(self);
    ListUniformFrame* f = &self->active;
    f->current_id = id;
    f->current_rows = rows;
    f->current_scrollbar_mode = scroll.scrollbar_mode;
    f->current_h_scrollbar_mode = scroll.horizontal_scrollbar_mode;
    f->current_row_align_y = scroll.row_align_y;

    f->current_state = get_or_create_state(self, id);
    ANALYZER_ASSUME_NONNULL(f->current_state);
    f->current_state->rows = rows;

    FlLayoutId layout_id = list_container_layout_id(id);
    f->current_layout_id = fl_input_hashed_id(layout_id);
    refresh_measured_viewport(self);

    f32 req_gutter_logical = sanitize_positive_f32(scroll.pinned_gutter_width);
    f64 content_width_logical = sanitize_positive_f64(scroll.content_width);
    f->content_height = list_geometry_content_height(rows);
    f->content_width_px = logical_to_physical_scroll(content_width_logical, (f64)ui_scale_x(self->ui_ctx));

    ListUniformBarLayout bars = is_measured(f->current_state)
                                    ? resolve_measured_bar_layout(self, scroll, req_gutter_logical)
                                    : resolve_unmeasured_bar_layout(f, rows, scroll, req_gutter_logical);

    f->viewport_height = bars.viewport_height_px;
    f->body_viewport_width = bars.body_viewport_width_px;
    f->effective_gutter_logical = bars.effective_gutter_logical;
    f->max_scroll_x = bars.max_scroll_x;

    f64 body_vp_logical = (f64)bars.body_viewport_width_px / (f64)ui_scale_x(self->ui_ctx);
    f->effective_body_content_logical = content_width_logical > 0.0 ? max(content_width_logical, body_vp_logical) : 0.0;

    scroll_by_wheel(self, bars.max_scroll_y, bars.max_scroll_x, scroll.immediate_scroll);
    wheel_scope_begin(self->ui_ctx, f->current_layout_id, bars.max_scroll_y > 0.0 || bars.max_scroll_x > 0.0);

    if (scroll.scroll_to != 0 && scroll.scroll_to <= rows.count) {
        update_scroll_for_selection(self, scroll.scroll_to - 1);
    }
    apply_pending_scroll(self, bars.max_scroll_y);
    step_scroll_offsets(self, &bars);

    ScrollRange visible = list_geometry_visible_rows(rows, f->current_state->scroll_offset, f->viewport_height,
                                                     LIST_UNIFORM_VISIBLE_BUFFER);
    f->visible_start = visible.start;
    f->visible_end = visible.end;

    f64 first_item_top = list_geometry_row_top(rows, f->visible_start);
    FlVec2 scroll_pos = ui_to_logical(self->ui_ctx, 0.0f, (f32)(first_item_top - f->current_state->scroll_offset));

    if (f->current_state->container_width > 0.0f) {
        f->current_state->content_width
            = f->current_state->container_width - ui_scale_and_snap(bars.v_bar_reserve, ui_scale_x(self->ui_ctx));
    }
    if (is_measured(f->current_state)) {
        f->current_state->viewport_height = bars.viewport_height_px;
    }

    open_list_containers(self, layout_id, rows, &bars, scroll_pos);

    return (FlListUniformRange) {
        .start = f->visible_start,
        .end = f->visible_end,
        .total = rows.count,
    };
}

FlListUniformRange list_uniform_begin(FlListUniformContext* self, FlString id, u32 total_count,
                                      FlListUniformOpts opts) {
    ListRowGeometry rows
        = list_row_geometry_ex(opts.height_hint, opts.gap, opts.no_gap, ui_scale_y(self->ui_ctx), total_count);
    return list_uniform_begin_rows(self, id, rows,
                                   (ListUniformScroll) {
                                       .scroll_to = opts.scroll_to,
                                       .scrollbar_mode = opts.scrollbar_mode,
                                       .pinned_gutter_width = opts.pinned_gutter_width,
                                       .content_width = opts.content_width,
                                       .horizontal_scrollbar_mode = opts.horizontal_scrollbar_mode,
                                       .row_align_y = opts.row_align_y,
                                       .immediate_scroll = opts.immediate_scroll,
                                   });
}

FlListUniformBeginInfo fl_list_uniform_begin_info(void) {
    FlListUniformContext* self = g_ui_ctx->list_uniform_ctx;
    if (self->active.current_state == nullptr) {
        return (FlListUniformBeginInfo) { 0 };
    }
    return build_begin_info(self);
}

FlLayoutId list_uniform_row_begin(FlListUniformContext* self, u32 index, FlLayoutConfig decoration) {
    FlLayoutId row_id = list_row_layout_id(self->active.current_id, index);
    decoration.sizing = (FlLayoutSizing) { sizing_grow(), sizing_fit() };

    fl_layout_start(row_id);
    fl_layout_configure(decoration);
    return row_id;
}

static void open_fixed_row(const ListUniformFrame* f, u32 index, FlLayoutAlignmentY align_y) {
    FlLayoutId row_id = list_row_layout_id(f->current_id, index);
    fl_layout_start(row_id);
    fl_layout_configure((FlLayoutConfig) {
        .sizing = { sizing_grow(), sizing_fixed(f->current_rows.row_height) },
        .direction = LayoutDirection_LeftToRight,
        .child_alignment = { .x = LayoutAlignmentX_Left, .y = align_y },
    });
}

static void open_body_containers(FlListUniformContext* self, u32 index) {
    ensure_zone_id_prefixes(self);
    ListUniformFrame* f = &self->active;
    ListUniformState* state = f->current_state;
    f32 scroll_x_logical = (f32)(state->scroll_offset_x / (f64)ui_scale_x(self->ui_ctx));
    fl_layout_start(list_row_layout_id(state->body_id_prefix, index));
    fl_layout_configure((FlLayoutConfig) {
        .sizing = { sizing_grow(), sizing_grow() },
        .direction = LayoutDirection_LeftToRight,
        .clip
        = { .horizontal = true, .vertical = true, .manual_scroll = true, .scroll_pos = { -scroll_x_logical, 0.0f } },
    });

    f32 body_w_f32 = (f32)min(f->effective_body_content_logical, (f64)FLT_MAX);
    FlLayoutSizingAxis body_w = f->effective_body_content_logical > 0.0 ? sizing_fixed(body_w_f32) : sizing_grow();
    fl_layout_start(list_row_layout_id(state->body_content_id_prefix, index));
    fl_layout_configure((FlLayoutConfig) {
        .sizing = { body_w, sizing_grow() },
        .direction = LayoutDirection_LeftToRight,
        .child_alignment = { .x = LayoutAlignmentX_Left, .y = f->current_row_align_y },
    });
}

void list_uniform_item_begin(FlListUniformContext* self, u32 index) {
    ListUniformFrame* f = &self->active;
    if (f->current_state == nullptr) {
        return;
    }
    f->current_item_index = index;
    if (f->effective_body_content_logical > 0.0) {
        open_fixed_row(f, index, FlLayoutAlignmentY_Top);
        open_body_containers(self, index);
        f->item_phase = ListUniformItemPhase_PlainHScroll;
        return;
    }
    if (f->current_row_align_y != FlLayoutAlignmentY_Top) {
        open_fixed_row(f, index, f->current_row_align_y);
        f->item_phase = ListUniformItemPhase_Plain;
        return;
    }
    f->item_phase = ListUniformItemPhase_Plain;
    list_uniform_row_begin(self, index, (FlLayoutConfig) { 0 });
}

static FlListUniformZone resolve_zone(bool in_gutter, bool in_body) {
    if (in_gutter) {
        return FlListUniformZone_Gutter;
    }
    return in_body ? FlListUniformZone_Body : FlListUniformZone_None;
}

FlListUniformRowSignal fl_list_uniform_item_begin_split(uint32_t index) {
    FlListUniformContext* self = g_ui_ctx->list_uniform_ctx;
    ListUniformFrame* f = &self->active;
    if (f->current_state == nullptr) {
        return (FlListUniformRowSignal) { 0 };
    }
    f->current_item_index = index;
    ensure_zone_id_prefixes(self);
    ListUniformState* state = f->current_state;

    open_fixed_row(f, index, FlLayoutAlignmentY_Top);
    f->item_phase = ListUniformItemPhase_Split;

    FlListUniformRowSignal out = { 0 };
    if (f->effective_gutter_logical > 0.0f) {
        out.gutter = ui_item_behavior(list_row_layout_id(state->gutter_id_prefix, index), LIST_UNIFORM_ZONE_FLAGS,
                                      (FlWidgetConfig) { 0 });
    }
    out.body = ui_item_behavior(list_row_layout_id(state->body_content_id_prefix, index), LIST_UNIFORM_ZONE_FLAGS,
                                (FlWidgetConfig) { 0 });

    out.hovered_zone = resolve_zone(out.gutter.hovered, out.body.hovered);
    out.clicked_zone = resolve_zone(out.gutter.clicked, out.body.clicked);
    out.double_clicked_zone = resolve_zone(out.gutter.double_clicked, out.body.double_clicked);
    out.right_clicked_zone = resolve_zone(out.gutter.right_clicked, out.body.right_clicked);
    return out;
}

void fl_list_uniform_item_gutter_begin(void) {
    FlListUniformContext* self = g_ui_ctx->list_uniform_ctx;
    ListUniformFrame* f = &self->active;
    if (f->current_state == nullptr || f->item_phase != ListUniformItemPhase_Split) {
        return;
    }
    ensure_zone_id_prefixes(self);
    fl_layout_start(list_row_layout_id(f->current_state->gutter_id_prefix, f->current_item_index));
    fl_layout_configure((FlLayoutConfig) {
        .sizing = { sizing_fixed(f->effective_gutter_logical), sizing_grow() },
        .direction = LayoutDirection_LeftToRight,
        .child_alignment = { .x = LayoutAlignmentX_Left, .y = f->current_row_align_y },
        .clip = { .horizontal = true, .vertical = true, .manual_scroll = true },
    });
    f->item_phase = ListUniformItemPhase_SplitGutter;
}

void fl_list_uniform_item_gutter_end(void) {
    FlListUniformContext* self = g_ui_ctx->list_uniform_ctx;
    if (self->active.item_phase != ListUniformItemPhase_SplitGutter) {
        return;
    }
    fl_layout_end();
    self->active.item_phase = ListUniformItemPhase_Split;
}

void fl_list_uniform_item_body_begin(void) {
    FlListUniformContext* self = g_ui_ctx->list_uniform_ctx;
    ListUniformFrame* f = &self->active;
    if (f->current_state == nullptr || f->item_phase != ListUniformItemPhase_Split) {
        return;
    }
    open_body_containers(self, f->current_item_index);
    f->item_phase = ListUniformItemPhase_SplitBody;
}

void fl_list_uniform_item_body_end(void) {
    FlListUniformContext* self = g_ui_ctx->list_uniform_ctx;
    if (self->active.item_phase != ListUniformItemPhase_SplitBody) {
        return;
    }
    fl_layout_end();
    fl_layout_end();
    self->active.item_phase = ListUniformItemPhase_Split;
}

void list_uniform_item_end(FlListUniformContext* self) {
    ListUniformFrame* f = &self->active;
    if (f->item_phase == ListUniformItemPhase_None) {
        return;
    }
    if (f->item_phase == ListUniformItemPhase_SplitGutter) {
        fl_layout_end();
    } else if (f->item_phase == ListUniformItemPhase_SplitBody || f->item_phase == ListUniformItemPhase_PlainHScroll) {
        fl_layout_end();
        fl_layout_end();
    }
    f->item_phase = ListUniformItemPhase_None;
    fl_layout_end();
}

FlListUniformResult list_uniform_end(FlListUniformContext* self) {
    ListUniformFrame* f = &self->active;
    if (f->current_state == nullptr) {
        return (FlListUniformResult) { 0 };
    }
    if (f->item_phase != ListUniformItemPhase_None) {
        list_uniform_item_end(self);
    }
    if (f->has_rows_clip) {
        fl_layout_end();
        f->has_rows_clip = false;
    }
    scrollbar_update(self);
    fl_layout_end();
    wheel_scope_end(self->ui_ctx);

    FlListUniformResult result = build_uniform_result(self);
    if (self->saved_depth > 0) {
        self->active = self->saved_stack[--self->saved_depth];
    } else {
        self->active = (ListUniformFrame) { 0 };
    }
    return result;
}

f32 list_uniform_content_width(FlListUniformContext* self, FlString id) {
    ListUniformState* state = hashmap_string_get(&self->states, id);
    return state != nullptr ? state->content_width : 0.0f;
}

bool list_uniform_scrollbar_engaged(FlListUniformContext* self, FlString id) {
    ListUniformState* state = hashmap_string_get(&self->states, id);
    return state != nullptr && state->scrollbar_engaged;
}

bool list_uniform_viewport(const FlListUniformContext* self, FlString id, ListViewport* out) {
    (void)self;
    FlElementState state = fl_input_get_element_state(list_container_layout_id(id));
    if (!state.found) {
        return false;
    }
    out->left = state.pos.x;
    out->top = state.pos.y;
    out->right = state.pos.x + state.size.x;
    out->bottom = state.pos.y + state.size.y;
    return true;
}

f64 list_uniform_scroll_offset(FlListUniformContext* self, FlString id) {
    ListUniformState* state = hashmap_string_get(&self->states, id);
    return state != nullptr ? state->scroll_offset : 0.0;
}

void list_uniform_nudge_scroll(FlListUniformContext* self, FlString id, f32 delta_px) {
    ListUniformState* state = hashmap_string_get(&self->states, id);
    if (state == nullptr) {
        return;
    }
    f32 viewport_h = is_measured(state) ? state->viewport_height : state->container_height;
    f64 max_scroll = scroll_max(list_geometry_content_height(state->rows), viewport_h);
    f64 next = clamp(state->scroll_offset + (f64)delta_px, 0.0, max_scroll);
    state->scroll_offset = next;
    state->scroll_target = next; // sticky: begin's smooth-step leaves an offset already at its target untouched
    state->pending_scroll.kind = ListUniformPendingScroll_None;
}

static void queue_pending_scroll(FlString id, ListUniformPendingScroll pending) {
    FlListUniformContext* self = g_ui_ctx->list_uniform_ctx;
    ListUniformState* state = get_or_create_state(self, id);
    ANALYZER_ASSUME_NONNULL(state);
    state->pending_scroll = pending;
}

double fl_list_uniform_scroll_offset(FlString id) {
    FlListUniformContext* self = g_ui_ctx->list_uniform_ctx;
    return list_uniform_scroll_offset(self, id) / (f64)ui_scale_y(self->ui_ctx);
}

void fl_list_uniform_set_scroll_offset(FlString id, double offset) {
    FlListUniformContext* self = g_ui_ctx->list_uniform_ctx;
    ListUniformState* state = get_or_create_state(self, id);
    ANALYZER_ASSUME_NONNULL(state);
    f64 physical = logical_to_physical_scroll(offset, (f64)ui_scale_y(self->ui_ctx));
    state->scroll_offset = physical;
    state->scroll_target = physical;
    state->pending_clamp_target = true;
    state->pending_scroll.kind = ListUniformPendingScroll_None;
}

double fl_list_uniform_scroll_offset_x(FlString id) {
    FlListUniformContext* self = g_ui_ctx->list_uniform_ctx;
    ListUniformState* state = hashmap_string_get(&self->states, id);
    return state != nullptr ? state->scroll_offset_x / (f64)ui_scale_x(self->ui_ctx) : 0.0;
}

void fl_list_uniform_set_scroll_offset_x(FlString id, double offset) {
    FlListUniformContext* self = g_ui_ctx->list_uniform_ctx;
    ListUniformState* state = get_or_create_state(self, id);
    ANALYZER_ASSUME_NONNULL(state);
    f64 physical = logical_to_physical_scroll(offset, (f64)ui_scale_x(self->ui_ctx));
    state->scroll_offset_x = physical;
    state->scroll_target_x = physical;
    state->pending_clamp_target_x = true;
}

void fl_list_uniform_scroll_to_row(FlString id, uint32_t row, FlListUniformAlign align) {
    fl_list_uniform_scroll_to_row_align(id, row, align_enum_to_fraction(align));
}

void fl_list_uniform_scroll_to_row_align(FlString id, uint32_t row, float align) {
    f32 clamped = isfinite(align) ? clamp(align, 0.0f, 1.0f) : 0.0f;
    queue_pending_scroll(id, (ListUniformPendingScroll) {
                                 .kind = ListUniformPendingScroll_Row,
                                 .row = row,
                                 .align_fraction = clamped,
                             });
}

void fl_list_uniform_ensure_visible(FlString id, uint32_t row, float margin) {
    queue_pending_scroll(id, (ListUniformPendingScroll) {
                                 .kind = ListUniformPendingScroll_EnsureVisible,
                                 .row = row,
                                 .margin = margin,
                             });
}

FlListUniformRange fl_list_uniform_begin(FlString id, uint32_t total_count, FlListUniformOpts opts) {
    return list_uniform_begin(g_ui_ctx->list_uniform_ctx, id, total_count, opts);
}

void fl_list_uniform_item_begin(uint32_t index) {
    list_uniform_item_begin(g_ui_ctx->list_uniform_ctx, index);
}

void fl_list_uniform_item_end(void) {
    list_uniform_item_end(g_ui_ctx->list_uniform_ctx);
}

void fl_list_uniform_end(void) {
    (void)list_uniform_end(g_ui_ctx->list_uniform_ctx);
}

FlListUniformResult fl_list_uniform_end_result(void) {
    return list_uniform_end(g_ui_ctx->list_uniform_ctx);
}
