// fl_* public API forwarders: the thin hand-written bodies behind the api_gen direct API. Every
// fl_<domain>_* here forwards to the real ui_* / list_uniform_* / platform_input_* free function that does
// the work; fl_format_frame_string is the one variadic exception (a forwarding function cannot pass varargs).

#include "ui.h"
#include <platform/clipboard.h>
#include <platform/input_types.h>
#include <core/sprintf.h>
// Prototypes for the fl_<domain>_* bodies defined in this file.
#include <flowi/ui/button.h>
#include <flowi/ui/checkbox.h>
#include <flowi/ui/chip.h>
#include <flowi/ui/clipboard.h>
#include <flowi/ui/cursor.h>
#include <flowi/ui/dropdown.h>
#include <flowi/ui/format.h>
#include <flowi/ui/frame.h>
#include <flowi/ui/item_behavior.h>
#include <flowi/ui/link.h>
#include <flowi/ui/pill.h>
#include <flowi/ui/progress_bar.h>
#include <flowi/ui/radio_group.h>
#include <flowi/ui/scrollbar.h>
#include <flowi/ui/slider.h>
#include <flowi/ui/spacer.h>
#include <flowi/ui/switch.h>
#include <flowi/ui/tab_bar.h>
#include <flowi/ui/text_input.h>
#include <flowi/ui/ui_floating.h>
#include <flowi/ui/ui_input.h>
#include <flowi/ui/ui_layout.h>
#include <flowi/ui/ui_list.h>
#include <flowi/ui/ui_scroll.h>
#include <flowi/ui/ui_selection.h>
#include "list/list_uniform.h"
#include <ui/render_backend.h>
#include "list/ui_list.h"
#include "ui_private.h"
#include "ui_scroll.h"
#include "ui_text_input.h"

// Button / Item behavior forwarders (button.def)

FlSignal fl_button_impl(FlString label, FlWidgetConfig config) {
    return ui_button_impl(label, config);
}

FlSignal fl_button_image_impl(FlString label, FlImageHandle image, FlWidgetConfig config) {
    return ui_button_with_image_impl(label, image, config);
}

// Item::behavior (item_behavior.def): translates the flag-only public surface into the internal config-taking
// call. FlItemFlags_auto_focus maps onto cfg.auto_focus (it takes effect only alongside
// FlItemFlags_focusable); cfg.focusable zeroes to FlFocusable_Default, so the flag alone decides.

FlSignal fl_item_behavior(FlLayoutId id, FlItemFlags flags) {
    FlWidgetConfig cfg = { .auto_focus = (flags & FlItemFlags_auto_focus) != 0 };
    return ui_item_behavior(id, flags, cfg);
}

// TextInput (text_input.def).

FlTextInputState* fl_text_input_create(uint32_t capacity) {
    return ui_text_input_create(capacity);
}

void fl_text_input_destroy(FlTextInputState* state) {
    ui_text_input_destroy(state);
}

FlString fl_text_input_get_text(FlTextInputState* state) {
    return ui_text_input_get_text(state);
}

void fl_text_input_request_focus(FlTextInputState* state, bool select_all) {
    ui_text_input_request_focus(state, select_all);
}

// The parenthesised name suppresses the function-like macro fl_text_input_show in text_input.h.
FlSignal(fl_text_input_show)(FlString label, FlTextInputState* state) {
    return ui_text_input(label, state, (FlTextInputConfig) { 0 });
}

FlSignal fl_text_input_show_impl(FlString label, FlTextInputState* state, FlTextInputConfig config) {
    return ui_text_input(label, state, config);
}

// Slider::float / Slider::int (slider.def). format is a NUL-terminated C string, so there is no
// FlString-to-cstr bridging here.

FlSignal fl_slider_float_impl(FlString label, float* value, float min, float max, FlSliderConfig config) {
    return ui_slider_float_impl(label, value, min, max, config);
}

FlSignal fl_slider_int_impl(FlString label, int* value, int min, int max, FlSliderConfig config) {
    return ui_slider_int_impl(label, value, min, max, config);
}

// Hand-written body for the generated Clipboard api.
bool fl_clipboard_set_text(FlString text) {
    if (!g_ui_ctx->clipboard_enabled) {
        return false;
    }
    return backend_set_clipboard_text(text);
}

// Hand-written bodies for the generated Cursor api.

void fl_cursor_set(FlCursor cursor) {
    FlUiCtx* self = g_ui_ctx;
    self->requested_cursor = cursor;
}

FlCursor fl_cursor_get_requested(void) {
    FlUiCtx* self = g_ui_ctx;
    return self->requested_cursor;
}

void fl_cursor_set_visible(bool visible) {
    FlUiCtx* self = g_ui_ctx;
    self->cursor_visible = visible;
}

bool fl_cursor_get_visible(void) {
    FlUiCtx* self = g_ui_ctx;
    return self->cursor_visible;
}

// The scroll (fl_scroll_area_*), floating (fl_floating_*), layout (fl_layout_*), theme (fl_theme_*),
// background (fl_background_*), selection (fl_selection_set_*), menu (fl_menu_* / fl_submenu_* /
// fl_menubar_*), popup (fl_popup_*), painter (fl_painter_*), text (fl_text_*), font (fl_font_*), and
// image / dynamic_image (fl_image* / fl_dynamic_image*) families are defined directly in their owning .c
// files, with no forwarder here.

// Frame API. The frame envelope owns UI opacity; delta time and screen size are defined directly in ui/ui.c.

void fl_frame_set_alpha(uint8_t alpha) {
    FlUiCtx* self = g_ui_ctx;
    self->global_alpha = alpha;
}

// UiInput (ui_input.def). These act on the global UI context, so there is no receiver to thread.

void fl_input_scroll_target(FlLayoutId id) {
    ui_scroll_target(id);
}

FlVec2 fl_input_mouse_wheel_delta(FlLayoutId id) {
    return ui_mouse_wheel_delta(id);
}

FlVec2 fl_input_mouse_wheel(void) {
    return ui_get_mouse_wheel();
}

FlKeyModifier fl_input_keyboard_modifiers(void) {
    return (FlKeyModifier)ui_keyboard_modifiers();
}

FlVec2 fl_input_mouse_position(FlLayoutId id) {
    return ui_mouse_position(id);
}

FlVec2 fl_input_mouse_window_position(void) {
    return ui_mouse_window_position();
}

FlVec2 fl_input_viewport_size(void) {
    return ui_viewport_size();
}

bool fl_input_mouse_pressed(FlMouseButton button) {
    return ui_mouse_pressed(button);
}

bool fl_input_mouse_down(FlMouseButton button) {
    return ui_mouse_down(button);
}

bool fl_input_mouse_released(FlMouseButton button) {
    return ui_mouse_released(button);
}

bool fl_input_key_pressed(FlKey key) {
    return ui_key_pressed(key);
}

// The one slot without a ui_* callee: nav is public by name, so fl_nav_down_pressed in ui.c is the
// implementation this forwards to.
bool fl_input_nav_down_pressed(void) {
    return fl_nav_down_pressed();
}

uint32_t fl_input_dropped_file_count(void) {
    return ui_dropped_file_count();
}

FlString fl_input_dropped_file(uint32_t index) {
    return ui_dropped_file(index);
}

FlVec2 fl_input_dropped_file_position(uint32_t index) {
    return ui_dropped_file_position(index);
}

bool fl_input_key_down(FlKey key) {
    return ui_key_down(key);
}

bool fl_input_key_released(FlKey key) {
    return ui_key_released(key);
}

bool fl_input_text_input_active(void) {
    return ui_text_input_active();
}

FlElementState fl_input_get_element_state(FlLayoutId id) {
    return ui_get_element_state(id);
}

FlElementState fl_input_get_element_state_by_id(FlElementId id) {
    return ui_get_element_state_by_id(id);
}

float fl_input_get_scale(void) {
    return ui_get_scale();
}

float fl_input_get_text_scale(void) {
    return ui_get_text_scale();
}

float fl_input_get_pixel_aspect(void) {
    return g_ui_ctx->pixel_aspect;
}

FlElementId fl_input_hot_id(void) {
    return ui_hot_id();
}

FlElementId fl_input_hashed_id(FlLayoutId id) {
    return ui_layout_id_to_clay_id(id);
}

void fl_input_mouse_hidden_drag_begin(float scale) {
    ui_mouse_hidden_drag_begin(scale);
}

void fl_input_mouse_hidden_drag_end(void) {
    ui_mouse_hidden_drag_end();
}

FlVec2 fl_input_mouse_drag_delta(void) {
    return ui_mouse_drag_delta();
}

FlVec2 fl_input_mouse_delta(void) {
    return ui_mouse_delta();
}

bool fl_input_gamepad_connected(uint32_t slot) {
    return ui_gamepad_connected(slot);
}

bool fl_input_gamepad_button_down(uint32_t slot, FlGamepadButton button) {
    return ui_gamepad_button_down(slot, button);
}

bool fl_input_gamepad_button_pressed(u32 slot, FlGamepadButton button) {
    return ui_gamepad_button_pressed(slot, button);
}

bool fl_input_gamepad_button_released(u32 slot, FlGamepadButton button) {
    return ui_gamepad_button_released(slot, button);
}

f32 fl_input_gamepad_button_hold_duration(u32 slot, FlGamepadButton button) {
    return ui_gamepad_button_hold_duration(slot, button);
}

f32 fl_input_gamepad_axis(u32 slot, FlGamepadAxis axis) {
    return ui_gamepad_axis(slot, axis);
}

// The input push surface, aimed at the current context; events pushed with no context are dropped. The
// window backends push into a named context with the internal platform_input_push_* (platform/input_types.h).

void fl_input_push_key_event(FlKeyEvent event) {
    FlUiCtx* self = g_ui_ctx;
    platform_input_push_key_event(self, event);
}

void fl_input_push_text_input_event(FlTextInputEvent event) {
    FlUiCtx* self = g_ui_ctx;
    platform_input_push_text_input_event(self, event);
}

void fl_input_push_mouse_event(FlMouseEvent event) {
    FlUiCtx* self = g_ui_ctx;
    platform_input_push_mouse_event(self, event);
}

void fl_input_push_gamepad_event(FlGamepadEvent event) {
    FlUiCtx* self = g_ui_ctx;
    platform_input_push_gamepad_event(self, event);
}

void fl_input_push_window_event(FlWindowEvent event) {
    FlUiCtx* self = g_ui_ctx;
    platform_input_push_window_event(self, event);
}

// Declarative List one-call face: the list slot on the UiInput domain (ui_input.def).
FlListResult fl_input_list(FlLayoutId id, const FlListItem* items, uint32_t count, FlSelectionSet* set,
                           FlListOpts opts) {
    return ui_list(id, items, count, set, opts);
}

// ListUniform (list_uniform.def). The uniform list keeps its state on the UI context, so these thread
// g_ui_ctx's list_uniform context into the real list_uniform_* free functions and the caller never sees the
// receiver. The per-frame begin_update / end_update hooks stay internal: ui.c drives them around the frame.

FlListUniformRange fl_list_uniform_begin(FlString id, uint32_t total_count, FlListUniformOpts opts) {
    FlUiCtx* self = g_ui_ctx;
    return list_uniform_begin(self->list_uniform_ctx, id, total_count, opts);
}

void fl_list_uniform_item_begin(uint32_t index) {
    FlUiCtx* self = g_ui_ctx;
    list_uniform_item_begin(self->list_uniform_ctx, index);
}

void fl_list_uniform_item_end(void) {
    FlUiCtx* self = g_ui_ctx;
    list_uniform_item_end(self->list_uniform_ctx);
}

void fl_list_uniform_end(void) {
    FlUiCtx* self = g_ui_ctx;
    (void)list_uniform_end(self->list_uniform_ctx);
}

FlListUniformResult fl_list_uniform_end_result(void) {
    FlUiCtx* self = g_ui_ctx;
    return list_uniform_end(self->list_uniform_ctx);
}

// Generated widget API (checkbox / switch / radio_group / pill / chip / progress_bar / scrollbar / dropdown /
// tab_bar / link / spacer defs). The array widgets take a `[*const String]` slice, so the generated prototype
// carries an options_size/tabs_size length companion that lowers to the internal int count (the slices are
// read-only, hence the const cast).

FlSignal fl_checkbox_impl(FlString label, bool* checked, FlCheckboxConfig config) {
    return ui_checkbox_impl(label, checked, config);
}

FlSignal fl_switch_impl(FlString label, bool* value, FlSwitchConfig config) {
    return ui_switch_impl(label, value, config);
}

FlSignal fl_radio_group_impl(const FlString* options, uint32_t options_size, int32_t* selected_index,
                             FlRadioConfig config) {
    return ui_radio_group_impl((FlString*)options, (int)options_size, selected_index, config);
}

FlSignal fl_pill_impl(FlString label, bool* selected, FlWidgetConfig config) {
    return ui_pill_impl(label, selected, config);
}

FlSignal fl_chip_impl(FlString label, bool* selected, FlWidgetConfig config) {
    return ui_chip_impl(label, selected, config);
}

void fl_progress_bar_impl(float fraction, FlProgressConfig config) {
    ui_progress_bar_impl(fraction, config);
}

FlSignal fl_scrollbar_impl(float* value, FlScrollbarConfig config) {
    return ui_scrollbar_impl(value, config);
}

void fl_dropdown_impl(FlString label, bool* is_open, const FlString* options, uint32_t options_size,
                      int32_t* selected_index, FlDropdownConfig config) {
    ui_dropdown_impl(label, is_open, options, (int)options_size, selected_index, config);
}

bool fl_tab_bar_impl(const FlString* tabs, uint32_t tabs_size, int32_t* selected_index, FlTabBarConfig config) {
    return ui_tab_bar_impl((FlString*)tabs, (int)tabs_size, selected_index, config);
}

FlSignal fl_link_impl(FlString text, FlLinkConfig config) {
    return ui_link_impl(text, config);
}

void fl_spacer(float height) {
    ui_spacer(height);
}

void fl_spacer_h(float width) {
    ui_spacer_h(width);
}

// The one variadic body in this file: formats into the frame arena.

FlString fl_format_frame_string(const char* format, ...) {
    FlUiCtx* self = g_ui_ctx;

    va_list args;
    va_start(args, format);
    FlString message = vsprintf_arena(self->render_frame_allocator, format, args);
    va_end(args);

    return message;
}
