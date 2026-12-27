#pragma once

// Two pieces:
//   - FlSelectionRequest / FlSelectionRequestKind: the per-frame change unit a List emits.
//   - FlSelectionSet: the caller-owned opaque set of selected stable ids, with an apply that folds a batch of
//     requests in. It is opaque and arena-backed; pair create with destroy.
//
// The List keeps only the gesture anchor across frames; the resolved selection lives only here. The set
// interprets the u64 as pure identity, never as data.

#include "list/list_rows.h"
#include <core/types.h>
#include <flowi/ui/selection.h>
#include <flowi/ui/ui_selection.h> // @generated FlSelectionSet / fl_selection_set_* (api_gen)
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct FlArena FlArena;

void selection_set_apply_rows(FlSelectionSet* set, const FlSelectionRequest* reqs, u64 req_count, const ListRows* rows);

void selection_set_shift(FlSelectionSet* set, u64 after_id, u64 removed, u64 added);

#ifdef __cplusplus
}
#endif
