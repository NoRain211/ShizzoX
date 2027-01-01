// SPDX-License-Identifier: GPL-3.0-or-later
#include "d3d_presenter.h"
#include "d3d_draw_model.h"
#include "screenshot.h"

#include <SDL3/SDL.h>

#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <initializer_list>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
// The presenter reads settings with std::getenv; an empty value removes one.
#define setenv(name, value, overwrite) _putenv_s(name, value)
#define unsetenv(name) _putenv_s(name, "")
#endif

// screenshot.c reads the folder as wide characters on Windows.
static void setScreenshotDir(const std::filesystem::path &folder)
{
#ifdef _WIN32
    _wputenv_s(L"RECOMP_SCREENSHOT_DIR", folder.c_str());
#else
    setenv("RECOMP_SCREENSHOT_DIR", folder.c_str(), 1);
#endif
}

// The presenter falls back to fewer samples on a device without 4x.
static bool deviceHasMsaa4()
{
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) return false;
    SDL_GPUDevice *device = SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_MSL, false, nullptr);
    const bool supported = device != nullptr &&
        SDL_GPUTextureSupportsSampleCount(device, SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM, SDL_GPU_SAMPLECOUNT_4) &&
        SDL_GPUTextureSupportsSampleCount(device, SDL_GPU_TEXTUREFORMAT_D32_FLOAT_S8_UINT, SDL_GPU_SAMPLECOUNT_4);
    SDL_DestroyGPUDevice(device);
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    return supported;
}

static const RecompD3dPresenterConfig kTestConfig = {
    320u, 240u,
    RECOMP_D3D_PRESENTER_COLOR_FORMAT_BGRA8_UNORM,
    RECOMP_D3D_PRESENTER_DEPTH_FORMAT_D24S8
};

static bool expect(const char *label, RecompD3dPresenterError actual,
    RecompD3dPresenterError expected = RECOMP_D3D_PRESENTER_OK)
{
    if (actual == expected) return true;
    std::fprintf(stderr, "FAIL %s: actual=%u expected=%u\n", label,
        static_cast<unsigned>(actual), static_cast<unsigned>(expected));
    return false;
}

static RecompD3dPresenterCommand clearCommand()
{
    RecompD3dPresenterCommand command{};
    command.type = RECOMP_D3D_PRESENTER_COMMAND_CLEAR;
    command.data.clear = {true, true, false, 0xff204060u, 1.0f, 0u};
    return command;
}

static RecompD3dPresenterError tick(RecompD3dPresenter *presenter, uint32_t swap)
{
    auto command = clearCommand();
    const auto error = recomp_d3d_presenter_submit(presenter, &command);
    if (error != RECOMP_D3D_PRESENTER_OK) return error;
    command = {};
    command.type = RECOMP_D3D_PRESENTER_COMMAND_PRESENT;
    command.data.present = {5u, swap};
    return recomp_d3d_presenter_submit(presenter, &command);
}

static bool testCreateAndTicks()
{
    RecompD3dPresenter *presenter = nullptr;
    bool passed = expect("null config",
        recomp_d3d_presenter_create(nullptr, &presenter),
        RECOMP_D3D_PRESENTER_INVALID_ARGUMENT);

    RecompD3dPresenterConfig invalid_config = kTestConfig;
    invalid_config.width = 0;
    passed &= expect("zero width",
        recomp_d3d_presenter_create(&invalid_config, &presenter),
        RECOMP_D3D_PRESENTER_INVALID_ARGUMENT);

    if (!expect("create presenter", recomp_d3d_presenter_create(&kTestConfig, &presenter))) {
        return false;
    }

    RecompD3dPresenter *second = nullptr;
    passed &= expect("singleton check",
        recomp_d3d_presenter_create(&kTestConfig, &second),
        RECOMP_D3D_PRESENTER_ALREADY_INITIALIZED);

    // Thread check
    std::thread other([&] {
        passed &= expect("wrong thread check",
            tick(presenter, 1),
            RECOMP_D3D_PRESENTER_WRONG_THREAD);
    });
    other.join();

    // 5 ticks of Clear + Present
    for (uint32_t i = 1; i <= 5 && passed; ++i) {
        passed &= expect("tick", tick(presenter, i));
    }

    auto clear = clearCommand();
    passed &= expect("submit clear", recomp_d3d_presenter_submit(presenter, &clear));

    passed &= expect("release memory",
        recomp_d3d_presenter_release_memory(presenter, 0x00200000u, 4096u));

    recomp_d3d_presenter_report_draw_textures();

    passed &= expect("destroy presenter",
        recomp_d3d_presenter_destroy(&presenter));
    passed &= (presenter == nullptr);

    if (passed) {
        std::puts("PASS testCreateAndTicks");
    }
    return passed;
}

static bool testDraw()
{
    RecompD3dPresenter *presenter = nullptr;
    if (!expect("create for draw", recomp_d3d_presenter_create(&kTestConfig, &presenter))) {
        return false;
    }

    struct Vertex {
        float x, y, z, rhw;
        uint32_t diffuse;
        float u, v;
    };
    Vertex vertices[] = {
        {20.0f,  20.0f,  0.25f, 1.0f, 0xffff8040u, 0.0f, 0.0f},
        {200.0f, 20.0f,  0.25f, 1.0f, 0xffff8040u, 1.0f, 0.0f},
        {20.0f,  200.0f, 0.25f, 1.0f, 0xffff8040u, 0.0f, 1.0f},
        {200.0f, 200.0f, 0.25f, 1.0f, 0xffff8040u, 1.0f, 1.0f},
    };
    uint16_t indices[] = {0, 1, 2, 3};

    auto clear = clearCommand();
    bool passed = expect("draw clear", recomp_d3d_presenter_submit(presenter, &clear));

    RecompD3dPresenterCommand draw_cmd{};
    draw_cmd.type = RECOMP_D3D_PRESENTER_COMMAND_DRAW;
    auto &draw = draw_cmd.data.draw;
    draw.primitive_type = RECOMP_D3D_PT_TRIANGLESTRIP;
    draw.index_count = draw.vertex_count = 4;
    draw.triangle_count = 2;
    draw.vertex_stride = sizeof(Vertex);
    draw.fvf = 0x144u; // D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1
    draw.vertex_bytes = vertices;
    draw.index_bytes = indices;
    draw.blend.color_write_mask = 15;

    passed &= expect("submit 2D draw", recomp_d3d_presenter_submit(presenter, &draw_cmd));

    // Test FVF 0x104 (movie quad / UI: XYZRHW + TEX1 without diffuse) with linear BGRA texture
    struct VertexMovie {
        float x, y, z, rhw;
        float u, v;
    };
    VertexMovie movie_verts[] = {
        {0.0f,   0.0f,   0.0f, 1.0f, 0.0f, 0.0f},
        {320.0f, 0.0f,   0.0f, 1.0f, 1.0f, 0.0f},
        {0.0f,   240.0f, 0.0f, 1.0f, 0.0f, 1.0f},
        {320.0f, 240.0f, 0.0f, 1.0f, 1.0f, 1.0f},
    };
    uint32_t movie_pixels[4] = {0xff112233u, 0xff445566u, 0xff778899u, 0xffaabbccu};
    draw_cmd = {};
    draw_cmd.type = RECOMP_D3D_PRESENTER_COMMAND_DRAW;
    auto &draw_movie = draw_cmd.data.draw;
    draw_movie.primitive_type = RECOMP_D3D_PT_TRIANGLESTRIP;
    draw_movie.index_count = draw_movie.vertex_count = 4;
    draw_movie.triangle_count = 2;
    draw_movie.vertex_stride = sizeof(VertexMovie);
    draw_movie.fvf = 0x104u;
    draw_movie.vertex_bytes = movie_verts;
    draw_movie.index_bytes = indices;
    draw_movie.has_texture = true;
    draw_movie.texture.data = 0x82000000u;
    draw_movie.texture.format_byte = 0x12u; // Linear BGRA
    draw_movie.texture.linear = true;
    draw_movie.texture.width = 2;
    draw_movie.texture.height = 2;
    draw_movie.texture.pitch = 8;
    draw_movie.texture_bytes = movie_pixels;
    draw_movie.texture_byte_count = sizeof(movie_pixels);
    draw_movie.blend.blend_enable = false; // Opaque video
    passed &= expect("submit movie 0x104 draw", recomp_d3d_presenter_submit(presenter, &draw_cmd));

    // Present frame 1 so the draw and upload are completed before mutating guest texture
    RecompD3dPresenterCommand present_cmd{};
    present_cmd.type = RECOMP_D3D_PRESENTER_COMMAND_PRESENT;
    present_cmd.data.present.effective_flags = 5u;
    present_cmd.data.present.swap_counter = 1u;
    passed &= expect("present movie frame 1", recomp_d3d_presenter_submit(presenter, &present_cmd));

    // Re-upload modified video pixels to test linear BGRA dynamic cache update across frames
    movie_pixels[0] = 0xffffffffu;
    passed &= expect("submit movie frame 2 dynamic upload", recomp_d3d_presenter_submit(presenter, &draw_cmd));
    present_cmd.data.present.swap_counter = 2u;
    passed &= expect("present movie frame 2", recomp_d3d_presenter_submit(presenter, &present_cmd));

    // Test FVF 0x112 (3D mesh: XYZ + NORMAL + TEX1 with WVP transform)
    struct Vertex3D {
        float x, y, z;
        float nx, ny, nz;
        float u, v;
    };
    Vertex3D mesh_verts[] = {
        {-1.0f, -1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f},
        { 1.0f, -1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f},
        {-1.0f,  1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 1.0f},
        { 1.0f,  1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f},
    };
    draw_cmd = {};
    draw_cmd.type = RECOMP_D3D_PRESENTER_COMMAND_DRAW;
    auto &draw_3d = draw_cmd.data.draw;
    draw_3d.primitive_type = RECOMP_D3D_PT_TRIANGLESTRIP;
    draw_3d.index_count = draw_3d.vertex_count = 4;
    draw_3d.triangle_count = 2;
    draw_3d.vertex_stride = sizeof(Vertex3D);
    draw_3d.fvf = 0x112u;
    draw_3d.vertex_bytes = mesh_verts;
    draw_3d.index_bytes = indices;
    draw_3d.has_transform = true;
    draw_3d.transform[0] = draw_3d.transform[5] = draw_3d.transform[10] = draw_3d.transform[15] = 1.0f;
    draw_3d.depth.depth_test_enable = true;
    draw_3d.depth.depth_write_enable = true;
    draw_3d.depth.depth_func = RECOMP_D3D_COMPARE_LESS_EQUAL;
    draw_3d.blend.blend_enable = false;
    draw_3d.blend.color_write_mask = 15;
    passed &= expect("submit 3D 0x112 draw", recomp_d3d_presenter_submit(presenter, &draw_cmd));

    // Test vertex program with FVF 0x112
    draw_cmd = {};
    draw_cmd.type = RECOMP_D3D_PRESENTER_COMMAND_DRAW;
    auto &draw_prog = draw_cmd.data.draw;
    draw_prog.primitive_type = RECOMP_D3D_PT_TRIANGLESTRIP;
    draw_prog.index_count = draw_prog.vertex_count = 4;
    draw_prog.triangle_count = 2;
    draw_prog.vertex_stride = sizeof(Vertex3D);
    draw_prog.fvf = 0x112u;
    draw_prog.vertex_bytes = mesh_verts;
    draw_prog.index_bytes = indices;
    draw_prog.has_transform = true;
    draw_prog.blend.color_write_mask = 15;
    draw_prog.program_count = 3;
    const unsigned attributes[] = {0, 0, 9}, outputs[] = {0, 3, 9};
    for (unsigned i = 0; i < 3; ++i) {
        draw_prog.program[i][1] = (1u << 21) | (attributes[i] << 9) | 0x1bu;
        draw_prog.program[i][2] = (i == 1 ? 3u : 2u) << 26;
        draw_prog.program[i][3] = (15u << 12) | (1u << 11) | (outputs[i] << 3) | (i == 2 ? 1u : 0u);
    }
    draw_prog.program[1][1] |= 109u << 13;
    draw_prog.program_constants[58][0] = 2.0f;
    draw_prog.program_constants[58][1] = -2.0f;
    draw_prog.program_constants[58][2] = 1.0f;
    draw_prog.program_constants[59][0] = draw_prog.program_constants[59][1] = 1.5f;
    draw_prog.program_constants[109][0] = 1.0f;
    draw_prog.program_constants[109][3] = 1.0f;
    passed &= expect("submit vertex program draw", recomp_d3d_presenter_submit(presenter, &draw_cmd));

    // Smoke tests: the fog draws must build their shaders and submit; they
    // do not read pixels back (see docs/fog.md).
    // Vertex fog from specular alpha on pretransformed vertices.
    struct VertexSpecular {
        float x, y, z, rhw;
        uint32_t diffuse, specular;
        float u, v;
    };
    VertexSpecular specular_verts[] = {
        {20.0f,  20.0f,  0.5f, 1.0f, 0xffffffffu, 0x00000000u, 0.0f, 0.0f},
        {200.0f, 20.0f,  0.5f, 1.0f, 0xffffffffu, 0x80000000u, 1.0f, 0.0f},
        {20.0f,  200.0f, 0.5f, 1.0f, 0xffffffffu, 0x80000000u, 0.0f, 1.0f},
        {200.0f, 200.0f, 0.5f, 1.0f, 0xffffffffu, 0xff000000u, 1.0f, 1.0f},
    };
    draw_cmd = {};
    draw_cmd.type = RECOMP_D3D_PRESENTER_COMMAND_DRAW;
    auto &draw_fog = draw_cmd.data.draw;
    draw_fog.primitive_type = RECOMP_D3D_PT_TRIANGLESTRIP;
    draw_fog.index_count = draw_fog.vertex_count = 4;
    draw_fog.triangle_count = 2;
    draw_fog.vertex_stride = sizeof(VertexSpecular);
    draw_fog.fvf = 0x1C4u; // D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_SPECULAR | D3DFVF_TEX1
    draw_fog.vertex_bytes = specular_verts;
    draw_fog.index_bytes = indices;
    draw_fog.blend.color_write_mask = 15;
    draw_fog.fog = {true, false, 0u, 0xff8090a0u, 0.0f, 1.0f, 0.0f};
    passed &= expect("submit vertex fog draw", recomp_d3d_presenter_submit(presenter, &draw_cmd));

    // Linear range fog on a two-weight blended mesh.
    struct VertexBlend {
        float x, y, z;
        float w0, w1;
        float nx, ny, nz;
        float u, v;
    };
    VertexBlend blend_verts[] = {
        {-1.0f, -1.0f, 0.5f, 0.5f, 0.25f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f},
        { 1.0f, -1.0f, 0.5f, 0.5f, 0.25f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f},
        {-1.0f,  1.0f, 0.5f, 0.5f, 0.25f, 0.0f, 0.0f, 1.0f, 0.0f, 1.0f},
        { 1.0f,  1.0f, 0.5f, 0.5f, 0.25f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f},
    };
    draw_cmd = {};
    draw_cmd.type = RECOMP_D3D_PRESENTER_COMMAND_DRAW;
    auto &draw_range = draw_cmd.data.draw;
    draw_range.primitive_type = RECOMP_D3D_PT_TRIANGLESTRIP;
    draw_range.index_count = draw_range.vertex_count = 4;
    draw_range.triangle_count = 2;
    draw_range.vertex_stride = sizeof(VertexBlend);
    draw_range.fvf = 0x118u; // D3DFVF_XYZB2 | D3DFVF_NORMAL | D3DFVF_TEX1
    draw_range.vertex_bytes = blend_verts;
    draw_range.index_bytes = indices;
    draw_range.has_transform = true;
    draw_range.blend_weight_count = 2;
    for (float *m : {draw_range.transform, draw_range.blend_transforms[0], draw_range.blend_transforms[1],
                     draw_range.fog_world_view[0], draw_range.fog_world_view[1], draw_range.fog_world_view[2]}) {
        m[0] = m[5] = m[10] = m[15] = 1.0f;
    }
    draw_range.blend.color_write_mask = 15;
    draw_range.fog = {true, true, 3u, 0xff8090a0u, 0.25f, 0.75f, 0.0f};
    passed &= expect("submit range fog draw", recomp_d3d_presenter_submit(presenter, &draw_cmd));

    RecompD3dPresenterCommand pres_cmd{};
    pres_cmd.type = RECOMP_D3D_PRESENTER_COMMAND_PRESENT;
    pres_cmd.data.present = {5u, 1u};
    passed &= expect("draw present", recomp_d3d_presenter_submit(presenter, &pres_cmd));

    passed &= expect("destroy after draw", recomp_d3d_presenter_destroy(&presenter));
    if (passed) {
        std::puts("PASS testDraw");
    }
    return passed;
}

static bool testClose()
{
    RecompD3dPresenter *presenter = nullptr;
    if (!expect("create for close", recomp_d3d_presenter_create(&kTestConfig, &presenter))) {
        return false;
    }

    // Push close event
    SDL_Event event{};
    event.type = SDL_EVENT_WINDOW_CLOSE_REQUESTED;
    SDL_PushEvent(&event);

    RecompD3dPresenterError error = tick(presenter, 1);
    bool passed = expect("close status", error, RECOMP_D3D_PRESENTER_CLOSED);

    // Sticky close check
    passed &= expect("sticky close",
        recomp_d3d_presenter_submit(presenter, nullptr),
        RECOMP_D3D_PRESENTER_CLOSED);

    passed &= expect("destroy after close", recomp_d3d_presenter_destroy(&presenter));
    if (passed) {
        std::puts("PASS testClose");
    }
    return passed;
}

static bool testMsaa()
{
    setenv("RECOMP_D3D_MSAA", "4", 1);
    RecompD3dPresenter *presenter = nullptr;
    if (!expect("create for msaa", recomp_d3d_presenter_create(&kTestConfig, &presenter))) {
        unsetenv("RECOMP_D3D_MSAA");
        return false;
    }

    struct Vertex {
        float x, y, z, rhw;
        uint32_t diffuse;
        float u, v;
    };
    Vertex vertices[] = {
        {20.0f,  20.0f,  0.25f, 1.0f, 0xffff8040u, 0.0f, 0.0f},
        {200.0f, 20.0f,  0.25f, 1.0f, 0xffff8040u, 1.0f, 0.0f},
        {20.0f,  200.0f, 0.25f, 1.0f, 0xffff8040u, 0.0f, 1.0f},
        {200.0f, 200.0f, 0.25f, 1.0f, 0xffff8040u, 1.0f, 1.0f},
    };
    uint16_t indices[] = {0, 1, 2, 3};

    auto clear = clearCommand();
    bool passed = expect("msaa clear", recomp_d3d_presenter_submit(presenter, &clear));

    RecompD3dPresenterCommand draw_cmd{};
    draw_cmd.type = RECOMP_D3D_PRESENTER_COMMAND_DRAW;
    auto &draw = draw_cmd.data.draw;
    draw.primitive_type = RECOMP_D3D_PT_TRIANGLESTRIP;
    draw.index_count = draw.vertex_count = 4;
    draw.triangle_count = 2;
    draw.vertex_stride = sizeof(Vertex);
    draw.fvf = 0x144u;
    draw.vertex_bytes = vertices;
    draw.index_bytes = indices;
    draw.blend.color_write_mask = 15;
    passed &= expect("submit msaa 2D draw", recomp_d3d_presenter_submit(presenter, &draw_cmd));

    // Test backbuffer sampling under MSAA
    draw_cmd = {};
    draw_cmd.type = RECOMP_D3D_PRESENTER_COMMAND_DRAW;
    auto &draw_bb = draw_cmd.data.draw;
    draw_bb.primitive_type = RECOMP_D3D_PT_TRIANGLESTRIP;
    draw_bb.index_count = draw_bb.vertex_count = 4;
    draw_bb.triangle_count = 2;
    draw_bb.vertex_stride = sizeof(Vertex);
    draw_bb.fvf = 0x144u;
    draw_bb.vertex_bytes = vertices;
    draw_bb.index_bytes = indices;
    draw_bb.blend.color_write_mask = 15;
    draw_bb.has_texture = true;
    draw_bb.texture_is_backbuffer = true;
    draw_bb.texture.width = 320;
    draw_bb.texture.height = 240;
    draw_bb.texture.data = 0x80000000u;
    passed &= expect("submit msaa backbuffer sample draw", recomp_d3d_presenter_submit(presenter, &draw_cmd));

    RecompD3dPresenterCommand pres_cmd{};
    pres_cmd.type = RECOMP_D3D_PRESENTER_COMMAND_PRESENT;
    pres_cmd.data.present = {5u, 1u};
    passed &= expect("msaa present", recomp_d3d_presenter_submit(presenter, &pres_cmd));

    passed &= expect("destroy after msaa", recomp_d3d_presenter_destroy(&presenter));
    unsetenv("RECOMP_D3D_MSAA");

    if (passed) {
        std::puts("PASS testMsaa");
    }
    return passed;
}

// A shop's item preview: a 3D object drawn into a small target, then shown on
// the main one. MSAA must smooth its edges there too, and leave its depth
// test, its alpha and the pixels drawn before it alone.
static bool testObjectTarget(const char *msaa)
{
    namespace fs = std::filesystem;
    bool smooth = std::strcmp(msaa, "1") != 0;
    const fs::path shots = fs::temp_directory_path() / ("recomp-object-target-" + std::to_string(SDL_GetTicksNS()));
    setScreenshotDir(shots);
    setenv("RECOMP_D3D_MSAA", msaa, 1);
    RecompD3dPresenter *presenter = nullptr;
    bool passed = expect("create for object target", recomp_d3d_presenter_create(&kTestConfig, &presenter));
    unsetenv("RECOMP_D3D_MSAA");
    if (!passed) return false;

    constexpr uint32_t size = 240u;  // shown 1:1 on the 320x240 frame
    const uint16_t indices[] = {0, 1, 2, 3};
    const auto submit = [&](RecompD3dPresenterCommand &command) {
        passed &= expect("object target command", recomp_d3d_presenter_submit(presenter, &command));
    };
    const auto clear = [&](const RecompD3dPresenterTarget &target, bool color, uint32_t value) {
        auto command = clearCommand();
        command.data.clear.clear_color = color;
        command.data.clear.color = value;
        command.data.clear.target = target;
        submit(command);
    };
    struct Quad { float x, y, z, rhw; uint32_t diffuse; float u, v; };
    const auto quad = [&](const RecompD3dPresenterTarget &target, uint32_t diffuse, auto setup) {
        const float edge = static_cast<float>(size) - 0.5f;
        const Quad vertices[] = {{-0.5f, -0.5f, 0, 1, diffuse, 0, 0}, {edge, -0.5f, 0, 1, diffuse, 1, 0},
            {-0.5f, edge, 0, 1, diffuse, 0, 1}, {edge, edge, 0, 1, diffuse, 1, 1}};
        RecompD3dPresenterCommand command{};
        command.type = RECOMP_D3D_PRESENTER_COMMAND_DRAW;
        auto &draw = command.data.draw;
        draw.primitive_type = RECOMP_D3D_PT_TRIANGLESTRIP;
        draw.index_count = draw.vertex_count = 4;
        draw.triangle_count = 2;
        draw.vertex_stride = sizeof(Quad);
        draw.fvf = 0x144u;
        draw.vertex_bytes = vertices;
        draw.index_bytes = indices;
        draw.blend.color_write_mask = 15;
        draw.target = target;
        setup(draw);
        submit(command);
    };
    // The left part of the target, up to a slanted edge.
    const auto object = [&](const RecompD3dPresenterTarget &target, uint32_t diffuse, float z, auto setup) {
        struct Vertex { float x, y, z; uint32_t diffuse; };
        const Vertex vertices[] = {{-1.0f, 1.0f, z, diffuse}, {0.13f, 1.0f, z, diffuse},
            {-1.0f, -1.0f, z, diffuse}, {-0.24f, -1.0f, z, diffuse}};
        RecompD3dPresenterCommand command{};
        command.type = RECOMP_D3D_PRESENTER_COMMAND_DRAW;
        auto &draw = command.data.draw;
        draw.primitive_type = RECOMP_D3D_PT_TRIANGLESTRIP;
        draw.index_count = draw.vertex_count = 4;
        draw.triangle_count = 2;
        draw.vertex_stride = sizeof(Vertex);
        draw.fvf = 0x042u;
        draw.vertex_bytes = vertices;
        draw.index_bytes = indices;
        draw.has_transform = true;
        for (int i = 0; i < 4; ++i) draw.transform[i * 5] = 1.0f;
        draw.blend.color_write_mask = 15;
        draw.target = target;
        if (target.custom_depth) {
            draw.depth.depth_test_enable = draw.depth.depth_write_enable = true;
            draw.depth.depth_func = RECOMP_D3D_COMPARE_LESS_EQUAL;
        }
        setup(draw);
        submit(command);
    };
    uint32_t swap = 0u;
    const auto show = [&](const RecompD3dPresenterTarget &target) -> std::vector<uint32_t> {
        clear({}, true, 0xff0000ffu);
        quad({}, 0xffffffffu, [&](auto &draw) {
            draw.has_texture = true;
            draw.texture = target.color;
            draw.blend.blend_enable = true;
            draw.blend.src_factor = RECOMP_D3D_BLEND_SRC_ALPHA;
            draw.blend.dst_factor = RECOMP_D3D_BLEND_INV_SRC_ALPHA;
            draw.blend.op = RECOMP_D3D_BLEND_OP_ADD;
        });
        recomp_screenshot_request();
        RecompD3dPresenterCommand command{};
        command.type = RECOMP_D3D_PRESENTER_COMMAND_PRESENT;
        command.data.present = {5u, ++swap};
        submit(command);
        std::vector<uint32_t> pixels;
        std::error_code error;
        for (const auto &file : fs::directory_iterator(shots, error)) {
            SDL_Surface *loaded = SDL_LoadPNG(file.path().u8string().c_str());
            SDL_Surface *image = loaded ? SDL_ConvertSurface(loaded, SDL_PIXELFORMAT_ARGB8888) : nullptr;
            if (image != nullptr && image->w == 320 && image->h == 240) {
                pixels.resize(size * size);
                for (uint32_t y = 0; y < size; ++y)
                    std::memcpy(&pixels[y * size], static_cast<const uint8_t *>(image->pixels) + y * image->pitch, size * 4u);
            }
            SDL_DestroySurface(image);
            SDL_DestroySurface(loaded);
        }
        fs::remove_all(shots, error);
        return pixels;
    };
    const auto near = [](uint32_t a, uint32_t b) {
        for (int shift = 0; shift < 24; shift += 8)
            if (std::abs(static_cast<int>(a >> shift & 255u) - static_cast<int>(b >> shift & 255u)) > 2) return false;
        return true;
    };
    const auto check = [&](const char *name, const std::vector<uint32_t> &pixels, uint32_t inside, uint32_t outside) {
        size_t mixed = 0u;
        for (const uint32_t pixel : pixels) mixed += !near(pixel, inside) && !near(pixel, outside);
        std::printf("object target %s, MSAA %s: %zu smoothed pixels\n", name, msaa, mixed);
        if (pixels.size() != size * size || !near(pixels[size * 120u + 20u], inside) ||
            !near(pixels[size * 120u + 220u], outside) || (mixed > size / 2u) != smooth || mixed > size * 2u) {
            std::fprintf(stderr, "FAIL object target %s\n", name);
            passed = false;
        }
    };
    const auto plain = [](auto &) {};

    RecompD3dPresenterTarget target{};
    target.offscreen = target.custom_depth = true;
    target.color.data = 0x83000000u;
    target.color.format_byte = RECOMP_D3D_TEXTURE_FORMAT_A8R8G8B8;
    target.color.bits_per_pixel = 32u;
    target.color.render_target = true;
    target.color.width = target.color.height = size;
    target.depth = target.color;
    target.depth.data = 0x83200000u;
    target.depth.render_target = false;
    target.depth.depth = true;

    // Twice, as the object turns: an opaque object hides one drawn behind it later.
    for (int frame = 0; frame < 2; ++frame) {
        clear(target, true, 0u);
        object(target, 0xffffff00u, 0.25f, plain);
        object(target, 0xff00ff00u, 0.75f, plain);
        check("with depth", show(target), 0xffffff00u, 0xff0000ffu);
    }

    // Half-transparent glass with an alpha test keeps its alpha: no coverage dither.
    clear(target, true, 0u);
    object(target, 0x80ff0000u, 0.25f, [](auto &draw) {
        draw.depth.alpha_test_enable = true;
        draw.depth.alpha_func = RECOMP_D3D_COMPARE_GREATER;
    });
    check("glass", show(target), 0xff80007fu, 0xff0000ffu);

    // Without depth, over a picture drawn first, then with a depth-only clear.
    target.custom_depth = false;
    target.no_depth = true;
    target.color.data = 0x83400000u;
    clear(target, true, 0u);
    quad(target, 0xff406080u, plain);
    object(target, 0xffffff00u, 0.25f, plain);
    check("over a picture", show(target), 0xffffff00u, 0xff406080u);

    target.no_depth = false;
    target.custom_depth = true;
    target.color.data = 0x83600000u;
    target.depth.data = 0x83800000u;
    auto flat = target;
    flat.custom_depth = false;
    flat.no_depth = true;
    clear(flat, true, 0u);
    quad(flat, 0xff406080u, plain);
    clear(target, false, 0u);
    object(target, 0xffffff00u, 0.25f, plain);
    check("depth cleared alone", show(target), 0xffffff00u, 0xff406080u);

    // One target with ever new depth buffers runs out of multisample memory: it
    // must fall back whole, with its picture and its depth test, not lose either.
    target.color.data = 0x83a00000u;
    flat = target;
    flat.custom_depth = false;
    flat.no_depth = true;
    clear(flat, true, 0u);
    quad(flat, 0xff406080u, plain);
    for (uint32_t i = 0; i < 200u; ++i) {
        target.depth.data = 0x90000000u + i * 0x00100000u;
        clear(target, false, 0u);
    }
    object(target, 0xffffff00u, 0.25f, plain);
    object(target, 0xff00ff00u, 0.75f, plain);
    smooth = false;
    check("past the memory limit", show(target), 0xffffff00u, 0xff406080u);

    unsetenv("RECOMP_SCREENSHOT_DIR");
    passed &= expect("destroy after object target", recomp_d3d_presenter_destroy(&presenter));
    if (passed) std::puts("PASS testObjectTarget");
    return passed;
}

int main()
{
    // Run tests headless so no windows pop up during CI / test runs
    setenv("RECOMP_HEADLESS", "1", 1);
    recomp_d3d_presenter_set_immediate_present(false);

    // Windows CI machines have no Vulkan driver.
    const bool gpu = SDL_InitSubSystem(SDL_INIT_VIDEO) &&
        SDL_GPUSupportsShaderFormats(SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_MSL, nullptr);
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    if (!gpu) {
        std::puts("SKIP no SDL GPU device supports SPIR-V or MSL");
        return 77;
    }

    const bool msaa4 = deviceHasMsaa4();
    if (!msaa4) std::puts("SKIP the 4x MSAA cases: the device has no 4x color and depth targets");

    if (!testCreateAndTicks() || !testDraw() || !testMsaa() ||
        !testObjectTarget("1") || (msaa4 && !testObjectTarget("4")) || !testClose()) {
        std::fprintf(stderr, "SDL_GPU presenter tests failed!\n");
        return 1;
    }

    std::puts("All SDL_GPU presenter tests passed!");
    return 0;
}
