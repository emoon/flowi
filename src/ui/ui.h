#pragma once

#include <platform/input_types.h>
#include <core/arena.h>
#include <core/types.h>
#include <flowi/ui/background.h>    // @generated fl_background_* prototypes (api_gen)
#include <flowi/ui/button.h>        // @generated fl_button* prototypes (api_gen)
#include <flowi/ui/checkbox.h>      // @generated fl_checkbox* prototypes (api_gen)
#include <flowi/ui/chip.h>          // @generated fl_chip* prototypes (api_gen)
#include <flowi/ui/cursor.h>        // @generated FlCursor / FlCursorShape (api_gen)
#include <flowi/ui/dropdown.h>      // @generated fl_dropdown* prototypes (api_gen)
#include <flowi/ui/dynamic_image.h> // @generated fl_dynamic_image* prototypes (api_gen)
#include <flowi/ui/element_state.h> // @generated FlElementState (api_gen)
#include <flowi/ui/feedback.h>
#include <flowi/ui/font.h>       // @generated fl_font_* prototypes (api_gen)
#include <flowi/ui/frame.h>      // @generated fl_frame_* prototypes (api_gen)
#include <flowi/ui/image.h>      // @generated FlImageOpts / fl_image* prototypes (api_gen)
#include <flowi/ui/item_flags.h> // @generated FlItemFlags (api_gen)
#include <flowi/ui/key.h>        // @generated FlKey (api_gen)
#include <flowi/ui/link.h>       // @generated fl_link* prototypes (api_gen)
#include <flowi/ui/nav.h>
#include <flowi/ui/pill.h>          // @generated fl_pill* prototypes (api_gen)
#include <flowi/ui/progress_bar.h>  // @generated fl_progress_bar* prototypes (api_gen)
#include <flowi/ui/radio_group.h>   // @generated fl_radio_group* prototypes (api_gen)
#include <flowi/ui/scrollbar.h>     // @generated fl_scrollbar* prototypes (api_gen)
#include <flowi/ui/signal.h>        // @generated FlSignal (api_gen)
#include <flowi/ui/slider.h>        // @generated fl_slider_* prototypes (api_gen)
#include <flowi/ui/spacer.h>        // @generated fl_spacer* prototypes (api_gen)
#include <flowi/ui/switch.h>        // @generated fl_switch* prototypes (api_gen)
#include <flowi/ui/tab_bar.h>       // @generated fl_tab_bar* prototypes (api_gen)
#include <flowi/ui/text.h>          // @generated fl_text_* prototypes (api_gen)
#include <flowi/ui/text_config.h>   // @generated FlTextConfig (api_gen)
#include <flowi/ui/theme.h>         // @generated FlThemeColors (api_gen)
#include <flowi/ui/ui_input.h>      // @generated fl_input_* prototypes (api_gen)
#include <flowi/ui/widget_config.h> // @generated FlWidgetConfig / FlSliderConfig / ... (api_gen)
#include "image/image.h"
#include "layout.h"
#include <ui/ui_types.h>
#include "ui_ids.h"
#include "ui_input.h"
#include "ui_tokens.h"
#include "ui_variant_helpers.h"
#include <vfs/vfs.h>

#define FontStyle_Default FlFontStyle_Default
#define FontStyle_Bold FlFontStyle_Bold
#define FontStyle_Thin FlFontStyle_Thin
#define FontStyle_Light FlFontStyle_Light
#define FontStyle_Count FlFontStyle_Count

// Frame-lifetime string formatting is the generated Format api (flowi/ui/format.h, body in ui/ui.c):
//   fl_button(fl_format_frame_string("Hello %s", "hello"));

// fl_icon_get / fl_icon_load are public fl_* symbols defined in ui.c against the generated
// <flowi/ui/icon.h> prototypes. FlIcon is the toolkit-chrome icon set; index shared->icons[] with
// FlIcon_* directly.

// Public fl_font_* symbols are defined in ui_font.c against the generated <flowi/ui/font.h> prototypes.
// Blocks until font_id finishes loading.
void ui_font_wait_load(FlFontId font_id);

FlSignal ui_widget_behavior(FlLayoutId id, FlWidgetConfig cfg);

// Generic flag-composed widget behavior: the primitive behind custom interactive widgets. flags selects
// which features are active (FlItemFlags_focusable, FlItemFlags_clickable, ...; see FlItemFlags in
// <flowi/ui/item_flags.h>). Returns the interaction signal (clicked/hovered/focused/activated).
//
// The flag decides focus; cfg.focusable overrides it per instance. FlFocusable_No subtracts the bit,
// leaving the widget out of focus_order, unreachable by tab and spatial nav, never auto-restored onto, and
// without a focus border. FlFocusable_Default (what a zeroed config carries) leaves the flag untouched, so a
// caller that never named the field keeps its family's behaviour. FlFocusable_Yes is not honoured here; a
// family that is not focusable by default (the scrollbar) adds the bit itself.
FlSignal ui_item_behavior(FlLayoutId id, FlItemFlags flags, FlWidgetConfig cfg);

// fl_set_focus(FlLayoutId) is the public focus-set surface, in <flowi/ui/nav.h>.
// fl_nav_up_pressed / fl_nav_down_pressed and fl_consume_nav_* are the public nav surface, in
// <flowi/ui/nav.h>.

// Cursor shape + visibility (the platform input seam, not the layout core's geometry) is the generated
// Cursor api: the `fl_cursor_*` prototypes are in flowi/ui/cursor.h, the bodies live in ui/ui.c:
//   fl_cursor_set(cursor)            request a per-frame shape (last-writer-wins, reset to arrow)
//   fl_cursor_get_requested()        the shape resolved for this frame (app flushes it to the backend)
//   fl_cursor_set_visible(visible)   sticky visibility toggle (not reset per frame)
//   fl_cursor_get_visible()          the current sticky visibility request

// App-flush helpers (mirroring fl_cursor_get_requested / fl_cursor_get_visible): the app pushes the resolved
// hidden-drag mechanics to the input backend after each frame. ui_get_relative_mouse_mode is the sticky
// relative-mode toggle (on for the whole drag). ui_take_pending_warp returns true and writes the warp-back target
// once after an end, consuming the one-shot request so it fires exactly one warp_mouse call.
bool ui_get_relative_mouse_mode(void);
bool ui_take_pending_warp(float* out_x, float* out_y);

// fl_action_pressed(FlAction) is the public context-free action query, in <flowi/ui/nav.h>.

// Register an element's id in item_state so ui_hit_test_frame fills its geometry each frame, readable via
// fl_input_get_element_state_by_id. It does not set the scroll_target flag that fl_input_scroll_target sets (which
// would reroute wheel input). Any item_state entry also enters hot/active arbitration, so a tracked container can
// claim hover/press on its empty background (children still win via root-index then element-index order); it never
// claims the wheel without the flag.
void ui_track_element(FlLayoutId layout_id);

// Set the absolute UI scale: authored logical pixels are multiplied by ui_scale (chrome) and text_scale
// (type). Callable any time (DPI/zoom/resolution change); recomposes on call. The default (1.0, 1.0) means logical ==
// physical. Composition (monitor DPI x user zoom, or a reference-fit policy via ui/reference_fit.h) is the
// app's job: it pushes the product here. A font handle names an authored size; text_scale is
// multiplied in per draw.
void ui_set_scale(float ui_scale, float text_scale);
void ui_set_scale_ex(float ui_scale, float text_scale, float pixel_aspect);

// Set the display layout area in physical pixels. This is the rendering resolution only; it has no scale side
// effect (set scale independently via ui_set_scale). Call it when the window/display resolution changes.
void ui_set_display_resolution(int width, int height);

struct Painter;

// Register the process-wide default filesystem mount that fl_font_load / fl_image_load resolve against. The
// runner calls this once after creating the mount; pass nullptr to clear it.
void ui_set_asset_mount(FlVfsMount* mount);

// Modal dialogs block input to widgets outside the modal scope.
//
// fl_modal_begin_frame / fl_modal_begin / fl_modal_end / fl_modal_close are public fl_* symbols
// defined in ui.c against the generated <flowi/ui/modal.h> prototypes.
// Usage (call begin_frame at frame start, begin/end around the body, close to dismiss):
//   if (dialog_is_visible) fl_modal_begin_frame(FL_ID("my_dialog"));
//   fl_modal_begin(FL_ID("my_dialog")); /* render modal widgets */ fl_modal_end();
//   fl_modal_close();

// Check if any modal is currently active (blocking input).
bool ui_modal_is_active(void);
