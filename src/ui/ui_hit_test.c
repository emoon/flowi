// Hit testing: per-frame refresh of the interactive item registry from the resolved layout.
//
// Only ids already present in UiShared.item_state are touched (ui_item_behavior creates them), so text, images
// and other non-interactive elements never enter hit testing. Clip rects come from the render command stream's
// scissor pairs and, for tracked elements that emit no render command, from Clay's resolved layout clip bounds.

#include "ui_hit_test.h"
#include "animation.h"
#include <core/hashmap.h>
#include <core/math.h>
#include <core/types.h>
#include <math.h>

typedef struct HitAnimRates {
    f32 hover;
    f32 press;
    f32 focus;
} HitAnimRates;

typedef struct HitWinner {
    u32 id;
    i32 root_index;
    i32 element_index;
} HitWinner;

typedef struct HitPassState {
    u64 pass;
    HitAnimRates rates;
    HitWinner hot;
    HitWinner hot_scroll;
} HitPassState;

static void update_item_animations(ItemState* item, HitAnimRates rates) {
    if (item->flags & FlItemFlags_hot_animation) {
        const f32 target = item->state.hot ? 1.0f : 0.0f;
        item->state.hot_t = anim_exp_toward(item->state.hot_t, target, rates.hover);
    }

    if (item->flags & FlItemFlags_active_animation) {
        const f32 target = item->state.active ? 1.0f : 0.0f;
        item->state.active_t = anim_exp_toward(item->state.active_t, target, rates.press);
    }

    if (item->flags & FlItemFlags_focus_animation) {
        const f32 target = item->state.focused ? 1.0f : 0.0f;
        item->state.focused_t = anim_exp_toward(item->state.focused_t, target, rates.focus);
    }
}

static bool ui_point_in_rect(Vec2 point, Vec2 min, Vec2 max) {
    return point.x >= min.x && point.x <= max.x && point.y >= min.y && point.y <= max.y;
}

// The scissor rect in force where a render command was emitted: the intersection of every clip container that
// encloses it. Unbounded when no scissor is open around the command.

typedef struct HitClip {
    float min_x;
    float min_y;
    float max_x;
    float max_y;
} HitClip;

#define HIT_CLIP_UNBOUNDED ((HitClip) { -INFINITY, -INFINITY, INFINITY, INFINITY })
// Maximum clip container nesting the hit-test walk tracks.
#define UI_HIT_CLIP_STACK_MAX 32

bool ui_item_hit_contains(const ItemState* item, Vec2 point) {
    return ui_point_in_rect(point, item->hit_min, item->hit_max);
}

bool ui_hit_test_occluded(const FlUiCtx* ctx, i32 hit_layer, Vec2 point) {
    if (hit_layer < 0) {
        return false;
    }
    for_count(i, ctx->capture_layer_count) {
        const HitCaptureLayer* layer = &ctx->capture_layers[i];
        if (layer->root_index > hit_layer
            && ui_point_in_rect(point, (Vec2) { layer->min_x, layer->min_y }, (Vec2) { layer->max_x, layer->max_y })) {
            return true;
        }
    }
    return false;
}

static void capture_layers_snapshot(FlUiCtx* self) {
    fl_arena_rewind(self->capture_arena);
    self->capture_layers = nullptr;
    self->capture_layer_count = 0;

    const i32 count = Clay_CollectPointerCaptureLayers(nullptr, 0);
    if (count <= 0) {
        return;
    }

    Clay_PointerCaptureLayer* raw = arena_alloc_array(self->capture_arena, Clay_PointerCaptureLayer, (u64)count);
    const i32 written = Clay_CollectPointerCaptureLayers(raw, count);
    HitCaptureLayer* out = arena_alloc_array(self->capture_arena, HitCaptureLayer, (u64)written);
    for_count(i, written) {
        out[i] = (HitCaptureLayer) {
            .root_index = raw[i].rootIndex,
            .min_x = raw[i].bounds.x,
            .min_y = raw[i].bounds.y,
            .max_x = raw[i].bounds.x + raw[i].bounds.width,
            .max_y = raw[i].bounds.y + raw[i].bounds.height,
        };
    }
    self->capture_layers = out;
    self->capture_layer_count = (u32)written;
}

static void item_set_geometry(FlUiCtx* self, ItemState* item, const Clay_BoundingBox* box, HitClip clip) {
    item->state.pos.x = box->x;
    item->state.pos.y = box->y;
    item->state.size.x = box->width;
    item->state.size.y = box->height;
    item->state.found = 1;

    // What survives the clip chain, which is also what the screen test below is applied to: an element cut away
    // entirely by an ancestor is not visible, wherever its own rect happens to sit.
    const float left = fmaxf(item->state.pos.x, clip.min_x);
    const float top = fmaxf(item->state.pos.y, clip.min_y);
    const float right = fminf(item->state.pos.x + item->state.size.x, clip.max_x);
    const float bottom = fminf(item->state.pos.y + item->state.size.y, clip.max_y);
    const bool has_area = right > left && bottom > top;
    const bool off_screen = right < 0 || left > self->layout_width || bottom < 0 || top > self->layout_height;
    item->state.visible = (has_area && !off_screen) ? 1 : 0;

    if (has_area) {
        item->hit_min = (Vec2) { left, top };
        item->hit_max = (Vec2) { right, bottom };
    } else {
        item->hit_min = (Vec2) { 1.0f, 1.0f };
        item->hit_max = (Vec2) { 0.0f, 0.0f };
    }
}

// While something is active, only that item may become hot.
static bool item_may_become_hot(const FlUiCtx* self, u32 id) {
    return self->active_id == 0 || self->active_id == id;
}

static bool item_takes_hover(const FlUiCtx* self, const ItemState* item, u32 id, Vec2 mouse) {
    if (!item_may_become_hot(self, id) || !ui_item_hit_contains(item, mouse)) {
        return false;
    }
    return !ui_hit_test_occluded(self, item->hit_layer, mouse);
}

typedef struct HitItemTarget {
    u32 id;
    Clay_BoundingBox box;
    HitClip clip;
    i32 root_index;
    i32 element_index;
} HitItemTarget;

static bool hit_winner_wins(HitWinner current, i32 root_index, i32 element_index) {
    return current.id == 0 || root_index > current.root_index
           || (root_index == current.root_index && element_index >= current.element_index);
}

static void hit_winner_record(HitWinner* winner, u32 id, i32 root_index, i32 element_index) {
    if (hit_winner_wins(*winner, root_index, element_index)) {
        *winner = (HitWinner) { .id = id, .root_index = root_index, .element_index = element_index };
    }
}

static void item_set_interaction(const FlUiCtx* self, ItemState* item, const HitItemTarget* target,
                                 HitPassState* state) {
    const Vec2 mouse = { self->input_state.mouse.x, self->input_state.mouse.y };
    if (item_takes_hover(self, item, target->id, mouse)) {
        hit_winner_record(&state->hot, target->id, target->root_index, target->element_index);
        if (item->flags & FlItemFlags_scroll_target) {
            hit_winner_record(&state->hot_scroll, target->id, target->root_index, target->element_index);
        }
    }

    item->state.hot = (self->hot_id == target->id) ? 1 : 0;
    item->state.active = (self->active_id == target->id) ? 1 : 0;

    item->was_focused = item->state.focused;
    item->state.focused = (self->focused_id == target->id) ? 1 : 0;
}

static void item_update_resolved(FlUiCtx* self, ItemState* item, const HitItemTarget* target, HitPassState* state) {
    item->hit_pass = state->pass;
    item->frame = self->shared->item_epoch;
    item->hit_layer = target->root_index;
    item->hit_element_index = target->element_index;
    item_set_geometry(self, item, &target->box, target->clip);
    item_set_interaction(self, item, target, state);
    update_item_animations(item, state->rates);
}

static void item_state_update(FlUiCtx* self, const Clay_RenderCommand* command, HitClip clip, HitPassState* state) {
    // Only items explicitly created as interactive (e.g. by ui_item_behavior) have an entry; skipping the rest
    // keeps text, images and other non-interactive elements out of hit testing.
    ItemState* item = hashmap_get(&self->shared->item_state, command->id);

    // Clay gives an element's background, image, border and clip commands the same id; the first one seen
    // carries the clip the element sits under.
    if (item == nullptr || item->hit_pass == state->pass) {
        return;
    }

    const Clay_ElementHitInfo info = Clay_GetElementHitInfo(command->id);
    const HitItemTarget target = {
        .id = command->id,
        .box = command->boundingBox,
        .clip = clip,
        .root_index = info.rootIndex,
        .element_index = info.elementIndex,
    };
    item_update_resolved(self, item, &target, state);
}

static HitClip hit_clip_from_info(const Clay_ElementHitInfo* info) {
    if (!info->clipped) {
        return HIT_CLIP_UNBOUNDED;
    }
    return (HitClip) {
        .min_x = info->clipBounds.x,
        .min_y = info->clipBounds.y,
        .max_x = info->clipBounds.x + info->clipBounds.width,
        .max_y = info->clipBounds.y + info->clipBounds.height,
    };
}

static void clear_offscreen_item(const FlUiCtx* self, ItemState* item, u32 id, HitAnimRates rates) {
    item->state.found = 0;
    item->state.visible = 0;
    item->state.hot = 0;
    item->state.active = (self->active_id == id) ? 1 : 0;
    item->was_focused = item->state.focused;
    item->state.focused = (self->focused_id == id) ? 1 : 0;
    item->hit_min = (Vec2) { 1.0f, 1.0f };
    item->hit_max = (Vec2) { 0.0f, 0.0f };
    update_item_animations(item, rates);
}

static void update_unemitted_items(FlUiCtx* self, HitPassState* state) {
    for_each_hashmap(&self->shared->item_state, key, item) {
        if (item->hit_pass == state->pass) {
            continue;
        }
        const Clay_ElementHitInfo info = Clay_GetElementHitInfo(*key);
        if (!info.found) {
            continue;
        }
        if (info.offscreen) {
            clear_offscreen_item(self, item, *key, state->rates);
            continue;
        }
        const HitItemTarget target = {
            .id = *key,
            .box = info.boundingBox,
            .clip = hit_clip_from_info(&info),
            .root_index = info.rootIndex,
            .element_index = info.elementIndex,
        };
        item_update_resolved(self, item, &target, state);
    }
}

typedef struct HitClipStack {
    HitClip entries[UI_HIT_CLIP_STACK_MAX];
    int depth;
    // Pushes dropped at capacity, matched against their pops.
    int ignored_pushes;
} HitClipStack;

static HitClip hit_clip_current(const HitClipStack* stack) {
    return stack->depth > 0 ? stack->entries[stack->depth - 1] : HIT_CLIP_UNBOUNDED;
}

static void hit_clip_pop(HitClipStack* stack) {
    if (stack->ignored_pushes > 0) {
        stack->ignored_pushes--;
    } else if (stack->depth > 0) {
        stack->depth--;
    }
}

static void hit_clip_push(HitClipStack* stack, HitClip clip, Clay_BoundingBox box) {
    if (stack->depth >= UI_HIT_CLIP_STACK_MAX) {
        stack->ignored_pushes++;
        return;
    }
    stack->entries[stack->depth++] = (HitClip) {
        .min_x = fmaxf(clip.min_x, box.x),
        .min_y = fmaxf(clip.min_y, box.y),
        .max_x = fminf(clip.max_x, box.x + box.width),
        .max_y = fminf(clip.max_y, box.y + box.height),
    };
}

// Overlay markers carry the element's id and no geometry; the element's own commands follow them.
static bool is_overlay_marker(Clay_RenderCommandType type) {
    return type == CLAY_RENDER_COMMAND_TYPE_OVERLAY_COLOR_START || type == CLAY_RENDER_COMMAND_TYPE_OVERLAY_COLOR_END;
}

void ui_hit_test_frame(FlUiCtx* self, Clay_RenderCommandArray commands, float dt) {
    HitPassState state = {
        .pass = ++self->shared->hit_test_pass,
        .rates = {
            .hover = anim_exp_ease_out_rate(ANIM_SPEED_HOVER, dt),
            .press = anim_exp_ease_out_rate(ANIM_SPEED_PRESS, dt),
            .focus = anim_exp_ease_out_rate(ANIM_SPEED_FOCUS, dt),
        },
        .hot = { 0, -1, -1 },
        .hot_scroll = { 0, -1, -1 },
    };
    capture_layers_snapshot(self);

    // Commands carry each element's full bounding box, not its clipped rect.
    HitClipStack clips = { 0 };

    for_count(i, commands.length) {
        const Clay_RenderCommand* command = Clay_RenderCommandArray_Get(&commands, i);

        // A scissor-end command carries a zeroed bounding box and a derived id, so there is nothing to hit-test.
        if (command->commandType == CLAY_RENDER_COMMAND_TYPE_SCISSOR_END) {
            hit_clip_pop(&clips);
            continue;
        }

        if (is_overlay_marker(command->commandType)) {
            continue;
        }

        const HitClip clip = hit_clip_current(&clips);
        item_state_update(self, command, clip, &state);

        // A clip element's scissor-start carries the element's own id and box; for an element with no background
        // it is the only command it gets.
        if (command->commandType == CLAY_RENDER_COMMAND_TYPE_SCISSOR_START) {
            hit_clip_push(&clips, clip, command->boundingBox);
        }
    }

    update_unemitted_items(self, &state);
    self->last_hit_test_pass = state.pass;
    self->hot_state_id = self->hot_id;
    self->next_hot_id = state.hot.id;
    self->next_hot_scroll_target_id = state.hot_scroll.id;
}

static bool item_matches_hit_query(const FlUiCtx* self, const ItemState* item, u32 id, Vec2 point,
                                   bool scroll_target_only) {
    if (item->hit_pass != self->last_hit_test_pass || !item->state.found) {
        return false;
    }
    if (scroll_target_only && !(item->flags & FlItemFlags_scroll_target)) {
        return false;
    }
    return item_takes_hover(self, item, id, point);
}

static u32 top_item_at(const FlUiCtx* self, Vec2 point, bool scroll_target_only) {
    if (self->last_hit_test_pass == 0) {
        return 0;
    }
    HitWinner winner = { 0, -1, -1 };
    for_each_hashmap(&self->shared->item_state, key, item) {
        if (item_matches_hit_query(self, item, *key, point, scroll_target_only)) {
            hit_winner_record(&winner, *key, item->hit_layer, item->hit_element_index);
        }
    }
    return winner.id;
}

u32 ui_hit_test_top_item_at(const FlUiCtx* self, Vec2 point) {
    return top_item_at(self, point, false);
}

u32 ui_hit_test_top_scroll_target_at(const FlUiCtx* self, Vec2 point) {
    return top_item_at(self, point, true);
}
