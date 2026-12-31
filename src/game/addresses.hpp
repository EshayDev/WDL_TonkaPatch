#pragma once

#include <cstddef>

#include <string_view>

#include <Windows.h>

namespace game {
    struct Site {
        std::string_view bytes;
        size_t           offset;
    };

    // Resolve only requested features, in the loaded renderer rather than the launcher.
    // A missing or ambiguous pattern disables that site on this build.
    BYTE *find(HMODULE renderer, Site site);

    // Startup, cutscenes and frame limits (DX11 and DX12).
    inline constexpr Site intro_options {
        "80 3D ? ? ? ? 00 74 07 C6 86 B9 00 00 00 00 80 3D ? ? ? ? 00 74 07 C6 86 BA 00 00 00 00",
        0};
    inline constexpr Site cursor_policy {"0F B6 C1 09 F8 88 46 05 74 66 48 8B 0D ? ? ? ? 48 85 C9",
                                         0};
    inline constexpr Site cutscene_aspect {
        "0F 2E 05 ? ? ? ? ? 29 F3 0F 59 05 ? ? ? ? 8B 4F 04 0F 57 C9 F3 0F 2A C9", 7};
    inline constexpr Site frame_selector {
        "B8 1E 00 00 00 80 BE 3C 02 00 00 00 75 DE 80 BE 05 02 00 00 00 89 F8 75 D3", 5};
    inline constexpr Site frame_elapsed {
        "F2 0F 59 05 ? ? ? ? F2 0F 5A C0 0F 2E 05 ? ? ? ? 0F 83 ? ? ? ? 48 8D 5C 24 20 48 8B 3D",
        12};
    inline constexpr Site frame_yield {
        "E8 ? ? ? ? 48 8D 4C 24 20 FF 15 ? ? ? ? 48 8B 44 24 20 48 89 86 88 02 00 00 48 8B 86 48",
        0};
    inline constexpr Site online_dispatch {
        "83 47 0C FF 0F 84 34 01 00 00 85 ED 0F 85 3D 01 00 00 48 8B 0D ? ? ? ? E8 ? ? ? ? 80 78 29 00 0F 84 8F 00 00 00 41 C7 86 30 06 00 00 20 00 00 00",
        18};
    inline constexpr Site offline_transition {
        "4D 85 E4 75 AA 41 C7 86 30 06 00 00 21 00 00 00 4C 89 F1 E8 E3 CC FF FF 48 8B 0D", 5};

    // DX12 temporal rendering and graphics menu.
    inline constexpr Site temporal_vendor {
        "80 BC 24 A7 00 00 00 00 74 20 80 78 21 00 74 1A 8B 05 ? ? ? ? 85 C0 0F 84 ? ? ? ? 48 8B 3D ? ? ? ?",
        10};
    inline constexpr Site temporal_mode {
        "49 8B 8C 24 88 0B 00 00 48 85 C9 0F 84 A3 01 00 00 41 80 7E 63 00 0F 84 98 01 00 00 83 BD 48 03 00 00 07 0F 85 8B 01 00 00",
        28};
    inline constexpr Site temporal_scene {
        "4D 8B 85 D8 0A 00 00 49 8B 55 10 48 89 C1 E8 ? ? ? ? 49 89 B5 88 0B 00 00", 0};
    inline constexpr Site temporal_constructor {
        "56 57 53 48 81 EC 90 00 00 00 0F 29 B4 24 80 00 00 00 4C 89 C7 48 89 D3 48 89 CE 48 8B 05 ? ? ? ? 48 31 E0 48 89 44 24 78 E8 ? ? ? ? 48 8D 05 ? ? ? ? 48 89 06 48 89 5E 28 48 89 7E 30",
        0};
    inline constexpr Site temporal_manager {
        "48 8B 0D ? ? ? ? E9 ? ? ? ? CC CC CC CC 48 8B 05 ? ? ? ? 8A 40 11 C3", 0};
    inline constexpr Site temporal_available {
        "41 57 41 56 41 54 56 57 55 53 48 83 EC 50 48 8B 05 ? ? ? ? 48 31 E0 48 89 44 24 48 80 79 10 00 0F 84 A3 02 00 00",
        29};
    inline constexpr Site temporal_init {
        "E9 ? ? ? ? CC CC CC CC CC CC CC CC CC CC CC 48 89 D1 E9 ? ? ? ? CC CC CC CC CC CC CC CC 56 57 48 83 EC 28 48 89 CE 48 8B 05 ? ? ? ? 48 8B B8 88 00 00 00 48 89 D1 E8 ? ? ? ? 48 8B 4E 08 C7 44 24 20 13 00 00 00 48 89 C2 49 89 F8 45 31 C9 E8 ? ? ? ?",
        32};
    inline constexpr Site dlss_size {
        "8B 5C 24 3C 8B 44 24 30 44 8B 44 24 34 8B 4C 24 28 44 8B 7C 24 2C 8B 7C 24 38", 0};
    inline constexpr Site dlss_query {
        "45 89 CE 49 89 D4 48 89 CE C7 44 24 3C 00 00 00 00 C7 44 24 38 00 00 00 00", 0};
    inline constexpr Site dlss_preset {
        "49 8B F9 49 8B F0 8B EA 4C 8B F1 48 85 DB 75 07 B8 07 00 D0 BA EB 16 48 8B CB FF 15 ? ? ? ? 4C 8B CF 4C 8B C6 8B D5 49 8B CE FF D3",
        32};
    inline constexpr Site temporal_refresh {
        "48 8B 86 68 07 00 00 48 85 C0 74 0F F6 40 70 40 74 09 83 B8 E4 00 00 00 01 77 33 48 8B 86 88 07 00 00 B3 40 48 85 C0 74 2C",
        0};
    inline constexpr Site temporal_apply {
        "48 8B 8E 90 07 00 00 89 FA 45 31 C0 41 B9 03 00 00 00 E8 ? ? ? ? 48 8B 86 90 07 00 00 8A 48 70 80 E1 BF 08 D9",
        0};
    inline constexpr Site temporal_change {
        "83 B8 E4 00 00 00 03 0F 84 86 01 00 00 48 89 CE 48 8B 89 88 07 00 00 48 85 C9 74 50", 16};
    inline constexpr Site temporal_scale {
        "48 8B 86 A0 07 00 00 48 85 C0 74 5E F6 40 70 40 74 58 48 8B 88 E0 00 00 00", 0};

    // DX12 swapchain, camera and HUDless capture.
    inline constexpr Site frame_camera {
        "4C 89 64 24 20 48 89 D9 E8 ? ? ? ? 48 8B 86 C8 00 00 00 48 8B 56 38 48 8B 8E C0 00 00 00 48 89 93 40 36 00 00",
        13};
    inline constexpr Site frame_swap {
        "48 8B 4B 10 48 8B 93 C8 00 00 00 48 8B 01 4C 8D 84 24 80 00 00 00 4C 8D 4C 24 78 FF 50 50 89 C5",
        22};
    inline constexpr Site frame_resize {
        "44 8B 4F 24 8B 57 48 48 8B 39 89 44 24 28 44 89 54 24 20 FF 57 68 89 C7", 14};
    inline constexpr Site hud_close {
        "48 8B 03 48 89 D9 49 89 F8 FF 90 D0 00 00 00 48 8B 03 48 89 D9 FF 50 48", 9};
    inline constexpr Site hud_ui {
        "48 89 74 24 38 4C 89 5C 24 30 48 89 4C 24 28 C7 44 24 20 03 00 00 00 4C 89 D1 E8 ? ? ? ? 90",
        15};
    inline constexpr Site hud_batch {
        "89 D3 49 89 CE 8B 39 48 8B 49 18 48 8B 01 FF 90 D0 00 00 00 83 FF 03", 14};
    inline constexpr Site hud_submit_a {
        "4C 8B 07 8B 47 08 48 8B 1A 48 89 D1 89 C2 FF 53 50 8B 47 08 48 85 C0", 9};
    inline constexpr Site hud_submit_b {
        "49 8B 04 24 4C 89 E1 8B 94 24 60 01 00 00 4D 89 E8 FF 50 50 31 F6", 7};
    inline constexpr Site hud_draw_a {
        "48 8B 01 C7 44 24 20 00 00 00 00 44 89 FA 41 B8 01 00 00 00 45 89 F1 FF 50 60 48 8B 4C 24 48",
        14};
    inline constexpr Site hud_draw_b {
        "48 8B 01 44 89 74 24 20 C7 44 24 28 00 00 00 00 41 B8 01 00 00 00 FF 50 68 48 8B 4C 24 50",
        16};
    inline constexpr Site hud_draw_c {
        "48 8B 48 18 48 8B 01 44 89 74 24 20 C7 44 24 28 00 00 00 00 FF 50 68 48 8B 4C 24 50", 12};
    inline constexpr Site hud_draw_d {
        "48 8B 01 C7 44 24 20 00 00 00 00 44 89 FA 45 89 F1 FF 50 60 48 8B 4C 24 48", 11};
    inline constexpr Site hud_bind_a {
        "4C 0F 45 C0 48 8B 79 18 C1 EA 08 83 E2 0F 48 8B 07 48 89 6C 24 20 48 89 F9 45 31 C9 FF 90 70 01 00 00",
        22};
    inline constexpr Site hud_bind_b {
        "4C 0F 45 C3 48 8B 78 18 C1 EA 08 83 E2 0F 48 8B 07 48 89 4C 24 20 48 89 F9 45 31 C9 FF 90 70 01 00 00",
        22};
    inline constexpr Site hud_bind_c {
        "4C 0F 45 C7 48 8B 7A 18 C1 E8 08 83 E0 0F 4C 8B 17 48 89 4C 24 20 48 89 F9 89 C2 45 31 C9 41 FF 92 70 01 00 00",
        22};
    inline constexpr Site hud_bind_d {
        "4C 0F 45 C5 48 8B 78 18 C1 EA 08 83 E2 0F 48 8B 07 48 89 4C 24 20 48 89 F9 45 31 C9 FF 90 70 01 00 00",
        22};

    inline constexpr Site present {
        "48 8B 0C 07 48 8B 01 44 89 E2 41 89 E8 FF 50 40 89 C3 89 44 24 5C", 0};

    // Intel XeFG 1.3.1.78 only, never searched in a game renderer.
    inline constexpr Site xefg_constant_state {
        "89 54 24 20 4D 8B C6 48 8B D6 48 8B CF 48 8B C3 FF 15 A5 29 40 01", 0};
} // namespace game
