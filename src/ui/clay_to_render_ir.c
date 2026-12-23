// Translates Clay render output to the neutral render-command IR (see clay_to_render_ir.h).
//
// The translation stops at intent: the backend (render_ir.h consumer) is responsible
// for premultiplying, folding global_alpha, clamping/splitting corners, and resolving fonts/images.

#include "clay_to_render_ir.h"

#include <core/arena.h>
#include <core/perf_scope.h>
#include "external/clay/clay.h"
#include "font_cache.h"
#include "render_ir.h"
#include "render_ir_build.h"

#include <math.h>
#include <string.h>

// Clay value types carry channels as floats (0-255 by convention); the IR carries u8. Truncated with no
// premultiply or alpha fold.

static inline FlColor to_em_color(Clay_Color c) {
    return (FlColor) { (u8)c.r, (u8)c.g, (u8)c.b, (u8)c.a };
}

static inline FlRect to_em_rect(Clay_BoundingBox bb) {
    return (FlRect) { bb.x, bb.y, bb.width, bb.height };
}

static inline FlCornerRadius to_em_radius(Clay_CornerRadius r) {
    return (FlCornerRadius) { r.topLeft, r.topRight, r.bottomLeft, r.bottomRight };
}

static void clay_rectangle_to_ir(FlArena* arena, const Clay_RenderCommand* cmd) {
    const Clay_RectangleRenderData* rect = &cmd->renderData.rectangle;
    FlColor c = to_em_color(rect->backgroundColor);
    FlColor corners[4] = { c, c, c, c }; // solid fill = four equal corner colors
    ir_fill_rect(arena, to_em_rect(cmd->boundingBox), to_em_radius(rect->cornerRadius), corners, nullptr);
}

static void clay_border_to_ir(FlArena* arena, const Clay_RenderCommand* cmd) {
    const Clay_BorderRenderData* border = &cmd->renderData.border;
    ir_border_stroked(arena, to_em_rect(cmd->boundingBox), (f32)border->width.left, (f32)border->width.right,
                      (f32)border->width.top, (f32)border->width.bottom, to_em_radius(border->cornerRadius),
                      to_em_color(border->color), (FlStrokeStyle) { border->dashLen, border->gapLen });
}

static void clay_image_to_ir(FlArena* arena, const Clay_RenderCommand* cmd) {
    const Clay_ImageRenderData* image = &cmd->renderData.image;
    // ui_image_impl / ui_dynamic_image_impl stash an FlImageSource descriptor in Clay's imageData slot.
    const FlImageSource* source = (const FlImageSource*)image->imageData;
    if (source == nullptr) {
        return;
    }
    // FlCmdImage carries no corner radius, so a rounded Clay image loses its rounding through the IR.
    bool alpha_only = source->kind == FlImageKind_Dynamic && source->dynamic.alpha_only;
    ir_image(arena, *source, alpha_only ? FlImageMode_AlphaCoverage : FlImageMode_Color, to_em_rect(cmd->boundingBox),
             (FlRect) { 0 }, to_em_color(image->backgroundColor), (FlImageFilter)source->filter, nullptr);
}

// Splice one painter span. The painter records each element's primitives in element-local pixel
// space (origin 0,0) into a span referenced by the element's Clay CUSTOM command. Each span record is copied into
// the frame IR verbatim, its absolute position fields translated by the element's resolved rect origin
// (dx, dy). Widths, radii, sweeps, intensities, font sizes, and effect offsets are deltas/extents and are not
// translated.

typedef void (*SpliceTranslateFn)(void* payload, float dx, float dy);

static void shift_rect(FlRect* rect, float dx, float dy) {
    rect->x += dx;
    rect->y += dy;
}

static void splice_fill_rect(void* payload, float dx, float dy) {
    FlCmdFillRect* c = (FlCmdFillRect*)payload;
    shift_rect(&c->rect, dx, dy);
}

static void splice_border(void* payload, float dx, float dy) {
    shift_rect(&((FlCmdBorder*)payload)->rect, dx, dy);
}

static void splice_text_run(void* payload, float dx, float dy) {
    FlCmdTextRun* c = (FlCmdTextRun*)payload;
    FlGlyph* glyphs = (FlGlyph*)(c + 1);
    for (u32 i = 0; i < c->glyph_count; i++) {
        glyphs[i].x += dx;
        glyphs[i].y += dy;
    }
}

static void splice_image(void* payload, float dx, float dy) {
    shift_rect(&((FlCmdImage*)payload)->dst, dx, dy);
}

static void splice_clip_push(void* payload, float dx, float dy) {
    shift_rect(&((FlCmdClipPush*)payload)->rect, dx, dy);
}

static void splice_polyline(void* payload, float dx, float dy) {
    FlCmdPolyline* c = (FlCmdPolyline*)payload;
    c->baseline_y += dy;
    FlPolyPoint* pts = (FlPolyPoint*)(c + 1);
    for (u32 i = 0; i < c->point_count; i++) {
        pts[i].x += dx;
        pts[i].y += dy;
    }
}

static void splice_arc(void* payload, float dx, float dy) {
    FlCmdArc* c = (FlCmdArc*)payload;
    c->cx += dx;
    c->cy += dy;
}

static void splice_circle(void* payload, float dx, float dy) {
    FlCmdCircle* c = (FlCmdCircle*)payload;
    c->cx += dx;
    c->cy += dy;
}

static void splice_diamond(void* payload, float dx, float dy) {
    FlCmdDiamond* c = (FlCmdDiamond*)payload;
    c->cx += dx;
    c->cy += dy;
}

static void splice_bars(void* payload, float dx, float dy) {
    FlCmdBarSet* c = (FlCmdBarSet*)payload;
    c->baseline_y += dy;
    FlBar* bars = (FlBar*)(c + 1);
    for (u32 i = 0; i < c->bar_count; i++) {
        bars[i].x += dx;
    }
}

static const SpliceTranslateFn SPLICE_TRANSLATORS[] = {
    [FlCmd_FillRect] = splice_fill_rect,
    [FlCmd_Border] = splice_border,
    [FlCmd_TextRun] = splice_text_run,
    [FlCmd_Image] = splice_image,
    [FlCmd_ClipPush] = splice_clip_push,
    [FlCmd_Polyline] = splice_polyline,
    [FlCmd_Arc] = splice_arc,
    [FlCmd_Circle] = splice_circle,
    [FlCmd_Diamond] = splice_diamond,
    [FlCmd_Bar] = splice_bars,
};

// Snap to the device-pixel grid in absolute space, now that the element origin (carrying a fractional
// scroll offset or fractional DPI) is folded in.
static void splice_snap_fill_rect(FlCmdFillRect* c) {
    c->rect.x = roundf(c->rect.x);
    c->rect.y = roundf(c->rect.y);
    c->rect.w = roundf(c->rect.w);
    c->rect.h = roundf(c->rect.h);
}

static void splice_paint_record(FlArena* arena, const FlCmdHeader* rec, FlRect bounds) {
    fl_arena_align(arena, 8); // records start 8-aligned; byte_size is a multiple of 8 so the walk stays valid
    FlCmdHeader* dst = (FlCmdHeader*)arena_alloc_array(arena, u8, rec->byte_size);
    memcpy(dst, rec, rec->byte_size);

    void* payload = dst + 1;
    const u32 kind = dst->kind;
    if (kind >= sizeof_array(SPLICE_TRANSLATORS) || SPLICE_TRANSLATORS[kind] == nullptr) {
        return;
    }
    SPLICE_TRANSLATORS[kind](payload, bounds.x, bounds.y);
    if (kind == FlCmd_FillRect && (dst->flags & FL_SNAP_DEVICE_PX)) {
        splice_snap_fill_rect((FlCmdFillRect*)payload);
    } else if (kind == FlCmd_Image && (dst->flags & FL_IMAGE_FILL_ELEMENT)) {
        FlCmdImage* im = (FlCmdImage*)payload;
        im->dst.w = bounds.w;
        im->dst.h = bounds.h;
    }
}

static void clay_custom_to_ir(FlArena* arena, const Clay_RenderCommand* cmd) {
    const FlPaintSpan* span = (const FlPaintSpan*)cmd->renderData.custom.customData;
    if (span == nullptr) {
        return;
    }
    const FlRect bounds = to_em_rect(cmd->boundingBox);
    ir_clip_push(arena, bounds);
    for (const FlPaintSegment* seg = span->first; seg != nullptr; seg = seg->next) {
        const u8* p = (const u8*)seg->ir;
        const u8* end = p + seg->size;
        while (p < end) {
            const FlCmdHeader* rec = (const FlCmdHeader*)p;
            splice_paint_record(arena, rec, bounds);
            p += rec->byte_size;
        }
    }
    ir_clip_pop(arena);
}

static float text_baseline_y(Clay_BoundingBox bb, Clay_TextVerticalAlignment align, float ascender, float descender) {
    switch (align) {
        case CLAY_TEXT_VALIGN_TOP:
            return bb.y + ascender;
        case CLAY_TEXT_VALIGN_CENTER:
            return bb.y + bb.height / 2.0f + (ascender + descender) / 2.0f;
        case CLAY_TEXT_VALIGN_BOTTOM:
            return bb.y + bb.height + descender;
        default:
            return bb.y + bb.height;
    }
}

static void clay_text_to_ir(FlArena* arena, FlFontCache* font_cache, const Clay_RenderCommand* cmd) {
    const Clay_TextRenderData* text_data = &cmd->renderData.text;
    const Clay_BoundingBox bb = cmd->boundingBox;

    const char* text = text_data->stringContents.chars;
    int length = text_data->stringContents.length;
    if (length == 0 || text == nullptr) {
        return;
    }

    // Glyph list provides baseline metrics (ascender/descender).
    GlyphList glyph_list = font_cache_get_glyph_list(font_cache, text_data->fontId, text_data->fontSize);
    if (glyph_list.count == 0) {
        return;
    }

    float ascender = (float)glyph_list.ascender / 64.0f;
    float descender = (float)glyph_list.descender / 64.0f;
    float baseline_y = text_baseline_y(bb, text_data->verticalAlignment, ascender, descender);

    // 1:1 scale: layout already sizes glyphs at the resolved font size; there is no separate display zoom here.
    // Letter spacing is applied between glyphs (n−1 gaps), the same rule font_cache_measure_text and the painter
    // follow.
    ir_text_layout(arena, font_cache, text_data->fontId, font_cache_whole_px_to_q4(text_data->fontSize), 1.0f,
                   to_em_color(text_data->textColor), (FlString) { .data = text, .length = length }, bb.x, baseline_y,
                   (float)text_data->letterSpacing);
}

static void clay_scissor_start_to_ir(FlArena* arena, const Clay_RenderCommand* cmd) {
    ir_clip_push(arena, to_em_rect(cmd->boundingBox));
}

static void clay_scissor_end_to_ir(FlArena* arena, const Clay_RenderCommand* cmd) {
    (void)cmd;
    ir_clip_pop(arena);
}

typedef void (*ClayTranslateFn)(FlArena* arena, const Clay_RenderCommand* cmd);

static const ClayTranslateFn CLAY_TRANSLATORS[] = {
    [CLAY_RENDER_COMMAND_TYPE_RECTANGLE] = clay_rectangle_to_ir,
    [CLAY_RENDER_COMMAND_TYPE_IMAGE] = clay_image_to_ir,
    [CLAY_RENDER_COMMAND_TYPE_BORDER] = clay_border_to_ir,
    [CLAY_RENDER_COMMAND_TYPE_SCISSOR_START] = clay_scissor_start_to_ir,
    [CLAY_RENDER_COMMAND_TYPE_SCISSOR_END] = clay_scissor_end_to_ir,
    [CLAY_RENDER_COMMAND_TYPE_CUSTOM] = clay_custom_to_ir,
};

static void clay_command_to_ir(FlArena* arena, FlFontCache* font_cache, const Clay_RenderCommand* cmd) {
    const unsigned type = (unsigned)cmd->commandType;
    if (type == CLAY_RENDER_COMMAND_TYPE_TEXT) {
        clay_text_to_ir(arena, font_cache, cmd);
    } else if (type < sizeof_array(CLAY_TRANSLATORS) && CLAY_TRANSLATORS[type] != nullptr) {
        CLAY_TRANSLATORS[type](arena, cmd);
    }
}

void fl_clay_to_render_ir(FlArena* arena, FlFontCache* font_cache, Clay_RenderCommand* clay_commands, int clay_count) {
    perf_scope_function();

    for_count(i, clay_count) {
        clay_command_to_ir(arena, font_cache, &clay_commands[i]);
    }
}
