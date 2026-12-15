// Draws the ui_quads scene (ui_quads_scene.hpp) with the GLSL translation of the ui shaders through the GPU API and
// compares it with tests/gpu/golden/ui_quads.png, which the Direct3D 11 side (ui_quads_windows.cpp) captured on
// Windows; then the scene with an empty constant slot, which must read zeros; then the slow ramp of the scene header,
// whose rows must follow it. MAICORD_GPU_QUAD_DUMP=<file> also writes these renders as raw RGBA bytes (<file> and
// <file>.ramp; tools/update_gpu_goldens.py converts the first), for inspecting a difference.
#include "maicord/core/log.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/gpu/api.hpp"
#include "capture_io.hpp"
#include "ui_quads_scene.hpp"
#include "../support/test_check.hpp"
#include "../support/test_readback.hpp"

namespace maicord {
namespace {

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wc++26-extensions"
alignas(16) constexpr u8 kGolden[] = {
#embed "golden/ui_quads.png"
};
#pragma clang diagnostic pop

u8 g_pixels[ui_quads::kWidth * ui_quads::kHeight * 4];
u8 g_golden[ui_quads::kWidth * ui_quads::kHeight * 4];
u8 g_ramp[ui_quads::kRampWidth * ui_quads::kRampHeight * 4];

void run() noexcept {
    GpuDevice* device = nullptr;
    GpuContext* context = nullptr;
    if (!gpu_ok(gpu_device_create(&device, &context))) {
        check(false, "device creation");
        return;
    }
    test_write_text("device: ");
    test_write_line(gpu_device_description(device));

    GpuTexture* target = nullptr;
    GpuRtv* view = nullptr;
    check(gpu_ok(gpu_texture_create(device,
                                    {ui_quads::kWidth, ui_quads::kHeight, GpuFormat::rgba8, GpuUsage::default_,
                                     gpu_bind_srv | gpu_bind_rtv},
                                    nullptr, &target)) &&
              gpu_ok(gpu_rtv_create(device, target, &view)),
          "render target");

    GpuBuffer* instances = nullptr;
    check(gpu_ok(gpu_buffer_create(device, {sizeof(ui_quads::kQuads), GpuUsage::dynamic, gpu_bind_vertex, false}, nullptr,
                                   &instances)),
          "instance buffer");
    GpuBuffer* frame = nullptr;
    const ui_quads::FrameConstants frame_constants = ui_quads::frame_constants();
    check(gpu_ok(gpu_buffer_create(device, {sizeof(frame_constants), GpuUsage::default_, gpu_bind_constant, false},
                                   &frame_constants, &frame)),
          "frame constants");
    GpuBuffer* background = nullptr;
    check(gpu_ok(gpu_buffer_create(device,
                                   {sizeof(ui_quads::kBackground), GpuUsage::default_, gpu_bind_constant, false},
                                   &ui_quads::kBackground, &background)),
          "background constants");

    // The elements of D3D11DrawPipeline's UI layout (draw_pipeline.cpp).
    const GpuInputElement elements[] = {{"RECT", 0, 0}, {"COLOR", 0, 16}, {"COLOR", 1, 32}, {"TEXCOORD", 0, 48}};
    GpuVertexShader* vertex_shader = nullptr;
    GpuInputLayout* layout = nullptr;
    bool layout_failed = false;
    check(gpu_ok(gpu_vertex_shader_create(device, ShaderId::ui_vertex, {elements, 4}, &vertex_shader, &layout,
                                          &layout_failed)),
          "ui vertex shader");
    GpuPixelShader* pixel_shader = nullptr;
    check(gpu_ok(gpu_pixel_shader_create(device, ShaderId::ui_pixel, &pixel_shader)), "ui pixel shader");
    GpuBlend* blend = nullptr;
    check(gpu_ok(gpu_blend_create(device,
                                  {GpuBlendFactor::one, GpuBlendFactor::inv_src_alpha, GpuBlendFactor::one,
                                   GpuBlendFactor::inv_src_alpha},
                                  &blend)),
          "premultiplied blend");
    GpuRaster* raster = nullptr;
    check(gpu_ok(gpu_raster_create(device, &raster)), "rasterizer");

    if (g_failures == 0) {
        void* mapped = gpu_map(context, instances, GpuMap::discard, nullptr);
        check(mapped != nullptr, "instance map");
        if (mapped) {
            copy_bytes(mapped, ui_quads::kQuads, sizeof(ui_quads::kQuads));
            gpu_unmap(context, instances);
        }
        gpu_clear_rtv(context, view, ui_quads::kClear);
        gpu_set_render_target(context, view);
        gpu_set_viewport(context, 0, 0, static_cast<float>(ui_quads::kWidth), static_cast<float>(ui_quads::kHeight));
        gpu_set_scissor(context, {0, 0, static_cast<i32>(ui_quads::kWidth), static_cast<i32>(ui_quads::kHeight)});
        gpu_set_raster(context, raster);
        const float no_factor[4] = {0, 0, 0, 0};
        gpu_set_blend(context, blend, no_factor);
        GpuBuffer* vertex_constants[1] = {frame};
        GpuBuffer* pixel_constants[2] = {frame, background};
        gpu_set_constants(context, GpuStage::vertex, 0, 1, vertex_constants);
        gpu_set_constants(context, GpuStage::pixel, 0, 2, pixel_constants);
        gpu_set_input_layout(context, layout);
        gpu_set_vertex_buffer(context, instances, sizeof(ui_quads::Quad), 0);
        gpu_set_shader(context, vertex_shader);
        gpu_set_shader(context, pixel_shader);
        gpu_draw_instanced(context, 4, ui_quads::kQuadCount, 0, 0);

        check(gpu_ok(test_readback(device, context, target, {0, 0, ui_quads::kWidth, ui_quads::kHeight}, g_pixels,
                                   ui_quads::kWidth * 4)),
              "readback");
        const char* dump_path = environment_get("MAICORD_GPU_QUAD_DUMP");
        if (dump_path && dump_path[0]) capture_io::write_file(dump_path, g_pixels, sizeof(g_pixels));
        const bool decoded = ui_quads::decode_png({kGolden, sizeof(kGolden)}, g_golden);
        check(decoded, "the golden PNG decodes");
        if (decoded) {
            const ui_quads::Difference difference = ui_quads::compare(g_pixels, g_golden);
            test_write_metric("maximum channel difference=", difference.maximum);
            test_write_metric("psnr (centi-dB)=", static_cast<u64>(difference.psnr_db * 100));
            test_write_metric("pixels over tolerance=", difference.over_tolerance);
            if (difference.over_tolerance) {
                test_write_metric("first pixel x=", difference.first_x);
                test_write_metric("first pixel y=", difference.first_y);
            }
            check(ui_quads::within_tolerance(difference), "the render matches tests/gpu/golden/ui_quads.png");
        }

        // An empty constant slot reads zeros, as in Direct3D 11: the renderer leaves the pixel b1 empty without a
        // background. GL leaves a block without a buffer undefined, and Mali's driver lost its queue on such a draw
        // (the draws after it drew nothing). The scene with b1 empty must equal the scene with a buffer of zeros
        // (g_pixels and g_golden are free again).
        const ui_quads::BackgroundConstants no_background{};
        GpuBuffer* zeros = nullptr;
        check(gpu_ok(gpu_buffer_create(device, {sizeof(no_background), GpuUsage::default_, gpu_bind_constant, false},
                                       &no_background, &zeros)),
              "zero background constants");
        GpuBuffer* const empty_slot[2] = {frame, nullptr};
        GpuBuffer* const zero_slot[2] = {frame, zeros};
        u8* const renders[2] = {g_pixels, g_golden};
        for (u32 pass = 0; pass < 2 && zeros; ++pass) {
            gpu_clear_rtv(context, view, ui_quads::kClear);
            gpu_set_constants(context, GpuStage::pixel, 0, 2, pass == 0 ? empty_slot : zero_slot);
            gpu_draw_instanced(context, 4, ui_quads::kQuadCount, 0, 0);
            check(gpu_ok(test_readback(device, context, target, {0, 0, ui_quads::kWidth, ui_quads::kHeight},
                                       renders[pass], ui_quads::kWidth * 4)),
                  "empty slot readback");
        }
        check(zeros && bytes_equal(g_pixels, g_golden, sizeof(g_pixels)),
              "a draw with an empty constant slot reads zeros");
        gpu_release(zeros);

        // The slow ramp on its own target at group opacity 1: its row means follow it (the gradient is dithered).
        GpuTexture* ramp_target = nullptr;
        GpuRtv* ramp_view = nullptr;
        const bool ramp_ready =
            gpu_ok(gpu_texture_create(device,
                                      {ui_quads::kRampWidth, ui_quads::kRampHeight, GpuFormat::rgba8,
                                       GpuUsage::default_, gpu_bind_srv | gpu_bind_rtv},
                                      nullptr, &ramp_target)) &&
            gpu_ok(gpu_rtv_create(device, ramp_target, &ramp_view));
        check(ramp_ready, "ramp render target");
        mapped = ramp_ready ? gpu_map(context, instances, GpuMap::discard, nullptr) : nullptr;
        if (mapped) {
            copy_bytes(mapped, &ui_quads::kRamp, sizeof(ui_quads::kRamp));
            gpu_unmap(context, instances);
            ui_quads::FrameConstants ramp_frame =
                ui_quads::frame_constants(ui_quads::kRampWidth, ui_quads::kRampHeight);
            ramp_frame.opacity = 1;
            gpu_update_buffer(context, frame, &ramp_frame, sizeof(ramp_frame));
            gpu_clear_rtv(context, ramp_view, ui_quads::kClear);
            gpu_set_render_target(context, ramp_view);
            gpu_set_viewport(context, 0, 0, static_cast<float>(ui_quads::kRampWidth),
                             static_cast<float>(ui_quads::kRampHeight));
            gpu_set_scissor(context,
                            {0, 0, static_cast<i32>(ui_quads::kRampWidth), static_cast<i32>(ui_quads::kRampHeight)});
            gpu_draw_instanced(context, 4, 1, 0, 0);
            check(gpu_ok(test_readback(device, context, ramp_target,
                                       {0, 0, ui_quads::kRampWidth, ui_quads::kRampHeight}, g_ramp,
                                       ui_quads::kRampWidth * 4)),
                  "ramp readback");
            if (dump_path && dump_path[0]) capture_io::dump(dump_path, ".ramp", g_ramp, sizeof(g_ramp));
            const u32 band = ui_quads::ramp_band_error(g_ramp);
            test_write_metric("ramp band error (centi-levels)=", band);
            check(band <= ui_quads::kRampBandLimit, "the slow gradient is dithered, not banded");
        }
        gpu_release(ramp_view);
        gpu_release(ramp_target);
    }
    gpu_release(raster);
    gpu_release(blend);
    gpu_release(pixel_shader);
    gpu_release(layout);
    gpu_release(vertex_shader);
    gpu_release(background);
    gpu_release(frame);
    gpu_release(instances);
    gpu_release(view);
    gpu_release(target);
    gpu_device_destroy(&device, &context);
}

} // namespace
} // namespace maicord

MAICORD_TEST_ENTRY(maicord_gpu_ui_quads_entry) {
    maicord::log_open();
    maicord::run();
    maicord::test_exit(maicord::g_failures, "maicord_gpu_ui_quads");
}
