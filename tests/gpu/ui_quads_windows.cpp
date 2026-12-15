// The Direct3D 11 side of the ui_quads scene (ui_quads_scene.hpp): the draw pipeline's own shaders, states and
// buffers draw the quads into an RGBA8 target, and the result must match tests/gpu/golden/ui_quads.png, which the
// OpenGL ES test (ui_quads.cpp) reproduces on Linux; the slow ramp of the scene header, drawn on its own target, must
// follow its ramp row by row. To renew the golden after a shader or scene change, run with
// MAICORD_GPU_QUAD_CAPTURE=<file> set: the renders are written there as raw RGBA bytes (<file>, kWidth * kHeight * 4,
// and <file>.ramp) and tools/update_gpu_goldens.py turns the first into the PNG.
#include "maicord/render/d3d11/draw_pipeline.hpp"
#include "d3d_harness.hpp"
#include "ui_quads_scene.hpp"
#include "../support/test_output.hpp"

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

using d3d_harness::fail;

// Draws `count` quads over a cleared width x height RGBA8 target, with the frame constants of that size at the group
// `opacity`, and reads the target back into `pixels`.
bool draw(ID3D11Device* device, ID3D11DeviceContext* context, const D3D11DrawPipelineOwner& pipeline, u32 stride,
          ID3D11Buffer* background, u32 width, u32 height, float opacity, const ui_quads::Quad* quads, u32 count,
          u8* pixels) noexcept {
    D3D11_TEXTURE2D_DESC description{};
    description.Width = width;
    description.Height = height;
    description.MipLevels = description.ArraySize = description.SampleDesc.Count = 1;
    description.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    description.Usage = D3D11_USAGE_DEFAULT;
    description.BindFlags = D3D11_BIND_RENDER_TARGET;
    ID3D11Texture2D* target = nullptr;
    ID3D11RenderTargetView* view = nullptr;
    if (FAILED(device->CreateTexture2D(&description, nullptr, &target)) ||
        FAILED(device->CreateRenderTargetView(target, nullptr, &view)))
        return fail("render target");

    ui_quads::FrameConstants frame = ui_quads::frame_constants(width, height);
    frame.opacity = opacity;
    context->UpdateSubresource(pipeline.ui_frame_buffer, 0, nullptr, &frame, 0, 0);

    const D3D11_VIEWPORT viewport{0, 0, static_cast<float>(width), static_cast<float>(height), 0, 1};
    const D3D11_RECT scissor{0, 0, static_cast<LONG>(width), static_cast<LONG>(height)};
    const float blend_factor[4]{};
    context->OMSetRenderTargets(1, &view, nullptr);
    context->ClearRenderTargetView(view, ui_quads::kClear);
    context->RSSetViewports(1, &viewport);
    context->RSSetState(pipeline.ui_rasterizer_state);
    context->RSSetScissorRects(1, &scissor);
    context->OMSetBlendState(pipeline.ui_blend_state, blend_factor, 0xFFFFFFFFu);
    context->VSSetConstantBuffers(0, 1, &pipeline.ui_frame_buffer);
    ID3D11Buffer* pixel_constants[2] = {pipeline.ui_frame_buffer, background};
    context->PSSetConstantBuffers(0, 2, pixel_constants);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(context->Map(pipeline.instance_ring, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
        return fail("instance buffer map");
    copy_bytes(mapped.pData, quads, count * sizeof(ui_quads::Quad));
    context->Unmap(pipeline.instance_ring, 0);
    const UINT offset = 0;
    context->IASetInputLayout(pipeline.ui_input_layout);
    context->IASetVertexBuffers(0, 1, &pipeline.instance_ring, &stride, &offset);
    context->VSSetShader(pipeline.ui_vertex_shader, nullptr, 0);
    context->PSSetShader(pipeline.ui_pixel_shader, nullptr, 0);
    context->DrawInstanced(4, count, 0, 0);

    const bool read = d3d_harness::read_back(device, context, target, width, height, 4, pixels);
    com_release(view);
    com_release(target);
    return read || fail("frame readback");
}

bool run() noexcept {
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    if (!d3d_harness::create_device(&device, &context)) return fail("no Direct3D 11 device");

    D3D11DrawPipelineOwner pipeline{};
    const D3D11DrawPipelineConfig config{64, 48, 64, 16 * 64};
    if (!d3d11_draw_pipeline_create(&pipeline, device, config).ok()) return fail("draw pipeline creation");

    ID3D11Buffer* background = nullptr;
    if (!d3d_harness::constant_buffer(device, &ui_quads::kBackground, sizeof(ui_quads::kBackground), &background))
        return fail("background constants");
    if (!draw(device, context, pipeline, config.ui_instance_stride, background, ui_quads::kWidth, ui_quads::kHeight,
              ui_quads::kOpacity, ui_quads::kQuads, ui_quads::kQuadCount, g_pixels) ||
        !draw(device, context, pipeline, config.ui_instance_stride, background, ui_quads::kRampWidth,
              ui_quads::kRampHeight, 1, &ui_quads::kRamp, 1, g_ramp))
        return false;

    com_release(background);
    d3d11_draw_pipeline_release(&pipeline);
    com_release(context);
    com_release(device);

    // The ramp's row means follow it: the gradient is dithered, not banded.
    const u32 band = ui_quads::ramp_band_error(g_ramp);
    test_write_metric("ramp band error (centi-levels)=", band);

    WCHAR path[520];
    if (const u32 prefix = d3d_harness::capture_prefix(L"MAICORD_GPU_QUAD_CAPTURE", path, 520)) {
        if (!d3d_harness::write_file(path, g_pixels, sizeof(g_pixels)) ||
            !d3d_harness::write_capture(path, prefix, L".ramp", g_ramp, sizeof(g_ramp)))
            return fail("the capture file cannot be written");
        test_write_line("PASS captured the ui quads scene");
        return true;
    }
    if (band > ui_quads::kRampBandLimit) return fail("the slow gradient shows bands");
    if (!ui_quads::decode_png({kGolden, sizeof(kGolden)}, g_golden))
        return fail("the golden PNG does not decode");
    const ui_quads::Difference difference = ui_quads::compare(g_pixels, g_golden);
    test_write_metric("maximum channel difference=", difference.maximum);
    test_write_metric("psnr (centi-dB)=", static_cast<u64>(difference.psnr_db * 100));
    test_write_metric("pixels over tolerance=", difference.over_tolerance);
    if (!ui_quads::within_tolerance(difference))
        return fail("the render differs from tests/gpu/golden/ui_quads.png");
    test_write_line("PASS ui quads match the golden, the slow gradient is dithered");
    return true;
}

} // namespace
} // namespace maicord

extern "C" void maicord_gpu_ui_quads_windows_entry() { maicord::test_process_exit(maicord::run() ? 0 : 1); }
