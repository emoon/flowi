#pragma once

// Internal header for the List widget (CONTEXT.md `## Lists`). The scoped face (fl_list_begin /
// fl_list_item_begin / fl_list_item_end / fl_list_end) is declared in <flowi/ui/ui_list.h>. The List reuses
// list_uniform's virtualization core.

#include <core/types.h>
#include <flowi/ui/ui_list.h>
#include <ui/list/list_api.h>
#include "../ui_selection.h"

typedef struct FlArena FlArena;

FlListContext* ui_list_create(FlArena* arena);
