#include "ui.h"
#include "animation.h"
#include "app/app.h"
#include <core/arena.h>
#include <platform/clipboard.h>
#include <platform/input_types.h>
#include <core/core.h>
#include <core/math.h>
#include <core/log.h>
#include <core/perf_scope.h>
#include <core/sprintf.h>
#include <core/string.h>
#include "external/clay/clay.h"
#include "font_cache.h"
// api_gen direct API: prototypes for the fl_<domain>_* bodies defined in this file (a body whose
// signature drifts from its prototype fails to compile) and the lowercase formatting API.
#include <flowi/ui/background.h>
#include <flowi/ui/button.h>
#include <flowi/ui/clipboard.h>
#include <flowi/ui/cursor.h>
#include <flowi/ui/focused.h>
#include <flowi/ui/font.h>
#include <flowi/ui/format.h>
#include <flowi/ui/frame.h>
#include <flowi/ui/icon.h>
#include <flowi/ui/image.h>
#include <flowi/ui/item_behavior.h>
#include <flowi/ui/list_clipper.h>
#include <flowi/ui/modal.h>
#include <flowi/ui/painter.h>
#include <flowi/ui/slider.h>
#include <flowi/ui/spacer.h>
#include <flowi/ui/theme.h>
#include <flowi/ui/text.h>
#include <flowi/ui/text_input.h>
#include <flowi/ui/ui_floating.h>
#include <flowi/ui/ui_input.h>
#include <flowi/ui/ui_layout.h>
#include <flowi/ui/ui_list.h>
#include <flowi/ui/ui_menu.h>
#include <flowi/ui/ui_scroll.h>
#include <flowi/ui/ui_selection.h>
#include <core/hashmap.h>
#include "image/image.h"
#include "image/image_registry.h"
#include "input_actions.h"
#include "layout.h"
#include "wheel_scope.h"
#include "scroll_core.h"
#include "list/list_uniform.h"
#include "localization.h"
#include "pixel_snap.h"
#include "clay_to_render_ir.h"
#include "dock/dock_shared.h"
#include "dock/dock_workspace.h"
#include "painter.h"
#include <ui/render_backend.h>
#include "render_ir.h"
#include "ui_hit_test.h"
#include "list/ui_list.h"
#include "ui_tree.h"
#include "menu/ui_menu.h"
#include "menu/ui_menu_core.h"
#include "ui_navigation.h"
#include "ui_popup.h"
#include "ui_private.h"
#include "ui_scroll.h"
#include "ui_text_input.h"
#include "ui_tokens.h"
#include "ui_variant_helpers.h"
#include "ui_widget_internal.h"
#include "ui_virtual_keyboard.h"
#include <vfs/vfs.h>
#include <ui/ui_theme.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

// The process-global UI context: non-null between ui_create and ui_destroy. Nothing else checks it.
FlUiCtx* g_ui_ctx;
static thread_local FlUiCtx* s_thread_open_ctx = nullptr;
static _Atomic u64 s_next_frame_epoch = 1;
static _Atomic u32 s_next_frame_tag = 1;

static bool is_ascii_quick(const char* data, i32 len) {
    for (i32 i = 0; i < len; i++) {
        if ((u8)data[i] >= 0x80) {
            return false;
        }
    }
    return true;
}

// Clay's measure callback. The width includes the run's glyph gaps (n-1) plus one trailing letterSpacing: Clay
// subtracts one letterSpacing from the unwrapped width of every text element, so a single-word run's element
// comes out exactly as wide as the glyphs are painted. Wrapped multi-word text keeps Clay's own word-gap rule
// (each word and each space is measured with that trailing gap), so a tracked wrapped run can lay out wider
// than it paints.
static Clay_Dimensions measure_text_function(Clay_StringSlice text, Clay_TextElementConfig* config, void* user_data) {
    FlUiCtx* ctx = (FlUiCtx*)user_data;

    if (!ctx->shared->font_cache) {
        return (Clay_Dimensions) { 0, 0 };
    }

    // Clay_StringSlice carries no is_ascii flag, so scan for it here.
    FlString our_string = {
        .data = text.chars,
        .length = text.length,
        .is_ascii = is_ascii_quick(text.chars, text.length),
    };

    FlTextMetrics m
        = font_cache_measure_text(ctx->shared->font_cache, our_string,
                                  (FlTextStyle) { .font_id = config->fontId,
                                                  .font_size = (float)font_cache_quantize_size((u16)config->fontSize),
                                                  .letter_spacing = (float)config->letterSpacing });

    if (m.height == 0.0f) {
        return (Clay_Dimensions) { 0, 0 };
    }

    return (Clay_Dimensions) { m.width + (float)config->letterSpacing, m.height };
}

// Clay returns a safe default after invoking this, so a release build can carry the frame to completion.
static void handle_clay_errors(Clay_ErrorData errorData) {
    FlUiCtx* ctx = (FlUiCtx*)errorData.userData;
    if (ctx) {
        ctx->clay_error_count++;
    }
    // Clay resets its own once-per-error latch in Clay_BeginLayout, so a persistent error reports every frame.
    static bool logged = false;
    if (!logged) {
        logged = true;
        log_error("Clay layout error (type %d): %.*s", (int)errorData.errorType, (int)errorData.errorText.length,
                  errorData.errorText.chars);
    }
    FL_ASSERT(false);
}

static bool clay_limit_in_range(u32 value, u32 min_val, u32 max_val, const char* name) {
    if (value < min_val) {
        log_error("ui: %s %u is below minimum %u", name, value, min_val);
        return false;
    }
    if (value > max_val) {
        log_error("ui: %s %u exceeds limit %u", name, value, max_val);
        return false;
    }
    return true;
}

bool ui_shared_set_clay_limits(UiShared* shared, u32 max_elements, u32 max_text_cache_words) {
    u32 resolved_elements = max_elements ? max_elements : UI_DEFAULT_CLAY_MAX_ELEMENTS;
    if (!clay_limit_in_range(resolved_elements, UI_MIN_CLAY_ELEMENTS, UI_MAX_CLAY_ELEMENTS, "max_elements")) {
        return false;
    }
    u32 resolved_words = max_text_cache_words ? max_text_cache_words : resolved_elements * 2u;
    if (!clay_limit_in_range(resolved_words, UI_MIN_CLAY_TEXT_CACHE_WORDS, UI_MAX_CLAY_TEXT_CACHE_WORDS,
                             "max_text_cache_words")) {
        return false;
    }
    shared->clay_max_elements = resolved_elements;
    shared->clay_max_text_cache_words = resolved_words;
    return true;
}

// Bring up the app-level shared resource tier: one per app, handed to each window's ui_create. The
// host-constructed backend's vtable is copied in.
UiShared* ui_shared_create(FlArena* arena, FlRenderBackend* backend) {
    FL_VALIDATE_RET(backend != nullptr, nullptr);
    UiShared* shared = arena_alloc_zero(arena, UiShared);
    shared->renderer = *backend;
    shared->clay_max_elements = UI_DEFAULT_CLAY_MAX_ELEMENTS;
    shared->clay_max_text_cache_words = UI_DEFAULT_CLAY_MAX_ELEMENTS * 2u;
    // The backend-agnostic readiness registry: the single source of image readiness/dimensions, fed by each
    // backend's realization ack. It holds no pixels; the SW realized-pixel pool belongs to the SW backend.
    shared->image_registry = image_registry_new(arena);
    // Base theme is injected by the host after loading (ui_set_theme); nullptr falls through to the default.
    shared->theme_colors = nullptr;

    // Persistent id-keyed widget-state store: keyed by the location-independent clay hashed id, allocated
    // from the shared arena so it outlives any single window and survives a Detachable Panel promote/demote.
    hashmap_new(&shared->item_state, arena, 256);
    hashmap_new(&shared->scroll_states, arena, 64);
    hashmap_new(&shared->widget_scroll_map, arena, 128);
    hashmap_new(&shared->wheel_scopes, arena, 64);

    // App-global docking state: the workspace registry (entry 0 is the default/main workspace),
    // the injected host seam, and the deferred promote queue. Owns the workspaces' arenas.
    shared->dock = dock_shared_create();

#ifndef NDEBUG
    // The duplicate-id tracker is app-global: one id space across every window, cleared each frame
    // and populated as each window's subtree is laid out.
    hashmap_new(&shared->debug_id_tracker, arena, 256);
#endif
    return shared;
}

void ui_shared_destroy(UiShared* shared) {
    if (!shared) {
        return;
    }

    if (shared->image_registry) {
        image_registry_destroy(shared->image_registry);
        shared->image_registry = nullptr;
    }

    // Tears down every registry workspace's tree and arenas.
    if (shared->dock) {
        dock_shared_destroy(shared->dock);
        shared->dock = nullptr;
    }

    localization_destroy(shared->localization);
    shared->localization = nullptr;
}

// Clears Clay's current context before configuring limits, then initializes this window's context as current.
static void init_clay_context(FlUiCtx* ctx, FlArena* arena, u32 max_elements, u32 max_words) {
    Clay_SetCurrentContext(nullptr);
    Clay_SetMaxElementCount((i32)max_elements);
    Clay_SetMaxMeasureTextCacheWordCount((i32)max_words);

    u32 clay_mem_size = Clay_MinMemorySize();
    Clay_Arena clay_arena
        = Clay_CreateArenaWithCapacityAndMemory(clay_mem_size, arena_alloc_array(arena, u8, clay_mem_size));

    ctx->clay_ctx = Clay_Initialize(clay_arena, (Clay_Dimensions) { ctx->layout_width, ctx->layout_height },
                                    (Clay_ErrorHandler) { handle_clay_errors, ctx });
    Clay_SetMeasureTextFunction(measure_text_function, ctx);
}

FlUiCtx* ui_create(FlArena* arena, UiShared* shared) {
    FL_VALIDATE_RET(shared != nullptr, nullptr);
    FlUiCtx* ctx = arena_alloc_zero(arena, FlUiCtx);
    ctx->persistant = arena;
    ctx->render_frame_allocator = arena_new();
    ctx->render_frame_allocator_state = arena_new();
    ctx->capture_arena = arena_new();
#ifdef FLOWI_UI_INSPECTOR
    ctx->render_command_arena = arena_new();
#endif
    ctx->shared = shared;
    // Bind this window to the default dock workspace (registry entry 0); a promoted window is rebound to its own
    // workspace at materialization.
    ctx->dock_workspace = dock_shared_default(shared->dock);
    ctx->painter = painter_create(arena);

    ctx->scroll_area_stack = arena_alloc_array(arena, ScrollAreaStackEntry, SCROLL_AREA_STACK_MAX_DEPTH);
    ctx->scroll_area_stack_depth = 0;

    ui_actions_init(ctx);

    ctx->physical_keyboard_available = true;
    ctx->active_virtual_keyboard = nullptr;
    ctx->vk_target_text_input = nullptr;
    ctx->vk_arena = arena_new();

    ctx->layout_width = 1920.0f;
    ctx->layout_height = 1080.0f;

    ctx->global_alpha = 255;

    background_controller_init(&ctx->background);

    // Identity scale until the app pushes an absolute pair via ui_set_scale.
    ctx->ui_scale = 1.0f;
    ctx->text_scale = 1.0f;
    ctx->pixel_aspect = 1.0f;

    // Cursor starts visible (zero-init leaves requested_cursor at the arrow, the per-frame default).
    ctx->cursor_visible = true;

    ui_input_state_init(&ctx->input_state);
    // OS-focused until a focus-lost event says otherwise.
    ctx->input_state.window_focused = true;

    init_clay_context(ctx, arena, shared->clay_max_elements, shared->clay_max_text_cache_words);

    // g_ui_ctx and Clay's current context always name the same window; ui_make_current / ui_destroy swap and
    // clear them as a pair.
    g_ui_ctx = ctx;
    s_thread_open_ctx = nullptr;

    ctx->list_uniform_ctx = list_uniform_create(arena);

    ctx->ui_list_ctx = ui_list_create(arena);
    ctx->ui_tree_ctx = ui_tree_create(arena, ctx->ui_list_ctx);

    return ctx;
}

static void destroy_arena_and_clear(FlArena** arena) {
    if (*arena) {
        fl_arena_destroy(*arena);
        *arena = nullptr;
    }
}

static void destroy_frame_arenas(FlUiCtx* ctx) {
    destroy_arena_and_clear(&ctx->render_frame_allocator);
    destroy_arena_and_clear(&ctx->render_frame_allocator_state);
    destroy_arena_and_clear(&ctx->capture_arena);
    ctx->capture_layers = nullptr;
    ctx->capture_layer_count = 0;
    destroy_arena_and_clear(&ctx->vk_arena);

#ifdef FLOWI_UI_INSPECTOR
    if (ctx->render_command_arena) {
        destroy_arena_and_clear(&ctx->render_command_arena);
        ctx->last_render_commands = nullptr;
        ctx->last_render_command_count = 0;
    }
#endif
}

// Cleared as a pair, matching ui_create and ui_make_current. Clay_MinMemorySize and Clay_Initialize both read
// the current context, so leaving it dangling at this context's freed arena would fault the next ui_create.
static void unbind_context(FlUiCtx* ctx) {
    if (Clay_GetCurrentContext() == ctx->clay_ctx) {
        Clay_SetCurrentContext(nullptr);
    }
    if (g_ui_ctx == ctx) {
        g_ui_ctx = nullptr;
    }
    if (s_thread_open_ctx == ctx) {
        s_thread_open_ctx = nullptr;
    }
}

void ui_destroy(FlUiCtx* ctx) {
    ui_virtual_keyboard_detach_target(ctx, ctx->vk_target_text_input);
    ui_drag_int_teardown(ctx);

    if (ctx->list_uniform_ctx) {
        list_uniform_destroy(ctx->list_uniform_ctx);
        ctx->list_uniform_ctx = nullptr;
    }

    viewport3d_release_owner(ctx);

    painter_destroy(ctx->painter);
    ctx->painter = nullptr;

    destroy_frame_arenas(ctx);
    unbind_context(ctx);

    // ctx itself lives in the caller's persistent arena; font_cache is owned by the application.
}

// Select ctx as the active window context: swap both the core singleton and Clay's current layout
// context so layout/input/render-command emission all target this window's tree. Called before a window emits.
void ui_make_current(FlUiCtx* ctx) {
    g_ui_ctx = ctx;
    s_thread_open_ctx = ctx->frame_open ? ctx : nullptr;
    Clay_SetCurrentContext(ctx->clay_ctx);
}

void ui_set_surface(FlUiCtx* ctx, FlSurface* surface) {
    ctx->surface = surface;
}

void ui_set_font_cache(FlUiCtx* ctx, struct FlFontCache* font_cache) {
    ctx->shared->font_cache = font_cache;

    // The backend rebinds and drops any realization tied to the previous cache.
    if (ctx->shared->renderer.set_font_cache) {
        ctx->shared->renderer.set_font_cache(ctx->shared->renderer.user_data, font_cache);
    }
}

void ui_set_theme(FlUiCtx* ctx, const struct FlThemeColors* colors) {

    ctx->shared->theme_colors = colors;
}

// Standard toolkit-chrome icons, indexed by FlIcon: VFS path + square render size in pixels.
static const struct {
    FlString path;
    u16 size;
} ICON_TABLE[FlIcon_Count] = {
    [FlIcon_Checkmark] = { FL_S_("images/icons/checkmark.svg"), 18 },        // fits checkbox inner size
    [FlIcon_ChevronDown] = { FL_S_("images/icons/chevron-down.svg"), 16 },   // for dropdowns and expanded headers
    [FlIcon_Warning] = { FL_S_("images/icons/warning.svg"), 18 },            // error states
    [FlIcon_ChevronRight] = { FL_S_("images/icons/chevron-right.svg"), 16 }, // for collapsed headers
};

void fl_icon_load(FlVfsMount* mount) {
    if (!mount) {
        return;
    }

    for_count(i, FlIcon_Count) {
        g_ui_ctx->shared->icons[i] = fl_image_load_mount(
            mount, ICON_TABLE[i].path,
            (FlImageLoadOptions) { .target_width = ICON_TABLE[i].size, .target_height = ICON_TABLE[i].size });
    }
}

FlImageHandle fl_icon_get(FlIcon icon) {
    if ((unsigned)icon >= FlIcon_Count) {
        return FL_IMAGE_HANDLE_INVALID;
    }
    return (FlImageHandle)g_ui_ctx->shared->icons[icon];
}

void fl_theme_update(const FlThemeColors* colors) {
    ui_set_theme(g_ui_ctx, colors);
}

const FlThemeColors* fl_theme_colors(void) {
    return ui_get_theme_colors(g_ui_ctx);
}

uint32_t fl_focused_id(void) {
    return g_ui_ctx->focused_id;
}

// Install (or clear) the app's UI feedback hook. One hook serves every window.
void fl_ui_set_feedback_hook(FlUiFeedbackCallback cb, void* user_data) {
    g_ui_ctx->shared->feedback_hook = cb;
    g_ui_ctx->shared->feedback_user_data = user_data;
}

// The bottom of the theme resolution stack: the host-injected colors, or the built-in default.
static const FlThemeColors* ui_theme_base_colors(const FlUiCtx* ctx) {
    if (!ctx->shared->theme_colors) {
        static const FlThemeColors default_colors = {
            .interactive.base = FL_THEME_DEFAULT_INTERACTIVE_BASE,
            .interactive.hover = FL_THEME_DEFAULT_INTERACTIVE_HOVER,
            .interactive.press = FL_THEME_DEFAULT_INTERACTIVE_PRESS,
            .interactive.focus = FL_THEME_DEFAULT_INTERACTIVE_FOCUS,
            .interactive.disabled = FL_THEME_DEFAULT_INTERACTIVE_DISABLED,
            .surface.base = FL_THEME_DEFAULT_SURFACE_BASE,
            .surface.elevated = FL_THEME_DEFAULT_SURFACE_ELEVATED,
            .surface.overlay = FL_THEME_DEFAULT_SURFACE_OVERLAY,
            .surface.selected = FL_THEME_DEFAULT_SURFACE_SELECTED,
            .border.default_color = FL_THEME_DEFAULT_BORDER_DEFAULT,
            .border.focus = FL_THEME_DEFAULT_BORDER_FOCUS,
            .border.separator = FL_THEME_DEFAULT_BORDER_SEPARATOR,
            .text.primary = FL_THEME_DEFAULT_TEXT_PRIMARY,
            .text.secondary = FL_THEME_DEFAULT_TEXT_SECONDARY,
            .text.accent = FL_THEME_DEFAULT_TEXT_ACCENT,
            .feedback.success = FL_THEME_DEFAULT_FEEDBACK_SUCCESS,
            .feedback.warning = FL_THEME_DEFAULT_FEEDBACK_WARNING,
            .feedback.error = FL_THEME_DEFAULT_FEEDBACK_ERROR,
            .feedback.info = FL_THEME_DEFAULT_FEEDBACK_INFO,
        };
        return &default_colors;
    }

    return ctx->shared->theme_colors;
}

// Theme-color resolution seam: the innermost scoped override (fl_theme_push) if one is active, otherwise the
// base theme.

const FlThemeColors* ui_get_theme_colors(FlUiCtx* ctx) {
    if (ctx->theme_override_depth > 0) {
        return ctx->theme_override_stack[ctx->theme_override_depth - 1];
    }
    return ui_theme_base_colors(ctx);
}

// Push starts from the currently resolved theme so the override inherits every slot it does not touch, which
// is what makes nested overrides stack (an inner push layers on top of the outer's merged result).

void fl_theme_push(FlThemeOverride theme_override) {
    FlUiCtx* ctx = g_ui_ctx;
    FL_VALIDATE(ctx->theme_override_depth < UI_THEME_OVERRIDE_MAX);

    const FlThemeColors merged = fl_theme_merge_override(ui_get_theme_colors(ctx), &theme_override);

    const int depth = ctx->theme_override_depth;
    ctx->theme_override_storage[depth] = merged;
    ctx->theme_override_stack[depth] = &ctx->theme_override_storage[depth];
    ctx->theme_override_depth = depth + 1;
    ui_scope_push(ctx, UiScope_Theme);
}

// Resolve the theme a widget renders against: the seam-resolved theme (including any active subtree overrides) with
// the widget's own sparse override merged on top. Never returns nullptr. With no widget override it returns the seam
// theme directly (no copy); when an override applies, the merged result is written into caller-owned scratch.

const FlThemeColors* ui_resolve_widget_theme(FlUiCtx* self, const FlThemeOverride* override, FlThemeColors* scratch) {
    const FlThemeColors* theme = ui_get_theme_colors(self);
    if (override && override->slots) {
        *scratch = fl_theme_merge_override(theme, override);
        return scratch;
    }
    return theme;
}

void fl_theme_pop(void) {
    FlUiCtx* ctx = g_ui_ctx;
    FL_VALIDATE(ctx->theme_override_depth > 0);
    ui_scope_pop(ctx, UiScope_Theme, nullptr);
    ctx->theme_override_depth--;
}

void ui_ctx_set_dock_workspace(FlUiCtx* ctx, struct FlDockWorkspace* ws) {
    ctx->dock_workspace = ws; // non-owning: the shared registry owns the workspace
}

void ui_ctx_set_clipboard_enabled(FlUiCtx* ctx, bool enabled) {
    ctx->clipboard_enabled = enabled;
}

// The topmost hovered scroll target at the pointer decides the wheel's arbiter.
static bool hot_item_is_scroll_target(const FlUiCtx* self) {
    return self->hot_scroll_target_id != 0;
}

// Worst case is every item in the hashmap being focusable, plus 4x headroom for items created during the
// frame (sliders create multiple sub-items), with a 256 floor for page transitions that grow the item count.
static void allocate_focus_order(FlUiCtx* self) {
    self->focus_order_count = 0;
    u32 max_focusable = max(hashmap_count(&self->shared->item_state) * 4, 256u);
    self->focus_order = arena_alloc_array(self->render_frame_allocator, u32, max_focusable);
    self->focus_order_capacity = max_focusable;
}

static void set_item_hot_flag(FlUiCtx* self, u32 id, bool hot) {
    if (id == 0) {
        return;
    }
    ItemState* item = hashmap_get(&self->shared->item_state, id);
    if (item != nullptr) {
        item->state.hot = hot ? 1 : 0;
    }
}

static bool pointer_press_edge(const FlUiCtx* self) {
    return self->mouse_pressed_this_frame || self->mouse_buttons_pressed_this_frame[FlMouseButton_Right];
}

// Re-resolve the pointer's topmost item on a press frame so same-tick move+press routes
// popup auto-close, text-input clicks, item signals, and active_id to the same winner.
static void sync_press_hot_item(FlUiCtx* self) {
    if (!pointer_press_edge(self) || self->last_hit_test_pass == 0) {
        self->press_hit_id = 0;
        return;
    }

    const Vec2 mouse = { self->input_state.mouse.x, self->input_state.mouse.y };
    const u32 winner = ui_hit_test_top_item_at(self, mouse);
    self->press_hit_id = self->mouse_pressed_this_frame ? winner : 0;

    if (self->hot_state_id != winner) {
        set_item_hot_flag(self, self->hot_state_id, false);
    }
    if (self->hot_id != winner) {
        set_item_hot_flag(self, self->hot_id, false);
        self->hot_id = winner;
    }
    set_item_hot_flag(self, winner, true);
    self->hot_state_id = winner;
}

static void sync_wheel_scroll_target(FlUiCtx* self) {
    bool has_wheel = self->input_state.mouse.wheel_x_cached != 0.0f || self->input_state.mouse.wheel_y_cached != 0.0f;
    if (!has_wheel || self->last_hit_test_pass == 0) {
        return;
    }
    const Vec2 mouse = { self->input_state.mouse.x, self->input_state.mouse.y };
    self->hot_scroll_target_id = ui_hit_test_top_scroll_target_at(self, mouse);
}

void ui_update_begin(FlUiCtx* self) {
    perf_scope_function();

    // Advance before auto-close so the frame immediately following a popup's opening frame sees frame_counter >
    // popup_open_frame.
    self->frame_counter++;

    // Must precede the auto-close check below.
    self->popup_closed_this_frame = false;
    self->popup_closed_scope_id = 0;

    // Reset the per-frame cursor request to the arrow. Widgets re-request a shape each frame they want one
    // (last-writer-wins); when nobody does, the app flushes the arrow. Visibility is sticky and not reset here.
    self->requested_cursor = (FlCursor) { .shape = FlCursorShape_Arrow };

    // Runs after ui_input_update() has captured mouse_pressed_this_frame.
    sync_press_hot_item(self);
    ui_popup_check_auto_close(self);
    if (self->popup_closed_this_frame) {
        self->press_hit_id = 0;
    }

    Clay_Vector2 pointer_pos = { self->input_state.mouse.x, self->input_state.mouse.y };
    bool pointer_down = self->input_state.mouse.buttons[FlMouseButton_Left];
    Clay_SetPointerState(pointer_pos, pointer_down);

    // Scroll containers must be updated before BeginLayout (as per Clay docs), from the cached wheel values
    // (set in ui_input_update before clearing).
    Clay_Vector2 scroll_delta = { -self->input_state.mouse.wheel_x_cached, -self->input_state.mouse.wheel_y_cached };

    // The wheel goes to exactly one arbiter: a hot Scroll Target widget owns it (Clay gets a zero delta and the
    // cache stays intact for the widget's read); otherwise Clay's scroll containers get it.
    sync_wheel_scroll_target(self);
    if (hot_item_is_scroll_target(self)) {
        scroll_delta = (Clay_Vector2) { 0, 0 };
    }
    Clay_UpdateScrollContainers(true, scroll_delta, self->delta_time);

    Clay_BeginLayout();

#ifndef NDEBUG
    // Clear the app-global duplicate-id tracker unless an FlApp owns the tick loop (ui_app_frame_begin clears it).
    if (!self->shared->debug_id_tracker_app_owned) {
        hashmap_clear(&self->shared->debug_id_tracker);
    }
#endif

    image_begin_frame();
    font_cache_update(self->shared->font_cache);
    fl_arena_rewind(self->render_frame_allocator);
    fl_arena_rewind(self->render_frame_allocator_state);

    // The frame arenas now hold this frame's storage, so fl_frame_str is legal from here until ui_update_end.
    u64 epoch = atomic_fetch_add_explicit(&s_next_frame_epoch, 1, memory_order_relaxed);
    if (epoch == 0) {
        epoch = atomic_fetch_add_explicit(&s_next_frame_epoch, 1, memory_order_relaxed);
    }
    u32 tag = atomic_fetch_add_explicit(&s_next_frame_tag, 1, memory_order_relaxed);
    if (tag == 0) {
        tag = atomic_fetch_add_explicit(&s_next_frame_tag, 1, memory_order_relaxed);
    }
    self->frame_epoch = epoch;
    self->frame_tag = tag;
    self->frame_open = true;
    s_thread_open_ctx = self;

    painter_begin_frame(self->painter, (PainterFrame) { .font_cache = self->shared->font_cache,
                                                        .ui_scale = self->ui_scale,
                                                        .text_scale = self->text_scale,
                                                        .pixel_aspect = self->pixel_aspect,
                                                        .state_arena = self->render_frame_allocator_state });

    list_uniform_begin_update(self->list_uniform_ctx);

    // The stack's memory went with the arena rewind above.
    self->popup_stack_count = 0;
    self->popup_focus_scope_emitted = false;
    self->next_popup_panel_count = 0;
    self->next_anchored_overlay_count = 0;
    self->wheel_scope_id = 0;
    self->scroll_area_stack_depth = 0;
    self->scroll_area_overflow = 0;
    self->scope_stack = nullptr;
    self->scope_stack_depth = 0;
    self->scope_stack_capacity = 0;
    self->scope_next_seq = 1;

    // Scoped theme overrides are frame-local; a caller that forgets to pop must not leak the override into the
    // next frame. Reset to the base theme at the top of every frame.
    self->theme_override_depth = 0;

    allocate_focus_order(self);
}

void ui_app_frame_begin(FlUiCtx* self) {
    // Finishes an in-flight string table and applies a pending language switch before any text resolves.
    localization_frame_begin(self->shared->localization);

    self->shared->item_epoch_app_owned = true;

#ifndef NDEBUG
    // The duplicate-id tracker is app-global: cleared once per app tick, it accumulates every window's ids.
    self->shared->debug_id_tracker_app_owned = true;
    hashmap_clear(&self->shared->debug_id_tracker);
#endif
}

FlVec2 fl_input_mouse_wheel(void) {
    return (FlVec2) { g_ui_ctx->input_state.mouse.wheel_x_cached, g_ui_ctx->input_state.mouse.wheel_y_cached };
}

bool fl_nav_up_pressed(void) {
    return g_ui_ctx->nav_frame.nav_up;
}

bool fl_nav_down_pressed(void) {
    return g_ui_ctx->nav_frame.nav_down;
}

void fl_consume_nav_up(void) {
    g_ui_ctx->nav_frame.nav_up = false;
}

void fl_consume_nav_down(void) {
    g_ui_ctx->nav_frame.nav_down = false;
}

void fl_consume_nav_left(void) {
    g_ui_ctx->nav_frame.nav_left = false;
}

void fl_consume_nav_right(void) {
    g_ui_ctx->nav_frame.nav_right = false;
}

// Input-state accessors: the range check precedes the array access. Edge queries read the per-frame context
// snapshot; level queries read the raw array.

// Level read of a keyboard state-array member (keys/keys_pressed/keys_released).
#define key_state_get(member, key) \
    (((int)(key) < 0 || (int)(key) >= FlKey_Count) ? false : g_ui_ctx->input_state.keyboard.member[(key)])

// Edge read against a per-frame context snapshot (keys_*_this_frame).
#define key_edge_get(member, key) (((int)(key) < 0 || (int)(key) >= FlKey_Count) ? false : g_ui_ctx->member[(key)])

bool fl_input_key_pressed(FlKey key) {
    return key_edge_get(keys_pressed_this_frame, key);
}

bool fl_input_key_down(FlKey key) {
    return key_state_get(keys, key);
}

bool fl_input_key_released(FlKey key) {
    return key_edge_get(keys_released_this_frame, key);
}

bool fl_input_nav_down_pressed(void) {
    return fl_nav_down_pressed();
}

bool fl_input_text_input_active(void) {
    return g_ui_ctx->input_state.text_input_active;
}

FlKeyModifier fl_input_keyboard_modifiers(void) {
    return (FlKeyModifier)g_ui_ctx->input_state.keyboard.modifiers;
}

uint32_t fl_input_dropped_file_count(void) {
    return g_ui_ctx->dropped_file_count_this_frame;
}

FlString fl_input_dropped_file(uint32_t index) {
    if (index >= g_ui_ctx->dropped_file_count_this_frame) {
        return (FlString) { .data = nullptr, .length = 0, .is_static = 0 };
    }
    return g_ui_ctx->dropped_files_this_frame[index];
}

FlVec2 fl_input_dropped_file_position(uint32_t index) {
    if (index >= g_ui_ctx->dropped_file_count_this_frame) {
        return (FlVec2) { .x = 0.0f, .y = 0.0f };
    }
    return g_ui_ctx->dropped_file_positions_this_frame[index];
}

// Read of a per-button bool array, under the same two rules as the keyboard accessors above. Callers pass the
// snapshot array (mouse_buttons_*_this_frame) for an edge and input_state.mouse.buttons[] for the held level.
#define mouse_button_state_get(array, button) \
    (((int)(button) < 0 || (int)(button) >= FlMouseButton_Count) ? false : (array)[(button)])

bool fl_input_mouse_pressed(FlMouseButton button) {
    return mouse_button_state_get(g_ui_ctx->mouse_buttons_pressed_this_frame, button);
}

bool fl_input_mouse_down(FlMouseButton button) {
    return mouse_button_state_get(g_ui_ctx->input_state.mouse.buttons, button);
}

bool fl_input_mouse_released(FlMouseButton button) {
    return mouse_button_state_get(g_ui_ctx->mouse_buttons_released_this_frame, button);
}

FlVec2 fl_input_mouse_delta(void) {
    const MouseState* mouse = &g_ui_ctx->input_state.mouse;
    return ui_to_logical(g_ui_ctx, mouse->delta_x, mouse->delta_y);
}

bool fl_input_gamepad_connected(uint32_t slot) {
    return slot < UI_INPUT_MAX_GAMEPADS && g_ui_ctx->input_state.gamepads[slot].connected;
}

// An empty slot reads as "no buttons held".

bool fl_input_gamepad_button_down(uint32_t slot, FlGamepadButton button) {
    if (slot >= UI_INPUT_MAX_GAMEPADS || (u32)button >= FlGamepadButton_Count) {
        return false;
    }

    const GamepadState* pad = &g_ui_ctx->input_state.gamepads[slot];
    return pad->connected && pad->buttons[button];
}

// The pad's edge, or false when the slot or button is out of range or the slot is empty. Callers pass the
// per-frame snapshot (gamepad_buttons_*_this_frame), not the raw arrays ui_input_update has cleared.
static bool gamepad_edge_get(bool edges[UI_INPUT_MAX_GAMEPADS][FlGamepadButton_Count], u32 slot,
                             FlGamepadButton button) {
    return fl_input_gamepad_connected(slot) && (u32)button < FlGamepadButton_Count && edges[slot][button];
}

bool fl_input_gamepad_button_pressed(uint32_t slot, FlGamepadButton button) {
    return gamepad_edge_get(g_ui_ctx->gamepad_buttons_pressed_this_frame, slot, button);
}

bool fl_input_gamepad_button_released(uint32_t slot, FlGamepadButton button) {
    return gamepad_edge_get(g_ui_ctx->gamepad_buttons_released_this_frame, slot, button);
}

float fl_input_gamepad_button_hold_duration(uint32_t slot, FlGamepadButton button) {
    if (!fl_input_gamepad_connected(slot) || (u32)button >= FlGamepadButton_Count) {
        return 0.0f;
    }

    return g_ui_ctx->input_state.gamepads[slot].button_hold_duration[button];
}

float fl_input_gamepad_axis(uint32_t slot, FlGamepadAxis axis) {
    if (!fl_input_gamepad_connected(slot) || (u32)axis >= FlGamepadAxis_Count) {
        return 0.0f;
    }

    return g_ui_ctx->input_state.gamepads[slot].axes[axis];
}

void fl_input_push_key_event(FlKeyEvent event) {
    platform_input_push_key_event(g_ui_ctx, event);
}

void fl_input_push_text_input_event(FlTextInputEvent event) {
    platform_input_push_text_input_event(g_ui_ctx, event);
}

void fl_input_push_mouse_event(FlMouseEvent event) {
    platform_input_push_mouse_event(g_ui_ctx, event);
}

void fl_input_push_gamepad_event(FlGamepadEvent event) {
    platform_input_push_gamepad_event(g_ui_ctx, event);
}

void fl_input_push_window_event(FlWindowEvent event) {
    platform_input_push_window_event(g_ui_ctx, event);
}

void ui_hidden_drag_begin(FlUiCtx* ctx, float scale, FlVec2 press_pos) {
    ctx->hidden_drag_active = true;
    ctx->hidden_drag_scale = scale;
    ctx->hidden_drag_press_x = press_pos.x;
    ctx->hidden_drag_press_y = press_pos.y;
    ctx->relative_mouse_mode = true;
    // A fresh begin cancels any warp the previous end left pending but unflushed.
    ctx->warp_pending = false;
}

void ui_hidden_drag_end(FlUiCtx* ctx, bool schedule_warp) {
    ctx->hidden_drag_active = false;
    ctx->relative_mouse_mode = false;
    // One-shot warp back to where the drag began; the app's flush consumes it via ui_take_pending_warp.
    ctx->warp_pending = schedule_warp;
    if (schedule_warp) {
        ctx->warp_x = ctx->hidden_drag_press_x;
        ctx->warp_y = ctx->hidden_drag_press_y;
    }
}

void fl_input_mouse_hidden_drag_begin(float scale) {
    FlVec2 press_pos = { g_ui_ctx->input_state.mouse.x, g_ui_ctx->input_state.mouse.y };
    ui_hidden_drag_begin(g_ui_ctx, scale, press_pos);
}

void fl_input_mouse_hidden_drag_end(void) {
    ui_hidden_drag_end(g_ui_ctx, true);
}

FlVec2 fl_input_mouse_drag_delta(void) {
    if (!g_ui_ctx->hidden_drag_active) {
        return (FlVec2) { 0.0f, 0.0f };
    }
    return (FlVec2) { g_ui_ctx->input_state.mouse.raw_delta_x_cached * g_ui_ctx->hidden_drag_scale,
                      g_ui_ctx->input_state.mouse.raw_delta_y_cached * g_ui_ctx->hidden_drag_scale };
}

bool ui_get_relative_mouse_mode(void) {
    return g_ui_ctx->relative_mouse_mode;
}

bool ui_take_pending_warp(float* out_x, float* out_y) {
    if (!g_ui_ctx->warp_pending) {
        return false;
    }
    *out_x = g_ui_ctx->warp_x;
    *out_y = g_ui_ctx->warp_y;
    g_ui_ctx->warp_pending = false;
    return true;
}

bool fl_action_pressed(FlAction action) {
    return ui_action_pressed(g_ui_ctx, action);
}

FlNavFrame fl_get_nav_frame(void) {
    return g_ui_ctx->nav_frame;
}

float fl_frame_delta_time(void) {
    return g_ui_ctx->delta_time;
}

static u32 modal_arm_scope(FlLayoutId scope_id) {
    if (scope_id.name.length == 0 && scope_id.id == 0) {
        return 0;
    }

    u32 id = fl_input_hashed_id(scope_id);
    if (id == 0) {
        return 0;
    }

    // Marks the modal active, which also prevents popup cleanup in ui_update_end.
    g_ui_ctx->modal_scope_id = id;

    if (ui_focus_scope_arm(g_ui_ctx, id, false, false)) {
        g_ui_ctx->popup_needs_initial_focus = true;
    }
    return id;
}

void fl_modal_begin_frame(FlLayoutId scope_id) {
    (void)modal_arm_scope(scope_id);
}

void fl_modal_begin(FlLayoutId scope_id) {
    UiScopeFocusSnapshot snap = ui_scope_capture_focus(g_ui_ctx);
    u32 id = modal_arm_scope(scope_id);
    if (id == 0) {
        return;
    }

    // Plus the current popup scope, so widgets rendered inside the modal are scoped to it.
    g_ui_ctx->current_popup_scope_id = id;
    ui_scope_push_focus(g_ui_ctx, UiScope_Modal, snap, true);
}

void fl_modal_end(void) {
    bool found = ui_scope_pop(g_ui_ctx, UiScope_Modal, nullptr);
    if (g_ui_ctx->frame_open && !found) {
        return;
    }
    // The focus scope stays active until the modal closes.
    if (!found) {
        g_ui_ctx->current_popup_scope_id = 0;
    }
}

void fl_modal_end_scope(FlLayoutCheckpoint checkpoint) {
    if (!fl_frame_is_open()) {
        return;
    }
    (void)ui_scope_pop_seq(g_ui_ctx, UiScope_Modal, checkpoint);
}

void fl_modal_close(void) {
    u32 focused_id = g_ui_ctx->focused_id;
    bool had_saved_focus = g_ui_ctx->saved_focused_id != 0;
    ui_focus_scope_release(g_ui_ctx);
    if (!had_saved_focus) {
        g_ui_ctx->focused_id = focused_id;
    }
    g_ui_ctx->saved_focused_id = 0;
    g_ui_ctx->modal_scope_id = 0;
}

bool ui_modal_is_active(void) {
    return g_ui_ctx->popup_focus_scope_id != 0;
}

void fl_set_focus_id(FlElementId id) {
    g_ui_ctx->focused_id = id;
    g_ui_ctx->should_scroll_to_focused = true;
}

void fl_set_focus(FlLayoutId layout_id) {
    fl_set_focus_id(fl_input_hashed_id(layout_id));
}

// Returns FlElementState with found=0 if the widget has no state entry.

FlElementState fl_input_get_element_state_by_id(FlElementId element_id) {
    ItemState* item = hashmap_get(&g_ui_ctx->shared->item_state, element_id);
    return item != nullptr ? item->state : (FlElementState) { 0 };
}

FlElementState fl_input_get_element_state(FlLayoutId layout_id) {
    return fl_input_get_element_state_by_id(fl_input_hashed_id(layout_id));
}

// The single topmost-hovered element id this frame: the core's already-arbitrated hot_id (0 = nothing hovered).

FlElementId fl_input_hot_id(void) {
    return g_ui_ctx->hot_id;
}

// Pointer position in an element's local logical (authoring) space: (mouse - origin) divided by
// (ui_scale * pixel_aspect, ui_scale), matching FlSignal.mouse_pos and the Painter.

FlVec2 fl_input_mouse_position(FlLayoutId layout_id) {
    FlElementState state = fl_input_get_element_state(layout_id);
    if (!state.found) {
        return (FlVec2) { 0 };
    }

    return ui_to_logical(g_ui_ctx, g_ui_ctx->input_state.mouse.x - state.pos.x,
                         g_ui_ctx->input_state.mouse.y - state.pos.y);
}

FlVec2 fl_input_mouse_window_position(void) {
    return ui_to_logical(g_ui_ctx, g_ui_ctx->input_state.mouse.x, g_ui_ctx->input_state.mouse.y);
}

FlVec2 fl_input_viewport_size(void) {
    FlVec2 size = fl_frame_screen_size();
    return ui_to_logical(g_ui_ctx, size.x, size.y);
}

// Scroll Target registration. A plain layout area never enters item_state on its own: only ui_item_behavior
// creates entries, and item_state_update skips ids not already present. This inserts the area into item_state
// with FlItemFlags_scroll_target, computing the clay id exactly as the layout open path does, so the existing
// next_hot_id/hot_id arbitration picks it up. Call it once per frame for the area you read the wheel over.

void fl_input_scroll_target(FlLayoutId layout_id) {
    FlUiCtx* self = g_ui_ctx;
    u32 clay_id = fl_input_hashed_id(layout_id);
    ItemState* item = get_or_create_key(self, clay_id);
    item->flags |= FlItemFlags_scroll_target;
}

// Put the area in item_state so ui_hit_test_frame fills its bounds from this frame's layout, without the
// scroll_target flag (see ui_track_element in ui.h for the hot/active-arbitration side effect).

void ui_track_element(FlLayoutId layout_id) {
    get_or_create_key(g_ui_ctx, fl_input_hashed_id(layout_id));
}

// Scoped per-frame wheel delta. Returns the frame's wheel delta only when this
// id is the hot Scroll Target (consume-takes-all: the topmost hot target wins, ancestors read {0,0}). Reads
// item->state.hot directly, not signal.wheel_delta.
// Per-frame delta only; any cumulative offset is the caller's to accumulate.

FlVec2 fl_input_mouse_wheel_delta(FlLayoutId layout_id) {
    FlUiCtx* self = g_ui_ctx;
    u32 clay_id = fl_input_hashed_id(layout_id);
    if (clay_id == 0 || self->hot_scroll_target_id != clay_id) {
        return (FlVec2) { 0 };
    }
    if (self->popup_focus_scope_id != 0) {
        const ItemState* item = hashmap_get(&self->shared->item_state, clay_id);
        if (item == nullptr || item->popup_scope_id != self->popup_focus_scope_id) {
            return (FlVec2) { 0 };
        }
    }
    return (FlVec2) {
        .x = self->input_state.mouse.wheel_x_cached,
        .y = self->input_state.mouse.wheel_y_cached,
    };
}

FlListClipper fl_list_clipper_create(int32_t total_items, float item_height, float scroll_offset_y,
                                     float viewport_height) {
    FlListClipper clipper = { 0 };
    clipper.items_count = total_items;
    clipper.item_height = item_height;
    clipper.scroll_offset_y = scroll_offset_y;
    clipper.viewport_height = viewport_height;

    clipper.items_height = (float)total_items * item_height;

    u32 total = total_items > 0 ? (u32)total_items : 0;
    ScrollRange visible = scroll_visible_range(scroll_offset_y, viewport_height, item_height, total, 0);

    clipper.display_start = (int32_t)visible.start;
    clipper.display_end = (int32_t)visible.end;

    return clipper;
}

// A spacer's extent is authored logical px, exactly like every FlLayoutSizing the layout seam scales in
// ui_apply_sizing (ui/layout.c), so it goes through the same scale-and-snap.
// clang-format off
void fl_spacer(float height_logical) {
    const float height = ui_scale_and_snap(height_logical, ui_scale_y(g_ui_ctx));
    Clay__OpenElement();
    Clay_ElementDeclaration config = { .layout = { .sizing = {
            .width = { .type = CLAY__SIZING_TYPE_GROW },
            .height = { .size = { .minMax = { height, height } },
            .type = CLAY__SIZING_TYPE_FIXED }
            }
        }
    };

    Clay__ConfigureOpenElement(config);
    Clay__CloseElement();
}
// clang-format on

// clang-format off
void fl_spacer_h(float width_logical) {
    const float width = ui_scale_and_snap(width_logical, ui_scale_x(g_ui_ctx));
    Clay__OpenElement();
    Clay_ElementDeclaration config = { .layout = { .sizing = {
            .width = { .size = { .minMax = { width, width } },
            .type = CLAY__SIZING_TYPE_FIXED },
            .height = { .type = CLAY__SIZING_TYPE_GROW }
            }
        }
    };

    Clay__ConfigureOpenElement(config);
    Clay__CloseElement();
}
// clang-format on

#define RETIRE_STALE_MAP(map_ptr, epoch, scratch_arena)                    \
    do {                                                                   \
        u64 _count = hashmap_count(map_ptr);                               \
        if (_count > 0) {                                                  \
            u32* _stale = arena_alloc_array((scratch_arena), u32, _count); \
            u64 _remove_count = 0;                                         \
            for_each_hashmap((map_ptr), _key, _value) {                    \
                if (_value->frame != (epoch)) {                            \
                    _stale[_remove_count++] = *_key;                       \
                }                                                          \
            }                                                              \
            for_count(_i, _remove_count) {                                 \
                hashmap_remove((map_ptr), _stale[_i]);                     \
            }                                                              \
        }                                                                  \
    } while (0)

static void retire_stale_items(UiShared* shared) {
    arena_scratch_auto(scratch);

    const u64 epoch = shared->item_epoch;
    RETIRE_STALE_MAP(&shared->item_state, epoch, scratch.arena);
    RETIRE_STALE_MAP(&shared->scroll_states, epoch, scratch.arena);
    RETIRE_STALE_MAP(&shared->widget_scroll_map, epoch, scratch.arena);
    RETIRE_STALE_MAP(&shared->wheel_scopes, epoch, scratch.arena);

    shared->item_epoch++;
}

void ui_app_frame_end(FlUiCtx* self) {
    self->shared->item_epoch_app_owned = false;
    retire_stale_items(self->shared);
}

ItemState* get_or_create_key(FlUiCtx* self, u32 id) {
    ItemState* item = hashmap_get(&self->shared->item_state, id);

    if (item == nullptr) {
        ItemState new_item = { 0 };
        item = hashmap_insert(&self->shared->item_state, id, new_item);
        FL_ASSERT(item != nullptr);
    }

    if (self->current_popup_scope_id != 0) {
        item->popup_scope_id = self->current_popup_scope_id;
    }
    item->in_active_popup = self->rendering_popup;
    item->wheel_scope_id = self->wheel_scope_id;
    item->frame = self->shared->item_epoch;

    return item;
}

// Mouse edges come from the state captured in ui_input_update, before input cleared the flags.
static void update_active_id(FlUiCtx* self) {
    bool press_claims_hot = self->mouse_pressed_this_frame && self->hot_id != 0;
    if (press_claims_hot && !self->popup_closed_this_frame) {
        self->active_id = self->hot_id;
    }

    if (self->mouse_released_this_frame && self->active_id != 0) {
        self->active_id = 0;
    }
}

static bool popup_scope_unemitted(const FlUiCtx* self) {
    return self->popup_focus_scope_id != 0 && !self->popup_focus_scope_emitted
           && self->popup_focus_scope_id != self->modal_scope_id;
}

// Input processing only, no rendering.
static void update_virtual_keyboard(FlUiCtx* self) {
    if (self->active_virtual_keyboard) {
        ui_virtual_keyboard_update(self->active_virtual_keyboard, self);
        ui_virtual_keyboard_finish_if_inactive(self);
    }
}

// Build the neutral render IR for this frame and hand it to the injected backend. Each element's paint span
// is spliced inline at its Clay CUSTOM command, so a single Clay-to-IR pass produces the whole z-ordered
// stream. Records are 8-aligned so the backend's byte_size walk stays valid.
static void render_frame(FlUiCtx* self, Clay_RenderCommandArray commands) {
    FlArena* ir_arena = self->render_frame_allocator;
    fl_arena_align(ir_arena, 8);
    void* ir_start = fl_arena_current_pos(ir_arena);

    fl_clay_to_render_ir(ir_arena, self->shared->font_cache, commands.internalArray, commands.length);

    size_t ir_bytes = (size_t)((u8*)fl_arena_current_pos(ir_arena) - (u8*)ir_start);

    FlRenderFrame frame = {
        .commands = ir_start,
        .bytes = ir_bytes,
        .global_alpha = self->global_alpha,
        .background = background_controller_snapshot(&self->background),
    };
    // Surface-scoped render: a context with no surface registered renders nothing.
    if (self->surface != nullptr) {
        self->shared->renderer.render(self->shared->renderer.user_data, self->surface, &frame);
    }
}

void ui_update_end(FlUiCtx* self, float dt) {
    perf_scope_function();

    // Published for the frame just emitted; read by the app after the next frame opens.
    self->input_state.text_input_active = self->text_input_focused_this_frame;
    self->text_input_focused_this_frame = false;
    Clay_RenderCommandArray commands = Clay_EndLayout(dt);
#ifdef FLOWI_UI_INSPECTOR
    // Snapshot the frame here, while Clay's arrays and the strings they point at are still live.
    ui_capture_render_commands(self, &commands);
#endif

    ui_hit_test_frame(self, commands, dt);

    update_active_id(self);

    // hot_id is what the next frame reads.
    self->hot_id = self->next_hot_id;
    self->hot_scroll_target_id = self->next_hot_scroll_target_id;

    ui_drag_int_end_frame(self);

    ui_navigation_update(self);

    ui_scroll_auto_to_focused();
    self->should_scroll_to_focused = false;

    if (!self->shared->item_epoch_app_owned) {
        retire_stale_items(self->shared);
    }

    // Release any non-modal popup or menu focus scope that was not emitted during the frame.
    if (popup_scope_unemitted(self)) {
        if (menu_owned_by(self, self->popup_focus_scope_id)) {
            menu_close_internal(self);
        } else {
            ui_popup_close_internal(self);
        }
    }

    ui_popup_promote_panels(self);

    update_virtual_keyboard(self);

    render_frame(self, commands);

    // Frame strings are not legal to mint once the frame closes.
    self->frame_open = false;
    if (s_thread_open_ctx == self) {
        s_thread_open_ctx = nullptr;
    }
}

bool fl_frame_is_open(void) {
    return s_thread_open_ctx != nullptr;
}

u64 fl_frame_epoch(void) {
    return s_thread_open_ctx != nullptr ? s_thread_open_ctx->frame_epoch : 0;
}

static FlVfsMount* s_asset_mount = nullptr;

void ui_set_asset_mount(FlVfsMount* mount) {
    s_asset_mount = mount;
}

FlVfsMount* ui_get_asset_mount(void) {
    return s_asset_mount;
}

void fl_text_emit(FlString string) {
    // Default text: theme primary colour, everything else falls back inside fl_text_styled.
    const FlThemeColors* theme = ui_get_theme_colors(g_ui_ctx);
    fl_text_styled(string, (FlTextConfig) { .color = theme->text.primary });
}

void fl_text_styled(FlString string, FlTextConfig config) {
    FlUiCtx* self = g_ui_ctx;

    // Every layout text passes through localization here; widget identity hashes the raw SID.
    string = localization_resolve(self->shared->localization, string);

    FlFontId font_id = ui_resolve_font_id(self, config.font_id);

    // Authored size (config override, else the font's load size) times text_scale: the authored-to-physical
    // crossing for the Clay path; the measure callback and clay_to_render_ir read these fields back.
    const float text_scale = self->text_scale;
    u16 authored_size = config.font_size ? config.font_size : font_cache_get_size(self->shared->font_cache, font_id);
    u16 font_size = ui_scale_font_px(authored_size, text_scale);

    Clay_TextElementConfig clay_config
        = { .fontId = font_id,
            .fontSize = font_size,
            .letterSpacing = ui_scale_and_snap_u16(
                ui_scale_letter_spacing((float)config.letter_spacing, text_scale, self->pixel_aspect), 1.0f),
            .lineHeight = ui_scale_and_snap_u16((float)config.line_height, text_scale),
            .wrapMode = config.no_wrap ? CLAY_TEXT_WRAP_NONE : CLAY_TEXT_WRAP_WORDS,
            .textColor = { config.color.r, config.color.g, config.color.b, config.color.a },
            .textAlignment = CLAY_TEXT_ALIGN_LEFT,
            .verticalAlignment = (Clay_TextVerticalAlignment)config.valign,
            .overflow = (Clay_TextOverflow)config.overflow };

    Clay_String clay_string = { .chars = string.data, .length = (u32)string.length };

    Clay__OpenTextElement(clay_string, clay_config);
}

typedef struct TextScale {
    float ui_y;
    float ui_x;
    float text;
} TextScale;

static TextScale active_text_scale(const FlUiCtx* self) {
    return (TextScale) {
        .ui_y = ui_scale_y(self),
        .ui_x = ui_scale_x(self),
        .text = self->text_scale,
    };
}

static FlTextStyle to_physical_text_style(const FlUiCtx* self, FlTextStyle style, TextScale s) {
    style.font_id = ui_resolve_font_id(self, style.font_id);
    style.font_size = font_cache_resolve_size_px(self->shared->font_cache, style.font_id, style.font_size, s.text);
    style.letter_spacing = ui_scale_letter_spacing(style.letter_spacing, s.text, self->pixel_aspect);
    return style;
}

FlTextMetrics fl_text_measure(FlString text, FlTextStyle style) {
    FlUiCtx* self = g_ui_ctx;
    const TextScale s = active_text_scale(self);
    style = to_physical_text_style(self, style, s);
    FlTextMetrics m = font_cache_measure_text(self->shared->font_cache, text, style);
    m.width /= s.ui_x;
    m.height /= s.ui_y;
    m.ascent /= s.ui_y;
    m.descent /= s.ui_y;
    return m;
}

uint32_t fl_text_x_to_offset(FlString text, FlTextStyle style, float x) {
    FlUiCtx* self = g_ui_ctx;
    const TextScale s = active_text_scale(self);
    style = to_physical_text_style(self, style, s);
    return font_cache_x_to_offset_scaled(self->shared->font_cache, text, style, x, s.ui_x);
}

float fl_text_offset_to_x(FlString text, FlTextStyle style, uint32_t offset) {
    FlUiCtx* self = g_ui_ctx;
    const TextScale s = active_text_scale(self);
    style = to_physical_text_style(self, style, s);
    return font_cache_offset_to_x(self->shared->font_cache, text, style, offset) / s.ui_x;
}

FlVec2 fl_frame_screen_size(void) {
    FlUiCtx* ctx = g_ui_ctx;
    return (FlVec2) { ctx->layout_width, ctx->layout_height };
}

// The core holds zero scaling policy: it stores one absolute UI scale and one absolute text scale,
// multiplies authored logical pixels by them, and computes nothing. Composition (monitor DPI x user zoom, or a
// reference-fit policy) lives in the app layer, which pushes the product here.

void ui_set_scale_ex(float ui_scale, float text_scale, float pixel_aspect) {
    FlUiCtx* ctx = g_ui_ctx;
    const float ui_s = ui_scale_or_one(ui_scale);
    const float text_s = ui_scale_or_one(text_scale);
    float pa = ui_scale_or_one(pixel_aspect);
    const float scale_x = ui_s * pa;
    if (!isfinite(scale_x) || !(scale_x > 0.0f)) {
        pa = 1.0f;
    }

    ctx->ui_scale = ui_s;
    ctx->text_scale = text_s;
    ctx->pixel_aspect = pa;

    painter_set_scale(ctx->painter, ui_s, text_s, pa);
    if (ctx->shared->font_cache != nullptr) {
        font_cache_set_pixel_aspect(ctx->shared->font_cache, pa);
    }
    image_set_ui_scale(ui_s);

    // Glyph/SVG pixel sizes key on the UI scale, so backends regenerate atlases here.
    if (ctx->shared->renderer.scale_changed) {
        ctx->shared->renderer.scale_changed(ctx->shared->renderer.user_data, ui_s);
    }

    log_info("UI scale set to ui_scale=%.3f, text_scale=%.3f, pixel_aspect=%.3f", ui_s, text_s, pa);
}

void ui_set_scale(float ui_scale, float text_scale) {
    ui_set_scale_ex(ui_scale, text_scale, 1.0f);
}

void ui_set_display_resolution(int width, int height) {
    FlUiCtx* ctx = g_ui_ctx;

    // Layout area only, with no scale side effect. Scale is set independently via ui_set_scale.
    ctx->layout_width = (float)width;
    ctx->layout_height = (float)height;

    Clay_SetLayoutDimensions((Clay_Dimensions) { .width = (float)width, .height = (float)height });

    // The renderer's framebuffer is surface-scoped: resize only when this window has a surface.
    if (ctx->shared->renderer.change_resolution && ctx->surface != nullptr) {
        ctx->shared->renderer.change_resolution(ctx->shared->renderer.user_data, ctx->surface, width, height);
    }
}

// Returns 1.0f when no UI context is current.
float fl_input_get_scale(void) {
    FlUiCtx* ctx = g_ui_ctx;
    return ctx ? ctx->ui_scale : 1.0f;
}

float fl_input_get_text_scale(void) {
    FlUiCtx* ctx = g_ui_ctx;
    return ctx ? ctx->text_scale : 1.0f;
}

float fl_input_get_pixel_aspect(void) {
    return g_ui_ctx->pixel_aspect;
}

bool fl_clipboard_set_text(FlString text) {
    if (!g_ui_ctx->clipboard_enabled) {
        return false;
    }
    return backend_set_clipboard_text(text);
}

void fl_cursor_set(FlCursor cursor) {
    g_ui_ctx->requested_cursor = cursor;
}

FlCursor fl_cursor_get_requested(void) {
    return g_ui_ctx->requested_cursor;
}

void fl_cursor_set_visible(bool visible) {
    g_ui_ctx->cursor_visible = visible;
}

bool fl_cursor_get_visible(void) {
    return g_ui_ctx->cursor_visible;
}

void fl_frame_set_alpha(uint8_t alpha) {
    g_ui_ctx->global_alpha = alpha;
}

FlString fl_format_frame_string(const char* format, ...) {
    va_list args;
    va_start(args, format);
    FlString message = vsprintf_arena(g_ui_ctx->render_frame_allocator, format, args);
    va_end(args);

    return message;
}

void fl_background_set(FlImageHandle handle) {
    FlUiCtx* ctx = g_ui_ctx;
    background_controller_set(&ctx->background, handle);
}

void fl_background_set_alpha(uint8_t alpha) {
    FlUiCtx* ctx = g_ui_ctx;
    background_controller_set_alpha(&ctx->background, alpha);
}

void fl_background_set_clear_color(uint8_t r, uint8_t g, uint8_t b) {
    FlUiCtx* ctx = g_ui_ctx;
    background_controller_set_clear_color(&ctx->background, r, g, b);
}

void fl_background_set_blend(FlImageHandle prev, FlImageHandle current, uint8_t t) {
    FlUiCtx* ctx = g_ui_ctx;
    background_controller_set_blend(&ctx->background, prev, current, t);
}
