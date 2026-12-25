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

typedef enum ListUniformPendingScrollKind {
    ListUniformPendingScroll_None = 0,
    ListUniformPendingScroll_Row,
    ListUniformPendingScroll_EnsureVisible,
} ListUniformPendingScrollKind;

typedef struct ListUniformPendingScroll {
    ListUniformPendingScrollKind kind;
    u32 row;
    FlListUniformAlign align;
    f32 margin; // Logical pixels (used for EnsureVisible)
} ListUniformPendingScroll;

typedef struct ListUniformState {
    f64 scroll_offset;    // Current scroll position (physical pixels)
    f64 scroll_target;    // Target for smooth scrolling (physical pixels)
    f32 container_width;  // Actual container width from layout (physical pixels)
    f32 container_height; // Actual container height from layout (physical pixels)
    f32 content_width;    // Width rows get (container width minus the scrollbar reserve) from previous frame
    ListRowGeometry rows; // Row Geometry the list was last begun with
    ListUniformPendingScroll pending_scroll;
    bool pending_clamp_target;
    bool scrollbar_engaged;
} ListUniformState;

struct FlListUniformContext {
    FlArena* arena;
    FlUiCtx* ui_ctx;

    hashmap(FlString, ListUniformState) states;

    // Current list being rendered
    FlString current_id;
    ListRowGeometry current_rows;
    FlScrollbarDisplayMode current_scrollbar_mode;
    ListUniformState* current_state;

    u32 visible_start;
    u32 visible_end;

    f32 viewport_height;
    f64 content_height;

    // Current item state (during item_begin/item_end)
    bool in_item;

    // Layout ID for querying container size
    u32 current_layout_id;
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
    ListUniformState new_state = {
        .scroll_offset = 0.0,
        .scroll_target = 0.0,
    };
    return hashmap_string_insert(&self->states, id, new_state);
}

static f64 list_scale_y(const FlUiCtx* ui_ctx) {
    return (f64)ui_scale_or_one(ui_ctx->ui_scale);
}

static bool is_measured(const ListUniformState* state) {
    return state->container_height > 0.0f;
}

static void refresh_measured_viewport(FlListUniformContext* self) {
    ListUniformState* state = self->current_state;
    FlElementState elem = ui_get_element_state_by_id(self->current_layout_id);
    if (!elem.found) {
        return;
    }
    state->container_height = elem.size.y > 0.0f ? elem.size.y : 0.0f;
    state->container_width = elem.size.x > 0.0f ? elem.size.x : 0.0f;
}

static f64 scroll_target_for_row(ListRowGeometry rows, u32 row, FlListUniformAlign align, f64 viewport) {
    f64 row_top = list_geometry_row_top(rows, row);
    f64 row_height = (f64)rows.row_px;
    switch (align) {
        case FlListUniformAlign_Top:
            return row_top;
        case FlListUniformAlign_Center:
            return row_top + row_height * 0.5 - viewport * 0.5;
        case FlListUniformAlign_Bottom:
            return row_top + row_height - viewport;
    }
    return row_top;
}

static bool scroll_target_ensure_visible(const FlListUniformContext* self, u32 row, f64 max_scroll, f64 margin_px,
                                         f64* out_target) {
    f64 current = clamp(self->current_state->scroll_target, 0.0, max_scroll);
    f64 viewport = (f64)self->viewport_height;
    f64 row_top = list_geometry_row_top(self->current_rows, row);
    f64 row_height = (f64)self->current_rows.row_px;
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
    if (pending.kind == ListUniformPendingScroll_Row) {
        *out_target = scroll_target_for_row(self->current_rows, pending.row, pending.align, (f64)self->viewport_height);
        return true;
    }
    f64 margin_logical = (isfinite(pending.margin) && pending.margin > 0.0f) ? (f64)pending.margin : 0.0;
    f64 margin_px = margin_logical * list_scale_y(self->ui_ctx);
    return scroll_target_ensure_visible(self, pending.row, max_scroll, margin_px, out_target);
}

static void apply_pending_scroll(FlListUniformContext* self, f64 max_scroll) {
    ListUniformState* state = self->current_state;
    if (!is_measured(state) || state->pending_scroll.kind == ListUniformPendingScroll_None) {
        return;
    }

    ListUniformPendingScroll pending = state->pending_scroll;
    state->pending_scroll.kind = ListUniformPendingScroll_None;
    if (pending.row >= self->current_rows.count) {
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
    f64 item_top = list_geometry_row_top(self->current_rows, selected);

    // Always position the selected item at 1/3 from the top of the viewport.
    f32 target_position = self->viewport_height * 0.33f;
    f64 target = item_top - (f64)target_position;

    f64 max_scroll = scroll_max(list_geometry_content_height(self->current_rows), self->viewport_height);

    self->current_state->scroll_target = clamp(target, 0.0, max_scroll);
}

static void scroll_by_wheel(FlListUniformContext* self, f64 max_scroll) {
    f32 wheel_y = ui_get_mouse_wheel().y;
    if (wheel_y == 0.0f || !wheel_scope_owns_wheel(self->ui_ctx, self->current_layout_id)) {
        return;
    }
    f32 step = wheel_y * SCROLL_CORE_DEFAULT_WHEEL_SPEED * ui_scale_or_one(self->ui_ctx->ui_scale);
    f64 target = self->current_state->scroll_target - (f64)step;
    self->current_state->scroll_target = clamp(target, 0.0, max_scroll);
}

static void scrollbar_update(FlListUniformContext* self) {
    ListUniformState* state = self->current_state;
    state->scrollbar_engaged = false;
    FlScrollbarDisplayMode mode = self->current_scrollbar_mode;
    if (mode == FlScrollbarDisplayMode_Never) {
        return;
    }

    ScrollExtent extent = {
        .viewport = self->viewport_height,
        .content = self->content_height,
        .bar_strip = ui_scroll_overlay_bar_reserve(),
    };
    f64 max_scroll = scroll_max(extent.content, extent.viewport);
    f32 shown = max_scroll > 0.0 ? (f32)(state->scroll_offset / max_scroll) : 0.0f;
    f32 normalized = shown;

    FlSignal signal = ui_scroll_overlay_bar(self->current_layout_id, mode, extent, &normalized);
    state->scrollbar_engaged = signal.hovered || signal.dragging;
    bool grabbed = signal.dragging || (signal.clicked && signal.hovered);
    if (grabbed && normalized != shown) {
        state->scroll_offset = (f64)normalized * max_scroll;
        state->scroll_target = state->scroll_offset;
        state->pending_scroll.kind = ListUniformPendingScroll_None;
    }
}

static FlListUniformResult build_uniform_result(const FlListUniformContext* self) {
    const ListUniformState* state = self->current_state;
    f64 scale_y = list_scale_y(self->ui_ctx);
    bool measured = is_measured(state);
    FlListUniformResult result = {
        .scroll_offset = state->scroll_offset / scale_y,
        .viewport_measured = measured,
    };

    if (measured) {
        FlVec2 vp = ui_to_logical(self->ui_ctx, state->container_width, state->container_height);
        result.viewport_width = vp.x;
        result.viewport_height = vp.y;

        f64 stride = (f64)(self->current_rows.row_px + self->current_rows.gap_px);
        ScrollRange exact
            = scroll_exact_visible_range(state->scroll_offset, (f64)state->container_height,
                                         (f64)self->current_rows.row_px, stride, self->current_rows.count);
        result.visible_start = exact.start;
        result.visible_end = exact.end;
    }

    return result;
}

ListRowGeometry list_uniform_geometry(const FlUiCtx* ctx, f32 row_height, f32 gap, u32 count) {
    return list_row_geometry(row_height, gap, ctx->ui_scale, count);
}

void list_uniform_begin_update(FlListUniformContext* self) {
    self->viewport_height = self->ui_ctx->layout_height;
}

static f64 resolve_step_max(FlListUniformContext* self, f64 max_scroll) {
    ListUniformState* state = self->current_state;
    if (!state->pending_clamp_target) {
        return max_scroll;
    }
    if (!is_measured(state)) {
        return self->content_height;
    }
    state->scroll_target = clamp(state->scroll_target, 0.0, max_scroll);
    state->pending_clamp_target = false;
    return max_scroll;
}

FlListUniformRange list_uniform_begin_rows(FlListUniformContext* self, FlString id, ListRowGeometry rows,
                                           ListUniformScroll scroll) {
    self->current_id = id;
    self->current_rows = rows;
    self->current_scrollbar_mode = scroll.scrollbar_mode;

    self->current_state = get_or_create_state(self, id);
    ANALYZER_ASSUME_NONNULL(self->current_state);
    self->current_state->rows = rows;

    self->in_item = false;

    FlLayoutId layout_id = list_container_layout_id(id);
    self->current_layout_id = ui_layout_id_to_clay_id(layout_id);
    refresh_measured_viewport(self);

    // Until a height has been measured (first frame), size the viewport to ~5 items.
    f32 container_height = self->current_state->container_height;
    if (container_height <= 0.0f) {
        container_height = list_geometry_span_height(rows, 5);
    }
    self->viewport_height = container_height;

    self->content_height = list_geometry_content_height(rows);
    f64 max_scroll = scroll_max(self->content_height, self->viewport_height);
    scroll_by_wheel(self, max_scroll);
    wheel_scope_begin(self->ui_ctx, self->current_layout_id, max_scroll > 0.0);

    if (scroll.scroll_to != 0 && scroll.scroll_to <= rows.count) {
        update_scroll_for_selection(self, scroll.scroll_to - 1);
    }
    apply_pending_scroll(self, max_scroll);

    f64 step_max = resolve_step_max(self, max_scroll);
    self->current_state->scroll_offset
        = scroll_smooth_step(self->current_state->scroll_offset, self->current_state->scroll_target, step_max,
                             LIST_UNIFORM_SCROLL_SPEED, self->ui_ctx->delta_time);

    ScrollRange visible = list_geometry_visible_rows(rows, self->current_state->scroll_offset, self->viewport_height,
                                                     LIST_UNIFORM_VISIBLE_BUFFER);
    self->visible_start = visible.start;
    self->visible_end = visible.end;

    f64 first_item_top = list_geometry_row_top(rows, self->visible_start);
    FlVec2 scroll_pos = ui_to_logical(self->ui_ctx, 0.0f, (f32)(first_item_top - self->current_state->scroll_offset));

    bool has_bar = scroll.scrollbar_mode != FlScrollbarDisplayMode_Never && max_scroll > 0.0;
    f32 bar_reserve = has_bar ? ui_scroll_overlay_bar_reserve() : 0.0f;
    if (self->current_state->container_width > 0.0f) {
        self->current_state->content_width
            = self->current_state->container_width - ui_scale_and_snap(bar_reserve, self->ui_ctx->ui_scale);
    }

    fl_layout_start(layout_id);
    // Track the container so list_uniform_begin_rows can read its measured rect from item_state next frame.
    ui_track_element(layout_id);
    fl_layout_configure((FlLayoutConfig) {
        .sizing = { sizing_grow(), sizing_grow() },
        .padding = { .right = (u16)bar_reserve },
        .direction = LayoutDirection_TopToBottom,
        .child_gap = rows.gap,
        .clip = { .vertical = true, .manual_scroll = true, .scroll_pos = scroll_pos },
    });

    return (FlListUniformRange) {
        .start = self->visible_start,
        .end = self->visible_end,
        .total = rows.count,
    };
}

FlListUniformRange list_uniform_begin(FlListUniformContext* self, FlString id, u32 total_count,
                                      FlListUniformOpts opts) {
    ListRowGeometry rows = list_uniform_geometry(self->ui_ctx, opts.height_hint, opts.gap, total_count);
    return list_uniform_begin_rows(self, id, rows,
                                   (ListUniformScroll) {
                                       .scroll_to = opts.scroll_to,
                                       .scrollbar_mode = opts.scrollbar_mode,
                                   });
}

FlLayoutId list_uniform_row_begin(FlListUniformContext* self, u32 index, FlLayoutConfig decoration) {
    FlLayoutId row_id = list_row_layout_id(self->current_id, index);
    decoration.sizing = (FlLayoutSizing) { sizing_grow(), sizing_fit() };

    fl_layout_start(row_id);
    fl_layout_configure(decoration);
    return row_id;
}

void list_uniform_item_begin(FlListUniformContext* self, u32 index) {
    self->in_item = true;
    list_uniform_row_begin(self, index, (FlLayoutConfig) { 0 });
}

void list_uniform_item_end(FlListUniformContext* self) {
    if (!self->in_item) {
        return;
    }
    self->in_item = false;
    fl_layout_end();
}

FlListUniformResult list_uniform_end(FlListUniformContext* self) {
    scrollbar_update(self);
    fl_layout_end();
    wheel_scope_end(self->ui_ctx);

    return build_uniform_result(self);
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
    FlElementState state = ui_get_element_state(list_container_layout_id(id));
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
    f64 max_scroll = scroll_max(list_geometry_content_height(state->rows), state->container_height);
    f64 next = clamp(state->scroll_offset + (f64)delta_px, 0.0, max_scroll);
    state->scroll_offset = next;
    state->scroll_target = next; // sticky: begin's smooth-step leaves an offset already at its target untouched
    state->pending_scroll.kind = ListUniformPendingScroll_None;
}

double fl_list_uniform_scroll_offset(FlString id) {
    FlListUniformContext* self = g_ui_ctx->list_uniform_ctx;
    return list_uniform_scroll_offset(self, id) / list_scale_y(self->ui_ctx);
}

void fl_list_uniform_set_scroll_offset(FlString id, double offset) {
    FlListUniformContext* self = g_ui_ctx->list_uniform_ctx;
    ListUniformState* state = get_or_create_state(self, id);
    ANALYZER_ASSUME_NONNULL(state);
    f64 clamped = (isfinite(offset) && offset > 0.0) ? offset : 0.0;
    f64 physical = clamped * list_scale_y(self->ui_ctx);
    if (!isfinite(physical)) {
        physical = DBL_MAX;
    }
    state->scroll_offset = physical;
    state->scroll_target = physical;
    state->pending_clamp_target = true;
    state->pending_scroll.kind = ListUniformPendingScroll_None;
}

void fl_list_uniform_scroll_to_row(FlString id, uint32_t row, FlListUniformAlign align) {
    FlListUniformContext* self = g_ui_ctx->list_uniform_ctx;
    ListUniformState* state = get_or_create_state(self, id);
    ANALYZER_ASSUME_NONNULL(state);
    state->pending_scroll = (ListUniformPendingScroll) {
        .kind = ListUniformPendingScroll_Row,
        .row = row,
        .align = align,
    };
}

void fl_list_uniform_ensure_visible(FlString id, uint32_t row, float margin) {
    FlListUniformContext* self = g_ui_ctx->list_uniform_ctx;
    ListUniformState* state = get_or_create_state(self, id);
    ANALYZER_ASSUME_NONNULL(state);
    state->pending_scroll = (ListUniformPendingScroll) {
        .kind = ListUniformPendingScroll_EnsureVisible,
        .row = row,
        .margin = margin,
    };
}
