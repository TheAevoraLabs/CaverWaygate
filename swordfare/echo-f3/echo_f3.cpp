// SPDX-License-Identifier: GPL-3.0-only
// PROJECT ECHO — ECHO-01 Native F3 Debug HUD Backport for Stock ARM64 Caver
// Credit: Quantum Creeper / Aevora Labs

#include "../sre-sdk/sre_v1.h"

#include <cstddef>
#include <cstdint>

namespace {

struct Vector2 {
    float x;
    float y;
};

struct Vector3 {
    float x;
    float y;
    float z;
};

struct Rectangle {
    float x;
    float y;
    float width;
    float height;
};

struct Color {
    uint8_t r;
    uint8_t g;
    uint8_t b;
    uint8_t a;
};

struct Matrix4 {
    float m[16];
};

struct SharedPtrRaw {
    void* px;
    void* pn;
};

struct FontGlyph {
    int index;        // +0
    int character;    // +4
    Rectangle rect;   // +8
    int advance;      // +24
    Rectangle uvRect; // +28
};
static_assert(sizeof(FontGlyph) == 44, "Font::Glyph must be 44 bytes");

struct RawSprite {
    uint8_t storage[88];
};
static_assert(sizeof(RawSprite) == 88, "Caver::Sprite must be 88 bytes");

inline Color MakeColor(uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
    return Color{r, g, b, a};
}

inline float ClampMin(float v, float lo) { return v < lo ? lo : v; }
inline float ClampMax(float v, float hi) { return v > hi ? hi : v; }

// Explicit AAPCS64 indirect-result (x8) call bridges so we never depend on
// compiler heuristics for non-trivial C++ return types.
inline void CallSret0(void (*fn)(), void* out) {
    register void* x8 __asm__("x8") = out;
    __asm__ volatile(
        "blr %1"
        : "+r"(x8)
        : "r"(fn)
        : "x0", "x1", "x2", "x3", "x4", "x5", "x6", "x7",
          "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17",
          "x30", "memory", "cc");
}

inline void CallSret1(void (*fn)(), void* out, void* arg0) {
    register void* x0 __asm__("x0") = arg0;
    register void* x8 __asm__("x8") = out;
    __asm__ volatile(
        "blr %2"
        : "+r"(x0), "+r"(x8)
        : "r"(fn)
        : "x1", "x2", "x3", "x4", "x5", "x6", "x7",
          "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17",
          "x30", "memory", "cc");
}

template <typename T>
inline T ReadAt(const void* base, size_t offset) {
    T val{};
    const auto* src = reinterpret_cast<const uint8_t*>(base) + offset;
    __builtin_memcpy(&val, src, sizeof(T));
    return val;
}

// Read NDK libc++ std::__ndk1::basic_string<char> safely without linking libc++.
inline void ReadNdkString(const void* str_obj, char* out, size_t out_cap) {
    if (!str_obj || out_cap == 0) {
        if (out_cap) out[0] = '\0';
        return;
    }
    const uint8_t first = ReadAt<uint8_t>(str_obj, 0);
    const char* data = nullptr;
    size_t len = 0;
    if ((first & 1u) == 0u) {
        len = static_cast<size_t>(first >> 1);
        data = reinterpret_cast<const char*>(str_obj) + 1;
    } else {
        len = ReadAt<size_t>(str_obj, 8);
        data = ReadAt<const char*>(str_obj, 16);
    }
    if (!data || len == 0) {
        out[0] = '\0';
        return;
    }
    if (len >= out_cap) len = out_cap - 1;
    __builtin_memcpy(out, data, len);
    out[len] = '\0';
}

} // namespace

// Stock Caver & Bionic & GlossHook imports
extern "C" {
int snprintf(char* s, size_t n, const char* fmt, ...);

int GlossInit(void);
void* GlossHookByName(const char* lib_name, const char* sym_name,
                      void* new_func, void** old_func, void* callback);
int GlossHookDelete(void* handle);

// Caver stock symbols (mangled)
void _ZN5Caver7GUIView18SetOrthoProjectionEPNS_16RenderingContextERKNS_7Matrix4E(
    void* gui_view, void* ctx, const Matrix4* transform);
void _ZN5Caver16RenderingContext17SetIdentityMatrixEv(void* ctx);
void _ZN5Caver16RenderingContext18SetBlendingEnabledEb(void* ctx, bool enabled);
void _ZN5Caver16RenderingContext12SetBlendFuncEjj(void* ctx, unsigned int src, unsigned int dst);
void _ZN5Caver16RenderingContext10UseProgramEj(void* ctx, unsigned int program);
void _ZN5Caver16RenderingContext12WhiteTextureEv(void); // sret via x8

void _ZN5Caver4Font15SmallSystemFontEv(void); // sret via x8
void _ZN5Caver4Font16SmallDefaultFontEv(void); // sret via x8
int _ZN5Caver4Font29KerningBetweenGlyphsAtIndicesEii(void* font, int a, int b);

void _ZN5Caver6Sprite4InitERKN5boost13intrusive_ptrINS_7TextureEEEiib(
    RawSprite* sprite, void* const* texture_intrusive_ptr, int max_faces, int max_verts, bool has_color);
void _ZN5Caver6Sprite5ClearEv(RawSprite* sprite);
void _ZN5Caver6Sprite12AddRectangleERKNS_9RectangleES3_RKNS_5ColorE(
    RawSprite* sprite, const Rectangle* rect, const Rectangle* uv_rect, const Color* color);
void _ZNK5Caver6Sprite4DrawEPNS_16RenderingContextE(const RawSprite* sprite, void* ctx);
void _ZN5Caver6SpriteD2Ev(RawSprite* sprite);

void* _ZN5Caver14TextureLibrary13sharedLibraryEv(void);
int _ZN5Caver14TextureLibrary13TotalByteSizeEv(void* lib);

int _ZN5Caver12MeshInstance22NumStaticVerticesDrawnEv(void);
int _ZN5Caver12MeshInstance23NumSkinnedVerticesDrawnEv(void);
int _ZN5Caver12MeshInstance17NumTrianglesDrawnEv(void);
void _ZN5Caver12MeshInstance17ResetDrawCountersEv(void);

void _ZN5Caver13GameSceneView15ToggleDebugInfoEv(void* view);

int _Z6lua_gcP9lua_Stateii(void* L, int what, int data);
int _Z10lua_gettopP9lua_State(void* L);
}

namespace {

constexpr float kOuterMargin = 8.0f;
constexpr float kLineHeight = 14.0f;
constexpr float kRowGap = 1.0f;
constexpr float kSectionGap = 4.0f;
constexpr float kPillPadX = 5.0f;
constexpr int kLuaGcCount = 3; // LUA_GCCOUNT

using UpdateFn = void (*)(void* view, float dt);
using DrawRectFn = void (*)(void* view, void* ctx, const Rectangle* rect, const Matrix4* transform);
using VoidViewFn = void (*)(void* view);

struct EchoState {
    void* active_view = nullptr;
    void* hook_update = nullptr;
    void* hook_draw = nullptr;
    void* hook_reset = nullptr;
    void* hook_dtor = nullptr;
    UpdateFn orig_update = nullptr;
    DrawRectFn orig_draw = nullptr;
    VoidViewFn orig_reset = nullptr;
    VoidViewFn orig_dtor = nullptr;

    bool resources_init = false;
    SharedPtrRaw font_sp{nullptr, nullptr};
    void* white_texture = nullptr;
    RawSprite quad_sprite{};
    RawSprite text_sprite{};

    SwordfareTelemetrySnapshotV1 telemetry{};
    uint32_t last_orig_debug_seq = 0;
    bool has_telemetry = false;
};

EchoState g_echo;

void EnsureResourcesInitialized(void* ctx) {
    if (g_echo.resources_init) return;
    if (!ctx) return;

    void* white_tex = nullptr;
    CallSret1(_ZN5Caver16RenderingContext12WhiteTextureEv, &white_tex, ctx);
    SharedPtrRaw font_sp{nullptr, nullptr};
    CallSret0(_ZN5Caver4Font15SmallSystemFontEv, &font_sp);
    void* font_tex = font_sp.px ? ReadAt<void*>(font_sp.px, 24) : nullptr;
    if (!font_tex) {
        font_sp = SharedPtrRaw{nullptr, nullptr};
        CallSret0(_ZN5Caver4Font16SmallDefaultFontEv, &font_sp);
        font_tex = font_sp.px ? ReadAt<void*>(font_sp.px, 24) : nullptr;
    }
    if (!white_tex || !font_sp.px || !font_tex) return;

    __builtin_memset(&g_echo.quad_sprite, 0, sizeof(g_echo.quad_sprite));
    __builtin_memset(&g_echo.text_sprite, 0, sizeof(g_echo.text_sprite));

    _ZN5Caver6Sprite4InitERKN5boost13intrusive_ptrINS_7TextureEEEiib(
        &g_echo.quad_sprite, &white_tex, 512 * 2, 512 * 4, true);
    _ZN5Caver6Sprite4InitERKN5boost13intrusive_ptrINS_7TextureEEEiib(
        &g_echo.text_sprite, &font_tex, 4096 * 2, 4096 * 4, true);

    g_echo.white_texture = white_tex;
    g_echo.font_sp = font_sp;
    g_echo.resources_init = true;
}

float MeasureTextWidth(const char* text) {
    void* font = g_echo.font_sp.px;
    if (!font || !text || !text[0]) return 0.0f;

    const auto* glyphs_begin = ReadAt<const FontGlyph*>(font, 32);
    const auto* glyphs_end = ReadAt<const FontGlyph*>(font, 40);
    const size_t glyphs_count = (glyphs_end >= glyphs_begin)
        ? static_cast<size_t>(glyphs_end - glyphs_begin) : 0;

    const auto* idx_begin = ReadAt<const int*>(font, 56);
    const auto* idx_end = ReadAt<const int*>(font, 64);
    const size_t idx_count = (idx_end >= idx_begin)
        ? static_cast<size_t>(idx_end - idx_begin) : 0;

    float pen_x = 0.0f;
    int prev_glyph = -1;
    for (size_t i = 0; text[i] != '\0'; ++i) {
        const unsigned char ch = static_cast<unsigned char>(text[i]);
        if (static_cast<size_t>(ch) >= idx_count) continue;
        const int glyph_idx = idx_begin[ch];
        if (glyph_idx < 0 || static_cast<size_t>(glyph_idx) >= glyphs_count) continue;
        if (prev_glyph >= 0) {
            pen_x += static_cast<float>(
                _ZN5Caver4Font29KerningBetweenGlyphsAtIndicesEii(font, prev_glyph, glyph_idx));
        }
        pen_x += static_cast<float>(glyphs_begin[glyph_idx].advance);
        prev_glyph = glyph_idx;
    }
    return pen_x;
}

void DrawSolidRect(const Rectangle& rect, const Color& color) {
    if (rect.width <= 0.0f || rect.height <= 0.0f || color.a == 0) return;
    const Rectangle uv{0.0f, 0.0f, 1.0f, 1.0f};
    _ZN5Caver6Sprite12AddRectangleERKNS_9RectangleES3_RKNS_5ColorE(
        &g_echo.quad_sprite, &rect, &uv, &color);
}

void DrawBorderedPanel(const Rectangle& rect, const Color& fill,
                       const Color& border, float bw = 1.0f) {
    DrawSolidRect(rect, fill);
    if (bw <= 0.0f || border.a == 0) return;
    const float b = ClampMax(bw, ClampMax(rect.width, rect.height) * 0.5f);
    DrawSolidRect(Rectangle{rect.x, rect.y, rect.width, b}, border);
    DrawSolidRect(Rectangle{rect.x, rect.y + rect.height - b, rect.width, b}, border);
    const float inner_h = ClampMin(rect.height - b * 2.0f, 0.0f);
    DrawSolidRect(Rectangle{rect.x, rect.y + b, b, inner_h}, border);
    DrawSolidRect(Rectangle{rect.x + rect.width - b, rect.y + b, b, inner_h}, border);
}

float DrawGlyphRun(float x, float y, const char* text, const Color& color, float shadow_scale = 0.85f) {
    void* font = g_echo.font_sp.px;
    if (!font || !text || !text[0]) return x;

    const auto* glyphs_begin = ReadAt<const FontGlyph*>(font, 32);
    const auto* glyphs_end = ReadAt<const FontGlyph*>(font, 40);
    const size_t glyphs_count = (glyphs_end >= glyphs_begin)
        ? static_cast<size_t>(glyphs_end - glyphs_begin) : 0;

    const auto* idx_begin = ReadAt<const int*>(font, 56);
    const auto* idx_end = ReadAt<const int*>(font, 64);
    const size_t idx_count = (idx_end >= idx_begin)
        ? static_cast<size_t>(idx_end - idx_begin) : 0;

    const float raw_a = static_cast<float>(color.a) * shadow_scale;
    const uint8_t shadow_a = static_cast<uint8_t>(ClampMax(ClampMin(raw_a, 0.0f), 255.0f));
    const Color shadow_color = MakeColor(0, 0, 0, shadow_a);

    float pen_x = x;
    int prev_glyph = -1;
    for (size_t i = 0; text[i] != '\0'; ++i) {
        const unsigned char ch = static_cast<unsigned char>(text[i]);
        if (static_cast<size_t>(ch) >= idx_count) continue;
        const int glyph_idx = idx_begin[ch];
        if (glyph_idx < 0 || static_cast<size_t>(glyph_idx) >= glyphs_count) continue;

        if (prev_glyph >= 0) {
            pen_x += static_cast<float>(
                _ZN5Caver4Font29KerningBetweenGlyphsAtIndicesEii(font, prev_glyph, glyph_idx));
        }

        const FontGlyph& g = glyphs_begin[glyph_idx];
        Rectangle gr = g.rect;
        gr.x += pen_x;
        gr.y += y;

        if (shadow_a > 0) {
            Rectangle sr = gr;
            sr.x += 1.0f;
            sr.y -= 1.0f;
            _ZN5Caver6Sprite12AddRectangleERKNS_9RectangleES3_RKNS_5ColorE(
                &g_echo.text_sprite, &sr, &g.uvRect, &shadow_color);
        }
        _ZN5Caver6Sprite12AddRectangleERKNS_9RectangleES3_RKNS_5ColorE(
            &g_echo.text_sprite, &gr, &g.uvRect, &color);

        pen_x += static_cast<float>(g.advance);
        prev_glyph = glyph_idx;
    }
    return pen_x;
}

float ComputeBaselineY(float box_y, float box_h) {
    void* font = g_echo.font_sp.px;
    if (!font) return box_y + 2.0f;
    const Rectangle bbox = ReadAt<Rectangle>(font, 92);
    const float font_center = bbox.y + bbox.height * 0.5f;
    return box_y + box_h * 0.5f - font_center;
}

void DrawSectionHeader(bool is_left, float left_x, float right_edge_x, float min_y,
                       float& col_y, const char* title) {
    if (col_y < min_y || !title || !title[0]) return;
    char hdr[64];
    snprintf(hdr, sizeof(hdr), "[%s]", title);
    const float hdr_w = MeasureTextWidth(hdr) + kPillPadX * 2.0f;
    const float hdr_x = is_left ? left_x : (right_edge_x - hdr_w);
    DrawSolidRect(Rectangle{hdr_x, col_y, hdr_w, kLineHeight}, MakeColor(22, 28, 42, 200));
    DrawGlyphRun(hdr_x + kPillPadX, ComputeBaselineY(col_y, kLineHeight),
                 hdr, MakeColor(150, 205, 255, 255));
    col_y -= (kLineHeight + kRowGap);
}

void DrawEntryRow(bool is_left, float left_x, float right_edge_x, float min_y,
                  float& col_y, const char* label, const char* value, const Color& val_color) {
    if (col_y < min_y) return;
    char prefix[48];
    if (label && label[0]) {
        snprintf(prefix, sizeof(prefix), "%s: ", label);
    } else {
        prefix[0] = '\0';
    }
    const float prefix_w = MeasureTextWidth(prefix);
    const float val_w = MeasureTextWidth(value);
    const float pill_w = prefix_w + val_w + kPillPadX * 2.0f;
    const float pill_x = is_left ? left_x : (right_edge_x - pill_w);

    DrawSolidRect(Rectangle{pill_x, col_y, pill_w, kLineHeight}, MakeColor(10, 12, 18, 175));
    const float baseline_y = ComputeBaselineY(col_y, kLineHeight);
    float pen_x = pill_x + kPillPadX;
    if (prefix[0]) {
        pen_x = DrawGlyphRun(pen_x, baseline_y, prefix, MakeColor(168, 180, 202, 255));
    }
    if (value && value[0]) {
        DrawGlyphRun(pen_x, baseline_y, value, val_color);
    }
    col_y -= (kLineHeight + kRowGap);
}

void DrawFrameGraph(float right_edge_x, float bottom_y, float max_width) {
    const auto& t = g_echo.telemetry;
    const float header_h = 14.0f;
    const float plot_h = 52.0f;
    const float pad = 5.0f;
    const float panel_h = header_h + plot_h + pad * 2.0f;
    const float bar_step = 2.0f;
    const float desired_w = static_cast<float>(SWORDF_TELEMETRY_MAX_SAMPLES_V1) * bar_step + pad * 2.0f;
    const float panel_w = ClampMax(max_width, desired_w);
    if (panel_w < 60.0f) return;

    const float panel_x = right_edge_x - panel_w;
    const float panel_y = bottom_y;
    DrawBorderedPanel(Rectangle{panel_x, panel_y, panel_w, panel_h},
                      MakeColor(10, 12, 18, 195),
                      MakeColor(65, 82, 115, 160), 1.0f);

    const float plot_x = panel_x + pad;
    const float plot_y = panel_y + pad;
    const float plot_w = panel_w - pad * 2.0f;

    const float max_ms = 50.0f;
    const float y60 = plot_y + (16.67f / max_ms) * plot_h;
    const float y30 = plot_y + (33.33f / max_ms) * plot_h;
    DrawSolidRect(Rectangle{plot_x, y60, plot_w, 1.0f}, MakeColor(85, 220, 125, 95));
    DrawSolidRect(Rectangle{plot_x, y30, plot_w, 1.0f}, MakeColor(245, 190, 75, 95));

    const uint32_t cap_bars = static_cast<uint32_t>(plot_w / bar_step);
    const uint32_t avail = (t.sample_count <= SWORDF_TELEMETRY_MAX_SAMPLES_V1)
        ? t.sample_count : SWORDF_TELEMETRY_MAX_SAMPLES_V1;
    const uint32_t max_bars = avail < cap_bars ? avail : cap_bars;
    const uint32_t start_idx = avail - max_bars;

    float worst_in_win = 0.0f;
    float latest_ms = 0.0f;
    for (uint32_t i = 0; i < max_bars; ++i) {
        const float ms = t.frame_samples_ms[start_idx + i];
        if (ms > worst_in_win) worst_in_win = ms;
        latest_ms = ms;

        const float clamped = ClampMax(ClampMin(ms, 0.5f), max_ms);
        const float bar_h = ClampMin((clamped / max_ms) * plot_h, 1.0f);
        const float bar_x = plot_x + static_cast<float>(i) * bar_step;

        Color bar_color = MakeColor(85, 220, 125, 225);
        if (ms > 33.33f) {
            bar_color = MakeColor(245, 95, 95, 235);
        } else if (ms > 16.67f) {
            bar_color = MakeColor(245, 190, 75, 230);
        }
        DrawSolidRect(Rectangle{bar_x, plot_y, ClampMin(bar_step - 0.5f, 1.0f), bar_h}, bar_color);
    }

    char hdr[96];
    snprintf(hdr, sizeof(hdr), "Frame ms  %.1f / max %.1f", latest_ms, worst_in_win);
    const float hdr_y = ComputeBaselineY(plot_y + plot_h + 1.0f, header_h);
    DrawGlyphRun(plot_x, hdr_y, hdr, MakeColor(210, 222, 240, 255));
}

void FormatByteSize(int bytes, char* out, size_t cap) {
    if (bytes < 0) {
        snprintf(out, cap, "n/a");
    } else if (bytes <= 999999) {
        snprintf(out, cap, "%.2f kB", static_cast<float>(bytes) / 1000.0f);
    } else {
        snprintf(out, cap, "%.2f MB", static_cast<float>(bytes) / 1000000.0f);
    }
}

void RenderF3Overlay(void* view, void* ctx, const Matrix4* transform) {
    if (!view || !ctx || !transform) return;
    EnsureResourcesInitialized(ctx);
    if (!g_echo.resources_init) return;

    const auto& t = g_echo.telemetry;
    const bool expanded = (t.f3_mode == SWORDF_F3_EXPANDED_V1);

    _ZN5Caver7GUIView18SetOrthoProjectionEPNS_16RenderingContextERKNS_7Matrix4E(view, ctx, transform);
    _ZN5Caver16RenderingContext17SetIdentityMatrixEv(ctx);
    _ZN5Caver16RenderingContext18SetBlendingEnabledEb(ctx, true);
    _ZN5Caver16RenderingContext12SetBlendFuncEjj(ctx, 0x302u, 0x303u);
    _ZN5Caver16RenderingContext10UseProgramEj(ctx, 3u);

    _ZN5Caver6Sprite5ClearEv(&g_echo.quad_sprite);
    _ZN5Caver6Sprite5ClearEv(&g_echo.text_sprite);

    const Rectangle bounds = ReadAt<Rectangle>(view, 148);
    const float view_w = bounds.width > 1.0f ? bounds.width : 480.0f;
    const float view_h = bounds.height > 1.0f ? bounds.height : 320.0f;
    const float top_y = bounds.y + view_h - kOuterMargin - kLineHeight;
    const float left_x = bounds.x + kOuterMargin;
    const float right_edge_x = bounds.x + view_w - kOuterMargin;
    const float min_y = bounds.y + kOuterMargin;

    float left_y = top_y;
    float right_y = top_y;

    // Extract stock guest state safely from verified offsets
    void* ctrl = ReadAt<void*>(view, 256); // GameSceneView::m_sceneController
    void* dbg_overlay = ReadAt<void*>(view, 288); // GameSceneView::m_debugInfoOverlay
    void* game_state = ctrl ? ReadAt<void*>(ctrl, 8) : nullptr;
    void* scene = ctrl ? ReadAt<void*>(ctrl, 32) : nullptr;
    void* hero = ctrl ? ReadAt<void*>(ctrl, 216) : nullptr;
    void* char_ctrl = ctrl ? ReadAt<void*>(ctrl, 224) : nullptr;
    void* hero_entity = ctrl ? ReadAt<void*>(ctrl, 232) : nullptr;

    char level_name[64] = "(none)";
    if (game_state) {
        char tmp[64];
        ReadNdkString(reinterpret_cast<const uint8_t*>(game_state) + 248, tmp, sizeof(tmp));
        if (tmp[0]) snprintf(level_name, sizeof(level_name), "%s", tmp);
    }
    const size_t obj_count = scene ? ReadAt<size_t>(scene, 200) : 0; // Scene+184+16
    const int colliders = scene ? ReadAt<int>(scene, 256) : 0;

    // Draw counters: respect DebugInfoOverlay mode 1 ownership
    int static_verts = 0, skinned_verts = 0, tris = 0;
    const bool dbg_owns_counters = dbg_overlay && (ReadAt<int>(dbg_overlay, 372) == 1);
    if (dbg_owns_counters) {
        static_verts = ReadAt<int>(dbg_overlay, 360);
        skinned_verts = ReadAt<int>(dbg_overlay, 364);
        tris = ReadAt<int>(dbg_overlay, 368);
    } else {
        static_verts = _ZN5Caver12MeshInstance22NumStaticVerticesDrawnEv();
        skinned_verts = _ZN5Caver12MeshInstance23NumSkinnedVerticesDrawnEv();
        tris = _ZN5Caver12MeshInstance17NumTrianglesDrawnEv();
        _ZN5Caver12MeshInstance17ResetDrawCountersEv();
    }

    char buf[160];

    // --- LEFT COLUMN: Engine / Host ---
    if (expanded) {
        DrawSectionHeader(true, left_x, right_edge_x, min_y, left_y, "Engine / Host");
        snprintf(buf, sizeof(buf), "Swordfare / %s -> %s", t.host_arch, t.guest_arch);
        DrawEntryRow(true, left_x, right_edge_x, min_y, left_y, "Runtime", buf, MakeColor(145, 225, 255));
        snprintf(buf, sizeof(buf), "%s, ELF 1.4.13 (%s)", t.backend_name, t.elf_sha256_prefix);
        DrawEntryRow(true, left_x, right_edge_x, min_y, left_y, "Guest", buf, MakeColor(180, 220, 255));
        snprintf(buf, sizeof(buf), "%s", t.elf_build_id_prefix[0] ? t.elf_build_id_prefix : "n/a");
        DrawEntryRow(true, left_x, right_edge_x, min_y, left_y, "BuildID", buf, MakeColor(195, 208, 228));
        left_y -= kSectionGap;
    } else {
        snprintf(buf, sizeof(buf), "Swordfare (%s->%s) - %s",
                 t.host_arch, t.guest_arch, t.backend_name);
        DrawEntryRow(true, left_x, right_edge_x, min_y, left_y, "Engine", buf, MakeColor(145, 225, 255));
    }

    // --- LEFT COLUMN: Performance ---
    if (expanded) DrawSectionHeader(true, left_x, right_edge_x, min_y, left_y, "Performance");
    Color fps_col = MakeColor(145, 235, 155);
    if (t.host_fps > 0.0f && t.host_fps < 30.0f) fps_col = MakeColor(255, 120, 120);
    else if (t.host_fps > 0.0f && t.host_fps < 55.0f) fps_col = MakeColor(255, 205, 105);
    snprintf(buf, sizeof(buf), "%.1f fps (%.2f ms)", t.host_fps, t.total_ms);
    DrawEntryRow(true, left_x, right_edge_x, min_y, left_y, "FPS", buf, fps_col);

    if (expanded) {
        snprintf(buf, sizeof(buf), "in %.1f, upd %.1f, drw %.1f, prs %.1f ms",
                 t.input_ms, t.update_ms, t.draw_ms, t.present_ms);
        DrawEntryRow(true, left_x, right_edge_x, min_y, left_y, "Stage", buf, MakeColor(195, 220, 245));
        snprintf(buf, sizeof(buf), "%.1f avg, %.1f p95, %.1f p99, %.1f max",
                 t.mean_ms, t.p95_ms, t.p99_ms, t.worst_ms);
        DrawEntryRow(true, left_x, right_edge_x, min_y, left_y, "Frame", buf, MakeColor(215, 225, 240));
        snprintf(buf, sizeof(buf), "miss %.1f%% (>16.67 ms)", t.missed_budget_pct);
        DrawEntryRow(true, left_x, right_edge_x, min_y, left_y, "Budget", buf, MakeColor(215, 225, 240));
    }
    left_y -= kSectionGap;

    // --- LEFT COLUMN: Scene / Hero ---
    if (ctrl) {
        if (expanded) DrawSectionHeader(true, left_x, right_edge_x, min_y, left_y, "Scene / Hero");
        if (expanded) {
            snprintf(buf, sizeof(buf), "%s [%zu objs, %d cols]", level_name, obj_count, colliders);
        } else {
            snprintf(buf, sizeof(buf), "%s [%zu objs]", level_name, obj_count);
        }
        DrawEntryRow(true, left_x, right_edge_x, min_y, left_y, "Scene", buf, MakeColor(225, 235, 250));

        if (hero) {
            const Vector3 pos = ReadAt<Vector3>(hero, 128);
            snprintf(buf, sizeof(buf), "%.2f / %.2f / %.2f", pos.x, pos.y, pos.z);
            DrawEntryRow(true, left_x, right_edge_x, min_y, left_y, "XYZ", buf, MakeColor(255, 242, 175));

            if (expanded) {
                const Vector2 vel = ReadAt<Vector2>(hero, 120);
                snprintf(buf, sizeof(buf), "%.1f / %.1f u/s", vel.x, vel.y);
                DrawEntryRow(true, left_x, right_edge_x, min_y, left_y, "Vel", buf, MakeColor(200, 220, 240));

                const bool grounded = hero_entity ? (ReadAt<float>(hero_entity, 120) < 0.05f) : false;
                const bool steep = hero_entity ? ReadAt<bool>(hero_entity, 136) : false;
                const bool phys_on = hero_entity ? ReadAt<bool>(hero_entity, 228) : false;
                const bool jumping = char_ctrl ? ReadAt<bool>(char_ctrl, 580) : false;
                const bool falling = char_ctrl ? ReadAt<bool>(char_ctrl, 596) : false;
                const char* motion = grounded ? "Grounded" : (jumping ? "Jumping" : (falling ? "Falling" : "Airborne"));
                snprintf(buf, sizeof(buf), "2D %s%s%s", motion,
                         steep ? " (steep)" : "",
                         phys_on ? "" : " [Phys OFF]");
                DrawEntryRow(true, left_x, right_edge_x, min_y, left_y, "State", buf, MakeColor(185, 235, 200));
            }
        }
        if (expanded) {
            const Vector3 cam_pos = ReadAt<Vector3>(ctrl, 104); // 56 + 48
            const float cam_zoom = ReadAt<float>(ctrl, 100);  // 56 + 44
            snprintf(buf, sizeof(buf), "(%.1f, %.1f, %.1f) zoom %.2f",
                     cam_pos.x, cam_pos.y, cam_pos.z, cam_zoom);
            DrawEntryRow(true, left_x, right_edge_x, min_y, left_y, "Camera", buf, MakeColor(180, 198, 224));
        }
    }

    // --- RIGHT COLUMN: Renderer ---
    if (expanded) DrawSectionHeader(false, left_x, right_edge_x, min_y, right_y, "Renderer");
    snprintf(buf, sizeof(buf), "%s - %ux%u (%u%%)",
             t.renderer_name, t.render_width, t.render_height, t.render_scale_pct);
    DrawEntryRow(false, left_x, right_edge_x, min_y, right_y, "GPU/API", buf, MakeColor(155, 220, 255));

    if (expanded) {
        const bool is_fs = (t.flags & SWORDF_TELEMETRY_FLAG_FULLSCREEN) != 0;
        snprintf(buf, sizeof(buf), "win %ux%u, zoom %.2fx, %s",
                 t.drawable_width, t.drawable_height, t.view_zoom,
                 is_fs ? "Fullscreen" : "Windowed");
        DrawEntryRow(false, left_x, right_edge_x, min_y, right_y, "Display", buf, MakeColor(195, 220, 245));

        void* tex_lib = _ZN5Caver14TextureLibrary13sharedLibraryEv();
        const int tex_bytes = tex_lib ? _ZN5Caver14TextureLibrary13TotalByteSizeEv(tex_lib) : -1;
        char tex_str[32];
        FormatByteSize(tex_bytes, tex_str, sizeof(tex_str));
        snprintf(buf, sizeof(buf), "Tex %s, Verts %d+%d, Tris %d",
                 tex_str, static_verts, skinned_verts, tris);
        DrawEntryRow(false, left_x, right_edge_x, min_y, right_y, "Draw", buf, MakeColor(210, 225, 245));
    }
    right_y -= kSectionGap;

    // --- RIGHT COLUMN: Scripting / Mods ---
    if (expanded) DrawSectionHeader(false, left_x, right_edge_x, min_y, right_y, "Scripting / Mods");
    void* lua_state = scene ? ReadAt<void*>(scene, 40) : nullptr;
    if (lua_state) {
        const int lua_kb = _Z6lua_gcP9lua_Stateii(lua_state, kLuaGcCount, 0);
        const int lua_top = _Z10lua_gettopP9lua_State(lua_state);
        if (expanded) {
            snprintf(buf, sizeof(buf), "Lua 5.1, %d KB, stack %d", lua_kb, lua_top);
        } else {
            snprintf(buf, sizeof(buf), "Lua 5.1, %d KB", lua_kb);
        }
    } else {
        snprintf(buf, sizeof(buf), "Lua 5.1 (inactive)");
    }
    DrawEntryRow(false, left_x, right_edge_x, min_y, right_y, "Lua", buf, MakeColor(205, 185, 255));

    if (expanded) {
        snprintf(buf, sizeof(buf), "%u mods, %u hooks, %u SRE",
                 t.enabled_mod_count, t.active_hook_count, t.sre_callback_count);
    } else {
        snprintf(buf, sizeof(buf), "%u mods, %u hooks",
                 t.enabled_mod_count, t.active_hook_count);
    }
    DrawEntryRow(false, left_x, right_edge_x, min_y, right_y, "Mods", buf, MakeColor(225, 215, 250));

    if (expanded) {
        const double anon_mb = static_cast<double>(t.guest_anonymous_bytes) / (1024.0 * 1024.0);
        const double map_mb = static_cast<double>(t.guest_mapped_bytes) / (1024.0 * 1024.0);
        snprintf(buf, sizeof(buf), "anon %.1f MB, mapped %.1f MB", anon_mb, map_mb);
        DrawEntryRow(false, left_x, right_edge_x, min_y, right_y, "GuestMem", buf, MakeColor(200, 220, 240));

        DrawFrameGraph(right_edge_x, bounds.y + kOuterMargin, ClampMin(view_w * 0.45f, 120.0f));
    }

    _ZNK5Caver6Sprite4DrawEPNS_16RenderingContextE(&g_echo.quad_sprite, ctx);
    _ZNK5Caver6Sprite4DrawEPNS_16RenderingContextE(&g_echo.text_sprite, ctx);
}

void HookGameSceneViewUpdate(void* view, float dt) {
    g_echo.active_view = view;
    if (g_echo.orig_update) {
        g_echo.orig_update(view, dt);
    }
    SwordfareTelemetrySnapshotV1 snap{};
    if (swordfare_sre_get_telemetry_v1(&snap, sizeof(snap)) == SWORDF_SRE_OK_V1) {
        if (g_echo.has_telemetry && snap.orig_debug_toggle_seq != g_echo.last_orig_debug_seq) {
            _ZN5Caver13GameSceneView15ToggleDebugInfoEv(view);
        } else if (!g_echo.has_telemetry && snap.orig_debug_toggle_seq != 0) {
            _ZN5Caver13GameSceneView15ToggleDebugInfoEv(view);
        }
        g_echo.last_orig_debug_seq = snap.orig_debug_toggle_seq;
        g_echo.telemetry = snap;
        g_echo.has_telemetry = true;
    }
}

void HookGameSceneViewDrawRect(void* view, void* ctx, const Rectangle* rect, const Matrix4* transform) {
    g_echo.active_view = view;
    if (g_echo.orig_draw) {
        g_echo.orig_draw(view, ctx, rect, transform);
    }
    if (g_echo.has_telemetry && g_echo.telemetry.f3_mode != SWORDF_F3_OFF_V1) {
        RenderF3Overlay(view, ctx, transform);
    }
}

void HookGameSceneViewReset(void* view) {
    if (g_echo.active_view == view) {
        g_echo.active_view = nullptr;
    }
    if (g_echo.orig_reset) {
        g_echo.orig_reset(view);
    }
}

void HookGameSceneViewDtor(void* view) {
    if (g_echo.active_view == view) {
        g_echo.active_view = nullptr;
    }
    if (g_echo.orig_dtor) {
        g_echo.orig_dtor(view);
    }
}

} // namespace

extern "C" __attribute__((visibility("default"))) void mod_init(void) {
    GlossInit();
    g_echo.hook_update = GlossHookByName(
        "libswordigo.so",
        "_ZN5Caver13GameSceneView6UpdateEf",
        reinterpret_cast<void*>(HookGameSceneViewUpdate),
        reinterpret_cast<void**>(&g_echo.orig_update),
        nullptr);
    g_echo.hook_draw = GlossHookByName(
        "libswordigo.so",
        "_ZN5Caver13GameSceneView8DrawRectEPNS_16RenderingContextERKNS_9RectangleERKNS_7Matrix4E",
        reinterpret_cast<void*>(HookGameSceneViewDrawRect),
        reinterpret_cast<void**>(&g_echo.orig_draw),
        nullptr);
    g_echo.hook_reset = GlossHookByName(
        "libswordigo.so",
        "_ZN5Caver13GameSceneView20ResetSceneControllerEv",
        reinterpret_cast<void*>(HookGameSceneViewReset),
        reinterpret_cast<void**>(&g_echo.orig_reset),
        nullptr);
    g_echo.hook_dtor = GlossHookByName(
        "libswordigo.so",
        "_ZN5Caver13GameSceneViewD2Ev",
        reinterpret_cast<void*>(HookGameSceneViewDtor),
        reinterpret_cast<void**>(&g_echo.orig_dtor),
        nullptr);
}

extern "C" __attribute__((destructor)) void echo_f3_fini(void) {
    if (g_echo.hook_update) GlossHookDelete(g_echo.hook_update);
    if (g_echo.hook_draw) GlossHookDelete(g_echo.hook_draw);
    if (g_echo.hook_reset) GlossHookDelete(g_echo.hook_reset);
    if (g_echo.hook_dtor) GlossHookDelete(g_echo.hook_dtor);
    g_echo.hook_update = nullptr;
    g_echo.hook_draw = nullptr;
    g_echo.hook_reset = nullptr;
    g_echo.hook_dtor = nullptr;
    g_echo.active_view = nullptr;
    if (g_echo.resources_init) {
        _ZN5Caver6SpriteD2Ev(&g_echo.text_sprite);
        _ZN5Caver6SpriteD2Ev(&g_echo.quad_sprite);
        g_echo.resources_init = false;
    }
}
