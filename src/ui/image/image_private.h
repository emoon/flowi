#pragma once

// Software-backend-private image representation: the planar/padded form a static image takes once it has been
// realized for the software renderer (separate R/G/B/A planes, one pixel of bilinear padding, stored in the TLSF
// cache), plus the cache entry and eviction-metadata structs. Included only by the software image backend
// (src/render/software/sr_image_*.c). Core code uses the neutral
// boundary in image_cache.h instead.

#include <core/core.h>
#include "image.h"
#include "image_cache.h"
#include <core/types.h>
#include <vfs/vfs.h>
#include <stdatomic.h>

typedef struct InternalImageData {
    u8* data;
    int width;         // Logical width (original dimensions)
    int height;        // Logical height (original dimensions)
    int padded_width;  // Actual buffer width (width + 1 for bilinear padding)
    int padded_height; // Actual buffer height (height + 1 for bilinear padding)
    int stride;        // Bytes per row (including padding)
    int channels;      // 1, 3, or 4
    FlImageFormat format;
    VfsOpStatus status;
} InternalImageData;

typedef struct ImageCacheEntry {
    CACHE_ALIGNED _Atomic u64 last_access_frame;
    ImageData public_data;
    size_t allocated_size;
    u64 mount_id;
    FlString relative_path;
    FlImageLoadOptions options;
    ImageHandle handle;
    VfsOpStatus status;
} ImageCacheEntry;

typedef struct EvictedImageEntry {
    u64 mount_id;
    FlString relative_path; // allocated from the cache's string allocator
    FlImageLoadOptions options;
    _Atomic u64 eviction_frame;
} EvictedImageEntry;

// SW-cache internal entry points, called from the SW image backend on the job worker thread.

/// Returns true if required_size (+ guard bytes) fits within the image cache's maximum TLSF allocation.
bool image_cache_can_fit_size(size_t required_size);

/// Allocate an entry in the image cache (copies the planar pixels into the TLSF pool)
ImageCacheEntry* image_cache_alloc_entry(InternalImageData* image);

/// Copy string using the image cache string allocator
FlString image_cache_copy_string(FlString str);

/// Called once the VFS has finished processing the image
void image_cache_mark_request_finished(ImageHandle handle, ImageCacheEntry* entry);
