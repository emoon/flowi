#include "sr_image_backend.h"
#include <core/arena.h>
#include <core/log.h>
#include <core/simd.h>
#include <ui/image/image_decode.h>
#include <ui/image/image_private.h>
#include <ui/image/image_registry.h>
#include <ui/image/image_system.h>
#include <core/memory.h>
#include <limits.h>
#include "sr_image_convert.h"

typedef struct PaddedImageShape {
    int padded_width;
    int padded_height;
    int padded_stride;
    int pixel_count;
    size_t padded_size;
} PaddedImageShape;

// Validates decoded dimensions, input stride, and padded planar/interleaved byte counts before scratch allocation.
static bool sw_validate_padded_shape(const InternalImageData* image, PaddedImageShape* out) {
    if (!image->data || image->width <= 0 || image->height <= 0 || image->channels <= 0 || image->channels > 4) {
        return false;
    }

    int min_input_stride = 0;
    if (!image_checked_stride(image->width, (size_t)image->channels, &min_input_stride)
        || image->stride < min_input_stride) {
        return false;
    }

    if (image->width == INT_MAX || image->height == INT_MAX) {
        return false;
    }

    const int padded_w = image->width + 1;
    const int padded_h = image->height + 1;
    int padded_stride = 0;
    size_t padded_pixels = 0;
    size_t padded_size = 0;
    if (!image_checked_stride(padded_w, (size_t)image->channels, &padded_stride)
        || !image_checked_pixel_size(padded_w, padded_h, 1, &padded_pixels) || padded_pixels > INT_MAX
        || !image_checked_pixel_size(padded_w, padded_h, (size_t)image->channels, &padded_size)
        || padded_size > (size_t)INT_MAX || !image_cache_can_fit_size(padded_size)) {
        return false;
    }

    *out = (PaddedImageShape) {
        .padded_width = padded_w,
        .padded_height = padded_h,
        .padded_stride = padded_stride,
        .pixel_count = (int)padded_pixels,
        .padded_size = padded_size,
    };
    return true;
}

// Adds one extra pixel at the end of each line and duplicates the last line, for bilinear filtering.
// Handles strided input data (after border detection).

static void pad_image_for_bilinear(InternalImageData* image_data, const PaddedImageShape* shape, FlArena* arena) {
    const int channels = image_data->channels;
    const size_t input_stride = (size_t)image_data->stride;
    const size_t padded_stride = (size_t)shape->padded_stride;
    const size_t bytes_to_copy = (size_t)image_data->width * (size_t)channels;
    const size_t simd_bytes = (bytes_to_copy / 16) * 16;

    u8* padded_data = arena_alloc_array(arena, u8, shape->padded_size);

    const u8* src = image_data->data;
    u8* dst = padded_data;

    for_count(y, image_data->height) {
        const u8* src_line = src + (size_t)y * input_stride;
        u8* dst_line = dst + (size_t)y * padded_stride;

        for (size_t i = 0; i < simd_bytes; i += 16) {
            u8x16 src_chunk = u8x16_load_unaligned(src_line, (int)i);
            u8x16_store_unaligned(src_chunk, dst_line, (int)i);
        }

        for (size_t i = simd_bytes; i < bytes_to_copy; i++) {
            dst_line[i] = src_line[i];
        }

        // Duplicate last pixel of the line
        for_count(c, channels) {
            dst_line[bytes_to_copy + (size_t)c] = src_line[bytes_to_copy - (size_t)channels + (size_t)c];
        }
    }

    // Duplicate the last line
    u8* last_dst_line = dst + (size_t)image_data->height * padded_stride;
    memory_copy(last_dst_line, padded_stride, dst + (size_t)(image_data->height - 1) * padded_stride, padded_stride);

    image_data->data = padded_data;
    image_data->padded_width = shape->padded_width;
    image_data->padded_height = shape->padded_height;
    image_data->stride = shape->padded_stride;
}

// Split interleaved pixels into separate R, G, B (and A) planes. Single-channel images are already planar.

static void deinterleave_image(InternalImageData* image_data, const PaddedImageShape* shape, FlArena* arena) {
    const int source_channels = image_data->channels;
    const size_t pixel_count = (size_t)shape->pixel_count;

    if (source_channels == 1) {
        image_data->format = FlImageFormat_Deinterleaved;
        return;
    }

    u8* new_data = arena_alloc_array(arena, u8, shape->padded_size);

    u8* r_buffer = new_data;
    u8* g_buffer = r_buffer + pixel_count;
    u8* b_buffer = g_buffer + pixel_count;
    u8* a_buffer = (source_channels == 4) ? b_buffer + pixel_count : nullptr;

    const PlanarPlanes planes = {
        .r = r_buffer,
        .g = g_buffer,
        .b = b_buffer,
        .a = a_buffer,
        .keep_alpha = source_channels == 4,
    };
    sr_deinterleave_pixels(image_data->data, shape->pixel_count, source_channels, &planes);

    image_data->data = new_data;
    image_data->format = FlImageFormat_Deinterleaved;
    image_data->stride = shape->padded_stride;
}

static FlImageFormat decoded_image_format(int channels) {
    if (channels == 1) {
        return FlImageFormat_Alpha;
    }
    return (channels == 3) ? FlImageFormat_RGB : FlImageFormat_RGBA;
}

static InternalImageData internal_image_from_decoded(const FlImageDecodeResult* decoded) {
    return (InternalImageData) {
        .data = decoded->pixels,
        .width = decoded->width,
        .height = decoded->height,
        .padded_width = decoded->width,
        .padded_height = decoded->height,
        .stride = decoded->stride,
        .channels = decoded->channels,
        .format = decoded_image_format(decoded->channels),
        .status = VFS_STATE_SUCCESS,
    };
}

static FlImageLoadOptions load_options_from_request(const FlImageLoadRequest* request, FlImageFormat target_format) {
    return (FlImageLoadOptions) {
        .target_width = request->decode_options.target_width,
        .target_height = request->decode_options.target_height,
        .svg_scale_factor = request->decode_options.svg_scale_factor,
        .resize_filter = (request->decode_options.resize_filter == ImageDecodeResizeFilter_Nearest)
                             ? FlResizeFilter_Nearest
                             : FlResizeFilter_Linear,
        .background_mode = (request->thumbnail_options.background_mode == ImageDecodeBackgroundMode_Tint)
                               ? FlBackgroundMode_Tint
                               : FlBackgroundMode_Regular,
        .svg_preserve_aspect_ratio = request->decode_options.preserve_aspect_ratio,
        .detect_black_border = request->thumbnail_options.detect_black_border,
        .format = target_format,
    };
}

// SW backend prepare_image seam. Runs on a job worker thread after image_decode() completes.

bool sw_prepare_image(void* user_data, FlImageLoadRequestId request_id, const FlImageDecodeResult* decoded,
                      FlArena* scratch, const FlImageLoadRequest* request) {
    (void)user_data;

    if (!decoded) {
        log_error("sw_prepare_image: decode was null for '%.*s' (request_id=%u)", (int)request->relative_path.length,
                  request->relative_path.data, (unsigned)request_id);
        image_registry_remove((ImageHandle)request_id);
        return false;
    }

    InternalImageData temp_data = internal_image_from_decoded(decoded);
    PaddedImageShape shape;
    if (!sw_validate_padded_shape(&temp_data, &shape)) {
        log_error("sw_prepare_image: invalid, overflowing, or oversized dimensions for '%.*s' (request_id=%u, %dx%d, "
                  "stride=%d, ch=%d)",
                  (int)request->relative_path.length, request->relative_path.data, (unsigned)request_id,
                  temp_data.width, temp_data.height, temp_data.stride, temp_data.channels);
        image_registry_remove((ImageHandle)request_id);
        return false;
    }

    pad_image_for_bilinear(&temp_data, &shape, scratch);

    // Regular images get deinterleaved, background images (Tint/Center) stay interleaved
    FlImageFormat target_format = FlImageFormat_Default;
    if (request->thumbnail_options.background_mode == ImageDecodeBackgroundMode_Regular) {
        target_format = FlImageFormat_Deinterleaved;
        deinterleave_image(&temp_data, &shape, scratch);
    }

    ImageCacheEntry* entry = image_cache_alloc_entry(&temp_data);
    if (!entry) {
        log_error("sw_prepare_image: cache alloc failed for '%.*s' (request_id=%u, %dx%d, ch=%d)",
                  (int)request->relative_path.length, request->relative_path.data, (unsigned)request_id,
                  temp_data.padded_width, temp_data.padded_height, temp_data.channels);
        image_registry_remove((ImageHandle)request_id);
        return false;
    }

    entry->public_data.format = temp_data.format;
    entry->public_data.width = temp_data.width;
    entry->public_data.height = temp_data.height;
    entry->public_data.channels = temp_data.channels;

    entry->options = load_options_from_request(request, target_format);
    entry->status = VFS_STATE_SUCCESS;
    entry->mount_id = request->mount ? vfs_mount_get_id(request->mount) : 0;
    entry->relative_path = image_cache_copy_string(request->relative_path);

    image_cache_mark_request_finished((ImageHandle)request_id, entry);

    return true;
}
