#pragma once

#include <ui/ui_types.h>     // FlString/bool, base types the generated headers below rely on
#include <flowi/ui/layout.h> // @generated FlLayoutId (api_gen)
#include <flowi/ui/popup.h>  // @generated FlTooltipConfig / fl_popup_tooltip (api_gen)

// clang-format off
#define ui_tooltip(anchor_id, text, ...) (fl_popup_tooltip)(anchor_id, text, (FlTooltipConfig) { __VA_ARGS__ })
// clang-format on
