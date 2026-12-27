#pragma once

#include <ui/ui_types.h>     // FlString/bool, base types the generated headers below rely on
#include <flowi/ui/layout.h> // @generated FlLayoutId (api_gen)
#include <flowi/ui/popup.h>  // @generated FlPopupConfig / FlMessageBoxConfig / FlDialogResult / fl_popup_message_box

// Call before the main content so the opening frame blocks background input. On later frames input is blocked
// regardless of order.
// clang-format off
#define ui_message_box(title, message, open, ...) \
    (fl_popup_message_box)(title, message, open, (FlMessageBoxConfig) { __VA_ARGS__ })
// clang-format on
