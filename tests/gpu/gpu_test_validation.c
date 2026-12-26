// GPU smoke test: surface resolution, FBO readback, and texture upload input validation.

#include "gpu_test_common.h"

#if !defined(__APPLE__)

static int check_invalid_resolutions_rejected(FlRenderBackend* backend, FlArena* ir_arena, FlSurface* surface) {
    GpuShared* shared = (GpuShared*)backend->user_data;
    const int over_max = (int)shared->max_texture_size + 1;
    FlRenderFrame frame = test_frame();
    FlPixelReadback buf;

    const struct {
        int w;
        int h;
    } bad_dims[] = {
        { 0, 64 }, { 64, 0 }, { -16, 64 }, { over_max, 64 }, { 64, over_max },
    };

    for_count(i, sizeof_array(bad_dims)) {
        CHECK(backend->create_surface(backend->user_data, bad_dims[i].w, bad_dims[i].h) == nullptr,
              "create_surface must reject zero, negative, and oversized dimensions");
    }

    void* start = ir_rewind_begin(ir_arena);
    emit_solid_rect(ir_arena, (FlRect) { 8.0f, 8.0f, 32.0f, 32.0f }, red);
    ir_frame_render(backend, surface, &frame, ir_arena, start);
    GpuSurfaceTexture before = gpu_renderer_surface_texture(surface);

    for_count(i, sizeof_array(bad_dims)) {
        render_seam_change_resolution(backend, surface, bad_dims[i].w, bad_dims[i].h);
    }

    GpuSurfaceTexture after = gpu_renderer_surface_texture(surface);
    bool target_kept = after.handle == before.handle && after.width == 128 && after.height == 96;
    CHECK(target_kept, "invalid change_resolution must preserve the existing target texture and dims");

    bool read_ok = render_seam_read_pixels(backend, surface, &buf);
    CHECK(read_ok, "read_pixels must still succeed after rejected resizes");

    bool pixel_ok = pixel_color(pixel_at(&buf, 16, 16), red, 2.0f);
    CHECK(pixel_ok, "rejected change_resolution must preserve the previously rendered target contents");
    return 0;
}

static int check_incomplete_fbo_and_bad_uploads(FlRenderBackend* backend, FlArena* ir_arena, FlSurface* surface) {
    GpuShared* shared = (GpuShared*)backend->user_data;
    GpuSurface* surf = (GpuSurface*)surface;
    const GpuGl* gl = &shared->gl;
    FlPixelReadback buf = { 0 };

    gl->BindFramebuffer(GL_FRAMEBUFFER, surf->readback_fbo);
    gl->FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
    gl->BindFramebuffer(GL_FRAMEBUFFER, 0);

    CHECK(!render_seam_read_pixels(backend, surface, &buf), "read_pixels must return false on an incomplete FBO");

    gl->BindFramebuffer(GL_FRAMEBUFFER, surf->readback_fbo);
    gl->FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, surf->target_tex, 0);
    gl->BindFramebuffer(GL_FRAMEBUFFER, 0);
    CHECK(render_seam_read_pixels(backend, surface, &buf), "read_pixels must recover once the FBO is complete again");

    u8 pixels[32] = { 0 };
    const GpuTexUpload bad_uploads[] = {
        { .w = 2, .h = 2, .stride = 8, .bpp = 4, .format = GL_RGBA, .pixels = nullptr },
        { .w = 0, .h = 2, .stride = 8, .bpp = 4, .format = GL_RGBA, .pixels = pixels },
        { .w = 2, .h = 2, .stride = 4, .bpp = 4, .format = GL_RGBA, .pixels = pixels },
        { .w = UINT32_MAX / 2u, .h = 1, .stride = 0, .bpp = 4, .format = GL_RGBA, .pixels = pixels },
    };
    while (glGetError() != GL_NO_ERROR) {}
    for_count(i, sizeof_array(bad_uploads)) {
        tex_sub_image_strided(ir_arena, &bad_uploads[i]);
    }
    CHECK(glGetError() == GL_NO_ERROR, "invalid tex_sub_image_strided calls must emit no GL errors");

    // Seed a valid dynamic slot first, then verify oversized dims and same-shape bad stride do not upload.
    u8 valid_pixels[8 * 4 * 4];
    memset(valid_pixels, 255, sizeof(valid_pixels));
    const u32 uploads_before_seed = shared->cpu.dynamic_upload_count;
    FlRenderFrame frame = test_frame();
    void* seed_start = ir_rewind_begin(ir_arena);
    ir_image(ir_arena,
             (FlImageSource) { .kind = FlImageKind_Dynamic,
                               .dynamic = { .pixels = valid_pixels, .w = 8, .h = 4, .stride = 32 } },
             FlImageMode_Color, (FlRect) { 0.0f, 0.0f, 16.0f, 16.0f }, (FlRect) { 0 }, white, FlImageFilter_Linear,
             nullptr);
    ir_frame_render(backend, surface, &frame, ir_arena, seed_start);
    CHECK(shared->cpu.dynamic_upload_count == uploads_before_seed + 1u, "seed dynamic slot render must upload once");

    const u32 uploads_before = shared->cpu.dynamic_upload_count;
    const FlImageSource bad_slots[] = {
        { .kind = FlImageKind_Dynamic,
          .dynamic = { .pixels = pixels, .w = (u32)shared->max_texture_size + 1u, .h = 4, .stride = 0 } },
        { .kind = FlImageKind_Dynamic, .dynamic = { .pixels = valid_pixels, .w = 8, .h = 4, .stride = 4 } },
    };
    for_count(i, sizeof_array(bad_slots)) {
        void* start = ir_rewind_begin(ir_arena);
        ir_image(ir_arena, bad_slots[i], FlImageMode_Color, (FlRect) { 0.0f, 0.0f, 16.0f, 16.0f }, (FlRect) { 0 },
                 white, FlImageFilter_Linear, nullptr);
        ir_frame_render(backend, surface, &frame, ir_arena, start);
    }
    CHECK(glGetError() == GL_NO_ERROR, "rejected dynamic slot textures must emit no GL errors");
    CHECK(shared->cpu.dynamic_upload_count == uploads_before,
          "rejected dynamic slot textures must not increment dynamic_upload_count");
    return 0;
}

int run_surface_validation_tests(FlRenderBackend* backend, FlArena* ir_arena) {
    FlSurface* surface = backend->create_surface(backend->user_data, 128, 96);
    CHECK(surface != nullptr, "surface validation: valid 128x96 surface created");
    int rc = check_invalid_resolutions_rejected(backend, ir_arena, surface);
    if (rc == 0) {
        rc = check_incomplete_fbo_and_bad_uploads(backend, ir_arena, surface);
    }
    backend->destroy_surface(backend->user_data, surface);
    if (rc != 0) {
        return rc;
    }
    printf("gpu_smoke_test: surface & upload validation PASS\n");
    return 0;
}

#endif // !defined(__APPLE__)
