#pragma once

// Painter: low-level drawing primitives for custom rendering.
//
// Direct drawing commands for custom effects (gradients, text shadows, dynamic/bitmap images, the
// optional-tier shapes) that aren't easily expressed through the standard widget system.
//
// Painter calls draw inside the open layout element's immediate-mode scope: each call records
// into that element's paint span, and fl_clay_to_render_ir splices the span into the frame at the element's
// Clay CUSTOM marker: at the element's z, under its child elements, bracketed by the live layout scissor
// stack. A painter call outside any open scope is a no-op.
//
// All coordinates are element-local logical (authoring) space and are scaled to actual pixels here, at emit
// time; the splice adds the element's resolved rect origin.

#include <core/types.h>
#include "render_ir.h"
#include <ui/ui_types.h>
#include <flowi/ui/text.h>
#include <stddef.h>

struct FlArena;
struct FlFontCache;

typedef struct Painter Painter;

Painter* painter_create(struct FlArena* arena);

// Releases the painter's IR arena. The Painter itself lives in the arena passed to painter_create.
void painter_destroy(Painter* p);

// What the painter needs to know about the frame it is about to record.
typedef struct PainterFrame {
    struct FlFontCache* font_cache;
    // ui_scale / text_scale: absolute, set by the app via ui_set_scale. Font handles carry authored sizes,
    // so text draws multiply text_scale in themselves; text_scale <= 0 means 1.0.
    // pixel_aspect: horizontal-to-vertical pixel aspect multiplier (<= 0 means 1.0, square pixels).
    float ui_scale;
    float text_scale;
    float pixel_aspect;
    // Per-frame state; can be the same arena used for Clay state.
    struct FlArena* state_arena;
} PainterFrame;

// Call before any painter operation this frame; resets the painter's internal arena.
void painter_begin_frame(Painter* p, PainterFrame frame);

// Update the painter's scale factors immediately.
void painter_set_scale(Painter* p, float ui_scale, float text_scale, float pixel_aspect);

// Painting scopes, driven by the layout begin/end seam.
//
// A scope is pushed/popped in lockstep with each layout element's begin/end. The first painter call inside an
// open scope lazily creates that element's paint span and attaches it to the element's Clay CUSTOM marker via
// custom_slot. Later calls append to the same span, so there is one marker per scope, not one per primitive. An
// empty scope attaches nothing, so non-painting elements incur no CUSTOM command.

// Push a painting scope. custom_slot is the address of the open layout element's CUSTOM customData field;
// the painter writes the span pointer through it on the scope's first paint. May be nullptr (scope records but
// attaches to nothing, e.g. an element the splice will not reach).
void painter_scope_push(Painter* p, void** custom_slot);

void painter_scope_pop(Painter* p);

// Number of open painting scopes. Painting records only when this is > 0.
u32 painter_scope_depth(const Painter* p);

// Internal dynamic-image draw for alpha-only images (FlImageMode_AlphaCoverage).
// Public fl_painter_dynamic_image rejects is_alpha_only.
void painter_dynamic_image_alpha(Painter* p, FlPainterDynamicImage draw);
