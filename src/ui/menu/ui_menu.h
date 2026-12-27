#pragma once

#include <ui/ui_types.h> // FlString/bool, which the generated headers below rely on
#include <flowi/core/platform.h>
#include <flowi/ui/layout.h>  // @generated FlLayoutId (api_gen)
#include <flowi/ui/menu.h>    // @generated FlMenuRegionConfig (api_gen)
#include <flowi/ui/signal.h>  // @generated FlSignal (api_gen)
#include <flowi/ui/ui_menu.h> // @generated fl_menu_* / fl_submenu_* / fl_menubar_* prototypes (api_gen)

// Menu (context menu) API
//
// A flat, immediate-mode context menu, built by emitting items with ui_menu_item between fl_menu_begin/end (the
// ui_menu scoped macro), so heterogeneous and custom content can sit between items.
//
// Lifecycle:
//   ui_menu_region(region_id, menu_id) { ...target content... }   // right-click inside opens menu_id at the cursor
//   ui_menu(menu_id, .min_width = 220) {                           // body runs only while the menu is open
//       if (ui_menu_item(FL_S("Cut"),  .shortcut = FL_S("Ctrl+X")).clicked) { ... }
//       if (ui_menu_item(FL_S("Copy"), .shortcut = FL_S("Ctrl+C")).clicked) { ... }
//       ui_menu_item(FL_S("Paste"), .disabled = true);
//   }
//
// Dismissal: ESC or a click outside the union of the menu's rects closes the chain. An action item closes the chain
// on activation by default (per-item close policy). The activating item's FlSignal reports .clicked the same frame
// the menu tears down.

// Linear blend of two colors, truncating each channel (the menu's highlight blend).
FlColor ui_menu_blend(FlColor a, FlColor b, float t);

// Scope-based macros

static int UI_MENU_LATCH UNUSED_VARIABLE = 0;
static int UI_MENU_SUBMENU_LATCH UNUSED_VARIABLE = 0;
static int UI_MENU_REGION_LATCH UNUSED_VARIABLE = 0;
static int UI_MENUBAR_LATCH UNUSED_VARIABLE = 0;
static int UI_MENUBAR_MENU_LATCH UNUSED_VARIABLE = 0;

// clang-format off
// Runs the body (and fl_menu_end) only while the menu is open; a closed menu skips the body and emits nothing.
#define ui_menu(menu_id, ...) \
    for ( \
         UI_MENU_LATCH = (fl_menu_begin_impl(menu_id, (FlMenuConfig) { __VA_ARGS__ }) ? 0 : 1); \
         UI_MENU_LATCH < 1; \
         UI_MENU_LATCH = 1, fl_menu_end())

#define ui_menu_item(label, ...) fl_menu_item_impl(label, (FlMenuItemConfig) { __VA_ARGS__ })

// Stateful item kinds: a checkable toggle over a bool*, and a radio option over a shared int32_t* group state.
// Both keep the menu open on activation by default (override with .close_policy).
#define ui_menu_check(label, checked, ...) fl_menu_check_impl(label, checked, (FlMenuItemConfig) { __VA_ARGS__ })
#define ui_menu_radio(label, selected, value, ...) \
    fl_menu_radio_impl(label, selected, value, (FlMenuItemConfig) { __VA_ARGS__ })

// Static (non-interactive) item kinds: a separator rule and a section-header caption.
#define ui_menu_separator() fl_menu_separator()
#define ui_menu_header(label) fl_menu_header(label)

// Runs the body (and fl_submenu_end) only while this submenu is expanded; a closed submenu still emits its parent row
// (inside begin) but skips the body. Nesting is safe even though the latch is a file static: each loop re-evaluates
// the latch from its own begin() at init and the for-update always pairs the matching end() (see ui_layout_area).
#define ui_submenu(label, ...) \
    for ( \
         UI_MENU_SUBMENU_LATCH = (fl_submenu_begin_impl(label, (FlSubmenuConfig) { __VA_ARGS__ }) ? 0 : 1); \
         UI_MENU_SUBMENU_LATCH < 1; \
         UI_MENU_SUBMENU_LATCH = 1, fl_submenu_end())

#define ui_menu_region(region_id, menu_id, ...) \
    for ( \
         UI_MENU_REGION_LATCH = (fl_menu_region_begin_impl(region_id, menu_id, (FlMenuRegionConfig) { __VA_ARGS__ }), 0); \
         UI_MENU_REGION_LATCH < 1; \
         UI_MENU_REGION_LATCH = 1, fl_menu_region_end())

// The strip body always runs (tops are persistent), so ui_menubar latches like ui_layout_area, not
// like ui_menu. ui_menubar_menu runs its body only while this top's dropdown is open (like ui_submenu).
#define ui_menubar(bar_id, ...) \
    for ( \
         UI_MENUBAR_LATCH = (fl_menubar_begin_impl(bar_id, (FlMenuBarConfig) { __VA_ARGS__ }), 0); \
         UI_MENUBAR_LATCH < 1; \
         UI_MENUBAR_LATCH = 1, fl_menubar_end())

#define ui_menubar_menu(label, ...) \
    for ( \
         UI_MENUBAR_MENU_LATCH = (fl_menubar_menu_begin_impl(label, (FlMenuBarMenuConfig) { __VA_ARGS__ }) ? 0 : 1); \
         UI_MENUBAR_MENU_LATCH < 1; \
         UI_MENUBAR_MENU_LATCH = 1, fl_menubar_menu_end())
// clang-format on
