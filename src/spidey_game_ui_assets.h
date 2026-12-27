#pragma once

// ============================================================================
// Spider-Man (2000) N64 Authentic In-Game Assets & Bitmap Font Loader
// Loads real N64 TexWAD fonts (mempakfont, spiderfont, evil) as native ImFont*
// via ImGui 1.92 ImFontLoader, plus all extracted UI sprites, 9-slice menu
// borders, HUD health/web bars, compass, controller prompts, and comic covers.
// ============================================================================

#include <SDL.h>
#include "imgui.h"
#include "imgui_internal.h"
#include <stb/stb_image.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

struct SpideySprite {
    SDL_Texture* tex = nullptr;
    int w = 0;
    int h = 0;
    bool valid() const { return tex != nullptr && w > 0 && h > 0; }
    ImTextureID id() const { return reinterpret_cast<ImTextureID>(tex); }
};

struct SpideyGameAssets {
    // Banner & Logos
    SpideySprite spiderban;
    SpideySprite eor_logo;

    // Character & Suit HUD Portraits
    SpideySprite spideyhbar;
    SpideySprite venomhbar;
    SpideySprite carnagehbar;
    SpideySprite docockhbar;
    SpideySprite rhinohbar;
    SpideySprite scorphbar;
    SpideySprite mysteriohbar;
    SpideySprite jamesonhbar;
    SpideySprite mjhbar;
    SpideySprite icon_2099;
    SpideySprite icon_black;
    SpideySprite icon_armor;
    SpideySprite icon_universe;
    SpideySprite icon_baghead;
    SpideySprite icon_parker;

    // Web, Compass & Loading Sprites
    SpideySprite webcart;
    SpideySprite webcart_flame;
    SpideySprite webtarget;
    SpideySprite websplat;
    SpideySprite loadicon;
    SpideySprite loading[3];
    SpideySprite compass_top;
    SpideySprite compass_bot;

    // Authentic In-Game Controller Sprites
    SpideySprite abutton;
    SpideySprite bbutton;
    SpideySprite buttons;
    SpideySprite padu;
    SpideySprite padd;
    SpideySprite padl;
    SpideySprite padr;
    SpideySprite plus_sym;

    // Authentic In-Game 9-Slice Menu Window Frame
    SpideySprite tl_corner;
    SpideySprite tr_corner;
    SpideySprite bl_corner;
    SpideySprite br_corner;
    SpideySprite h_border;
    SpideySprite v_border;

    // Authentic In-Game HUD Health/Web & Slider/Sound Bars
    SpideySprite hhbarend;
    SpideySprite hhbarmiddle;
    SpideySprite playerbar;
    SpideySprite baddybar;
    SpideySprite soundbar;
    SpideySprite soundbarend;
    SpideySprite soundbarend2;
    SpideySprite slider_knob;
    SpideySprite slider_bar;
    SpideySprite slider_top;
    SpideySprite slider_end;

    // Authentic In-Game Comic Book Covers (for Profile Cards!)
    SpideySprite cov01;
    SpideySprite cov02;
    SpideySprite cov04;
    SpideySprite cov05; // Venom cover!
    SpideySprite cov07;
    SpideySprite cov08;

    std::vector<SDL_Texture*> owned_textures;

    SpideySprite load_one(SDL_Renderer* ren, const std::string& dir, const char* name, bool smooth = false) {
        SpideySprite sp;
        std::string path = dir + "/" + name + ".png";
        int w = 0, h = 0, ch = 0;
        unsigned char* px = stbi_load(path.c_str(), &w, &h, &ch, 4);
        if (!px || w <= 0 || h <= 0) {
            if (px) stbi_image_free(px);
            return sp;
        }
        SDL_Texture* t = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, w, h);
        if (t) {
            SDL_UpdateTexture(t, nullptr, px, w * 4);
            SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
            SDL_SetTextureScaleMode(t, smooth ? SDL_ScaleModeLinear : SDL_ScaleModeNearest);
            sp.tex = t;
            sp.w = w;
            sp.h = h;
            owned_textures.push_back(t);
        }
        stbi_image_free(px);
        return sp;
    }

    void load_all(SDL_Renderer* ren, const std::string& dir) {
        spiderban     = load_one(ren, dir, "spiderban", true);
        eor_logo      = load_one(ren, dir, "eor_logo", true);

        spideyhbar    = load_one(ren, dir, "spideyhbar");
        venomhbar     = load_one(ren, dir, "venomhbar");
        carnagehbar   = load_one(ren, dir, "carnagehbar");
        docockhbar    = load_one(ren, dir, "docockhbar");
        rhinohbar     = load_one(ren, dir, "rhinohbar");
        scorphbar     = load_one(ren, dir, "scorphbar");
        mysteriohbar  = load_one(ren, dir, "mysteriohbar");
        jamesonhbar   = load_one(ren, dir, "jamesonhbar");
        mjhbar        = load_one(ren, dir, "mjhbar");
        icon_2099     = load_one(ren, dir, "2099icon");
        icon_black    = load_one(ren, dir, "blackicon");
        icon_armor    = load_one(ren, dir, "armoricon");
        icon_universe = load_one(ren, dir, "universeicon");
        icon_baghead  = load_one(ren, dir, "bagheadicon");
        icon_parker   = load_one(ren, dir, "parkericon");

        webcart       = load_one(ren, dir, "webcart");
        webcart_flame = load_one(ren, dir, "webcartridge_flame");
        webtarget     = load_one(ren, dir, "webtarget");
        websplat      = load_one(ren, dir, "websplat");
        loadicon      = load_one(ren, dir, "loadicon");
        loading[0]    = load_one(ren, dir, "loading1");
        loading[1]    = load_one(ren, dir, "loading2");
        loading[2]    = load_one(ren, dir, "loading3");
        compass_top   = load_one(ren, dir, "spideycompass_top");
        compass_bot   = load_one(ren, dir, "spideycompass_bottom");

        abutton       = load_one(ren, dir, "abutton");
        bbutton       = load_one(ren, dir, "bbutton");
        buttons       = load_one(ren, dir, "buttons");
        padu          = load_one(ren, dir, "padu");
        padd          = load_one(ren, dir, "padd");
        padl          = load_one(ren, dir, "padl");
        padr          = load_one(ren, dir, "padr");
        plus_sym      = load_one(ren, dir, "plus");

        tl_corner     = load_one(ren, dir, "topleftcorner");
        tr_corner     = load_one(ren, dir, "topright");
        bl_corner     = load_one(ren, dir, "bleftcorner");
        br_corner     = load_one(ren, dir, "brightcorner");
        h_border      = load_one(ren, dir, "top");
        v_border      = load_one(ren, dir, "vborder");

        hhbarend      = load_one(ren, dir, "hhbarend");
        hhbarmiddle   = load_one(ren, dir, "hhbarmiddle");
        playerbar     = load_one(ren, dir, "playerbar");
        baddybar      = load_one(ren, dir, "baddybar");
        soundbar      = load_one(ren, dir, "soundbar");
        soundbarend   = load_one(ren, dir, "soundbarend");
        soundbarend2  = load_one(ren, dir, "soundbarend2");
        slider_knob   = load_one(ren, dir, "slider");
        slider_bar    = load_one(ren, dir, "sliderbar");
        slider_top    = load_one(ren, dir, "slidertop");
        slider_end    = load_one(ren, dir, "sliderend");

        cov01         = load_one(ren, dir, "cov01", true);
        cov02         = load_one(ren, dir, "cov02", true);
        cov04         = load_one(ren, dir, "cov04", true);
        cov05         = load_one(ren, dir, "cov05", true);
        cov07         = load_one(ren, dir, "cov07", true);
        cov08         = load_one(ren, dir, "cov08", true);
    }

    void destroy_all() {
        for (SDL_Texture* t : owned_textures) {
            if (t) SDL_DestroyTexture(t);
        }
        owned_textures.clear();
    }
};

// ============================================================================
// Native ImGui 1.92 Bitmap Font Loader for Spider-Man (2000) In-Game Fonts
// Loads mempakfont.png / spiderfont.png / evil.png directly into ImFontAtlas!
// ============================================================================
struct SpideyBitmapGlyph {
    int w = 0;
    int h = 0;
    float y_scale = 1.0f; // 0.82f for lowercase small-caps
    std::vector<uint8_t> alpha; // w * h grayscale alpha
};

struct SpideyBitmapFontData {
    int base_h = 12;
    std::unordered_map<int, SpideyBitmapGlyph> glyphs; // codepoint -> bitmap

    static std::vector<std::pair<int, int>> detect_spans(const unsigned char* rgba, int w, int h) {
        std::vector<std::pair<int, int>> spans;
        bool in_g = false;
        int start = 0;
        for (int x = 0; x < w; ++x) {
            bool has = false;
            for (int y = 0; y < h; ++y) {
                if (rgba[(y * w + x) * 4 + 3] > 24) { has = true; break; }
            }
            if (has && !in_g) { start = x; in_g = true; }
            else if (!has && in_g) { spans.push_back({ start, x }); in_g = false; }
        }
        if (in_g) spans.push_back({ start, w });
        return spans;
    }

    static SpideyBitmapGlyph extract_span(const unsigned char* rgba, int sheet_w, int sheet_h, int x0, int x1, float y_scale = 1.0f) {
        SpideyBitmapGlyph g;
        g.w = std::max(1, x1 - x0);
        g.h = sheet_h;
        g.y_scale = y_scale;
        g.alpha.resize(g.w * g.h, 0);
        for (int y = 0; y < g.h; ++y) {
            for (int x = 0; x < g.w; ++x) {
                g.alpha[y * g.w + x] = rgba[(y * sheet_w + (x0 + x)) * 4 + 3];
            }
        }
        return g;
    }

    static SpideyBitmapGlyph make_pixel_glyph(int w, int h, const char* const* rows) {
        SpideyBitmapGlyph g;
        g.w = w;
        g.h = h;
        g.y_scale = 1.0f;
        g.alpha.resize(w * h, 0);
        for (int y = 0; y < h; ++y) {
            const char* r = rows[y];
            int rlen = (int)strlen(r);
            for (int x = 0; x < w && x < rlen; ++x) {
                g.alpha[y * w + x] = (r[x] == '#') ? 255 : (r[x] == '+' ? 170 : 0);
            }
        }
        return g;
    }

    void add_derived_symbols(const unsigned char* sp_rgba, int sp_w, int sp_h, const std::vector<std::pair<int, int>>& sp_spans) {
        // Real spiderfont.png arrows for '<' (span 47) and '>' (span 46)
        if (sp_rgba && sp_spans.size() >= 48) {
            glyphs['>'] = extract_span(sp_rgba, sp_w, sp_h, sp_spans[46].first, sp_spans[46].second);
            glyphs['<'] = extract_span(sp_rgba, sp_w, sp_h, sp_spans[47].first, sp_spans[47].second);
        }
        // Pixel-italic Spider-Man style brackets, pipes, %, _, \, ~, & (12px tall, matching mempakfont slant!)
        static const char* kLParen[12] = {
            "   +##", "  +## ", " +##  ", " ##   ", " ##   ", " ##   ",
            " ##   ", " ##   ", " +##  ", "  +## ", "   +##", "      "
        };
        static const char* kRParen[12] = {
            "##+   ", " ##+  ", "  ##+ ", "   ## ", "   ## ", "   ## ",
            "   ## ", "   ## ", "  ##+ ", " ##+  ", "##+   ", "      "
        };
        static const char* kLBrack[12] = {
            "  ####", "  ##  ", "  ##  ", " ##   ", " ##   ", " ##   ",
            " ##   ", " ##   ", "##    ", "##    ", "####  ", "      "
        };
        static const char* kRBrack[12] = {
            "  ####", "    ##", "    ##", "   ## ", "   ## ", "   ## ",
            "   ## ", "   ## ", "  ##  ", "  ##  ", "####  ", "      "
        };
        static const char* kPipe[12] = {
            "  ##", "  ##", "  ##", "  ##", "  ##", " ## ",
            " ## ", " ## ", " ## ", " ## ", " ## ", "    "
        };
        static const char* kUnder[12] = {
            "        ", "        ", "        ", "        ", "        ", "        ",
            "        ", "        ", "        ", "        ", "########", "########"
        };
        static const char* kPct[12] = {
            "  ###  ##", " ## ## ##", "  ### ## ", "     ##  ", "    ##   ", "   ##    ",
            "  ##     ", " ## ###  ", "## ## ## ", "##  ###  ", "         ", "         "
        };
        static const char* kAmp[12] = {
            "  ####  ", " ##  ## ", " ##  ## ", "  ####  ", " #### ##", "##  ### ",
            "##  ### ", "##   ## ", " #######", "  #### #", "        ", "        "
        };
        static const char* kBackslash[12] = {
            "##    ", "##    ", " ##   ", " ##   ", "  ##  ", "  ##  ",
            "   ## ", "   ## ", "    ##", "    ##", "      ", "      "
        };
        static const char* kTilde[12] = {
            "        ", "        ", "        ", "  ###   ", " ## ## #", "##   ###",
            "        ", "        ", "        ", "        ", "        ", "        "
        };
        static const char* kSemi[12] = {
            "    ", "    ", "  ##", "  ##", "    ", "    ",
            " ## ", " ## ", " ## ", "##  ", "    ", "    "
        };
        glyphs['(']  = make_pixel_glyph(6, 12, kLParen);
        glyphs[')']  = make_pixel_glyph(6, 12, kRParen);
        glyphs['[']  = make_pixel_glyph(6, 12, kLBrack);
        glyphs[']']  = make_pixel_glyph(6, 12, kRBrack);
        glyphs['|']  = make_pixel_glyph(4, 12, kPipe);
        glyphs['_']  = make_pixel_glyph(8, 12, kUnder);
        glyphs['%']  = make_pixel_glyph(9, 12, kPct);
        glyphs['&']  = make_pixel_glyph(8, 12, kAmp);
        glyphs['\\'] = make_pixel_glyph(6, 12, kBackslash);
        glyphs['~']  = make_pixel_glyph(8, 12, kTilde);
        glyphs[';']  = make_pixel_glyph(4, 12, kSemi);
        glyphs['$']  = glyphs['S'];
        glyphs['^']  = glyphs['*'];
        glyphs['{']  = glyphs['('];
        glyphs['}']  = glyphs[')'];
    }

    bool load_mempak(const std::string& dir) {
        int w = 0, h = 0, ch = 0;
        unsigned char* rgba = stbi_load((dir + "/mempakfont.png").c_str(), &w, &h, &ch, 4);
        if (!rgba) return false;
        base_h = h;
        auto spans = detect_spans(rgba, w, h);

        int sw = 0, sh = 0, sch = 0;
        unsigned char* srgba = stbi_load((dir + "/spiderfont.png").c_str(), &sw, &sh, &sch, 4);
        std::vector<std::pair<int, int>> sspans;
        if (srgba) sspans = detect_spans(srgba, sw, sh);

        // Verified 52-glyph map for mempakfont.png:
        // 0..25: A..Z, 26..35: 0..9, 36..51: — ? ! : - . ' , @ / + " ` = # *
        const char* map52 = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-?!:-.',@/+`\"=#*";
        for (size_t i = 0; i < spans.size() && i < 52; ++i) {
            int cp = (unsigned char)map52[i];
            if (i == 36) continue; // use compact hyphen (40) for '-'
            if (i == 47) cp = '"';
            if (i == 48) cp = '`';
            glyphs[cp] = extract_span(rgba, w, h, spans[i].first, spans[i].second, 1.0f);
            if (cp >= 'A' && cp <= 'Z') {
                // Crisp small-caps lowercase derived directly from the real Spider-Man glyph!
                glyphs[cp - 'A' + 'a'] = extract_span(rgba, w, h, spans[i].first, spans[i].second, 0.84f);
            }
        }
        add_derived_symbols(srgba, sw, sh, sspans);
        stbi_image_free(rgba);
        if (srgba) stbi_image_free(srgba);
        return !glyphs.empty();
    }

    bool load_evil(const std::string& dir) {
        // Start with mempakfont digits & punctuation so evil title font supports numbers like "4.1.2" and "16x"!
        load_mempak(dir);
        int w = 0, h = 0, ch = 0;
        unsigned char* rgba = stbi_load((dir + "/evil.png").c_str(), &w, &h, &ch, 4);
        if (!rgba) return !glyphs.empty();
        base_h = h; // 16px tall!
        auto spans = detect_spans(rgba, w, h);
        // Verified 32-glyph map for evil.png: A..Z ? ! : . ' '
        const char* map32 = "ABCDEFGHIJKLMNOPQRSTUVWXYZ?!:.'\"";
        for (size_t i = 0; i < spans.size() && i < 31; ++i) {
            int cp = (unsigned char)map32[i];
            int x0 = spans[i].first, x1 = spans[i].second;
            if (i == 29 && (x1 - x0) > 3) x1 = x0 + 3; // isolate clean '.'
            glyphs[cp] = extract_span(rgba, w, h, x0, x1, 1.0f);
            if (cp >= 'A' && cp <= 'Z') {
                glyphs[cp - 'A' + 'a'] = extract_span(rgba, w, h, x0, x1, 0.86f);
            }
        }
        stbi_image_free(rgba);
        return true;
    }
};

// Static ImGui 1.92 ImFontLoader callbacks for SpideyBitmapFontData
inline int SpideyFont_GetGlyphIndex(ImFontAtlas*, ImFontConfig* src, ImWchar codepoint) {
    auto* data = static_cast<SpideyBitmapFontData*>(src->FontData);
    if (!data) return 0;
    if (codepoint == ' ') return 32;
    if (data->glyphs.find((int)codepoint) != data->glyphs.end()) return (int)codepoint;
    if (codepoint >= 'a' && codepoint <= 'z') {
        int up = (int)codepoint - 'a' + 'A';
        if (data->glyphs.find(up) != data->glyphs.end()) return up;
    }
    return 0;
}

inline bool SpideyFont_BakedInit(ImFontAtlas*, ImFontConfig* src, ImFontBaked* baked, void*) {
    if (!src->MergeMode) {
        baked->Ascent  = std::floor(baked->Size * 0.86f + 0.5f);
        baked->Descent = -std::floor(baked->Size * 0.14f + 0.5f);
    }
    return true;
}

inline bool SpideyFont_BakedLoadGlyph(ImFontAtlas* atlas, ImFontConfig* src, ImFontBaked* baked, void*, int glyph_index, ImFontGlyph* out_glyph, float* out_advance_x) {
    auto* data = static_cast<SpideyBitmapFontData*>(src->FontData);
    if (!data) return false;

    const float target_h = baked->Size;
    if (glyph_index == 32) {
        float adv = std::floor(target_h * 0.42f + 0.5f);
        if (out_advance_x) { *out_advance_x = adv; return true; }
        out_glyph->AdvanceX = adv;
        out_glyph->Visible = false;
        return true;
    }

    auto it = data->glyphs.find(glyph_index);
    if (it == data->glyphs.end()) return false;
    const SpideyBitmapGlyph& sg = it->second;

    const float scale = (target_h / (float)std::max(1, sg.h)) * sg.y_scale;
    const int dst_w = std::max(1, (int)std::lround(sg.w * scale * 0.88f));
    const int dst_h = std::max(1, (int)std::lround(sg.h * scale));
    const float adv = (float)dst_w + std::max(0.8f, std::floor(target_h * 0.06f));

    if (out_advance_x) {
        *out_advance_x = adv;
        return true;
    }

    out_glyph->AdvanceX = adv;
    ImFontAtlasRectId pack_id = ImFontAtlasPackAddRect(atlas, dst_w, dst_h);
    if (pack_id == ImFontAtlasRectId_Invalid) return false;
    ImTextureRect* r = ImFontAtlasPackGetRect(atlas, pack_id);

    ImFontAtlasBuilder* builder = atlas->Builder;
    builder->TempBuffer.resize(dst_w * dst_h);
    unsigned char* bmp = builder->TempBuffer.Data;

    // Bilinear-sharpened upscale preserving Spider-Man's original N64 4-bit smooth edge shading!
    for (int y = 0; y < dst_h; ++y) {
        float sy = ((y + 0.5f) / (float)dst_h) * (float)sg.h - 0.5f;
        int y0 = std::clamp((int)std::floor(sy), 0, sg.h - 1);
        int y1 = std::clamp(y0 + 1, 0, sg.h - 1);
        float fy = std::clamp(sy - y0, 0.0f, 1.0f);
        for (int x = 0; x < dst_w; ++x) {
            float sx = ((x + 0.5f) / (float)dst_w) * (float)sg.w - 0.5f;
            int x0 = std::clamp((int)std::floor(sx), 0, sg.w - 1);
            int x1 = std::clamp(x0 + 1, 0, sg.w - 1);
            float fx = std::clamp(sx - x0, 0.0f, 1.0f);
            float a00 = (float)sg.alpha[y0 * sg.w + x0];
            float a10 = (float)sg.alpha[y0 * sg.w + x1];
            float a01 = (float)sg.alpha[y1 * sg.w + x0];
            float a11 = (float)sg.alpha[y1 * sg.w + x1];
            float a = (a00 * (1.0f - fx) + a10 * fx) * (1.0f - fy) +
                      (a01 * (1.0f - fx) + a11 * fx) * fy;
            // Mild S-curve contrast boost keeps bitmap edges crisp at large UI sizes
            float an = a / 255.0f;
            an = std::clamp((an - 0.12f) * 1.28f, 0.0f, 1.0f);
            bmp[y * dst_w + x] = (unsigned char)(an * 255.0f);
        }
    }

    float y_off = baked->Ascent - (float)dst_h + std::floor(target_h * 0.04f);
    out_glyph->X0 = 0.0f;
    out_glyph->Y0 = y_off;
    out_glyph->X1 = (float)dst_w;
    out_glyph->Y1 = y_off + (float)dst_h;
    out_glyph->Visible = true;
    out_glyph->PackId = pack_id;
    ImFontAtlasBakedSetFontGlyphBitmap(atlas, baked, src, out_glyph, r, bmp, ImTextureFormat_Alpha8, dst_w);
    return true;
}

inline const ImFontLoader* GetSpideyBitmapFontLoader() {
    static ImFontLoader loader;
    if (!loader.Name) {
        loader.Name = "SpideyN64BitmapFont";
        loader.FontSrcGetGlyphIndexFromCodepoint = SpideyFont_GetGlyphIndex;
        loader.FontBakedInit = SpideyFont_BakedInit;
        loader.FontBakedLoadGlyph = SpideyFont_BakedLoadGlyph;
    }
    return &loader;
}

inline ImFont* AddSpideyBitmapFont(ImFontAtlas* atlas, SpideyBitmapFontData* data, float size_px, const char* name) {
    ImFontConfig cfg;
    cfg.FontLoader = GetSpideyBitmapFontLoader();
    cfg.FontData = data;
    cfg.FontDataSize = sizeof(SpideyBitmapFontData);
    cfg.FontDataOwnedByAtlas = false;
    cfg.SizePixels = size_px;
    snprintf(cfg.Name, sizeof(cfg.Name), "%s %.0fpx", name, size_px);
    return atlas->AddFont(&cfg);
}

// ============================================================================
// Authentic In-Game Spider-Man 9-Slice Menu Box, HUD Health Bar & Compass!
// ============================================================================
inline void draw_spidey_9slice_box(
    ImDrawList* dl,
    const SpideyGameAssets& a,
    ImVec2 p0,
    ImVec2 p1,
    ImU32 fill_col = IM_COL32(8, 12, 26, 178),
    ImU32 border_tint = IM_COL32(255, 255, 255, 245),
    float border_scale = 2.0f
) {
    const float cw = (a.tl_corner.valid() ? (float)a.tl_corner.w : 8.0f) * border_scale;
    const float ch = (a.tl_corner.valid() ? (float)a.tl_corner.h : 6.0f) * border_scale;
    const float bw = (a.v_border.valid()  ? (float)a.v_border.w  : 6.0f) * border_scale;
    const float bh = (a.h_border.valid()  ? (float)a.h_border.h  : 4.0f) * border_scale;

    // Translucent dark-navy Spider-Man comic box interior (lets Venom shine through!)
    dl->AddRectFilled(ImVec2(p0.x + bw * 0.45f, p0.y + bh * 0.45f),
                      ImVec2(p1.x - bw * 0.45f, p1.y - bh * 0.45f), fill_col, 2.0f);

    if (!a.tl_corner.valid()) {
        dl->AddRect(p0, p1, border_tint, 2.0f, 0, 2.0f);
        return;
    }

    // Horizontal top & bottom bars
    if (a.h_border.valid()) {
        dl->AddImage(a.h_border.id(), ImVec2(p0.x + cw, p0.y), ImVec2(p1.x - cw, p0.y + bh), ImVec2(0,0), ImVec2(1,1), border_tint);
        dl->AddImage(a.h_border.id(), ImVec2(p0.x + cw, p1.y - bh), ImVec2(p1.x - cw, p1.y), ImVec2(0,1), ImVec2(1,0), border_tint);
    }
    // Vertical left & right bars
    if (a.v_border.valid()) {
        dl->AddImage(a.v_border.id(), ImVec2(p0.x, p0.y + ch), ImVec2(p0.x + bw, p1.y - ch), ImVec2(0,0), ImVec2(1,1), border_tint);
        dl->AddImage(a.v_border.id(), ImVec2(p1.x - bw, p0.y + ch), ImVec2(p1.x, p1.y - ch), ImVec2(1,0), ImVec2(0,1), border_tint);
    }
    // 4 Authentic Spider-Man Metallic Corners
    dl->AddImage(a.tl_corner.id(), p0, ImVec2(p0.x + cw, p0.y + ch), ImVec2(0,0), ImVec2(1,1), border_tint);
    if (a.tr_corner.valid())
        dl->AddImage(a.tr_corner.id(), ImVec2(p1.x - cw, p0.y), ImVec2(p1.x, p0.y + ch), ImVec2(0,0), ImVec2(1,1), border_tint);
    if (a.bl_corner.valid())
        dl->AddImage(a.bl_corner.id(), ImVec2(p0.x, p1.y - ch), ImVec2(p0.x + cw, p1.y), ImVec2(0,0), ImVec2(1,1), border_tint);
    if (a.br_corner.valid())
        dl->AddImage(a.br_corner.id(), ImVec2(p1.x - cw, p1.y - ch), p1, ImVec2(0,0), ImVec2(1,1), border_tint);
}

inline void draw_spidey_hud_bar(
    ImDrawList* dl,
    const SpideyGameAssets& a,
    ImVec2 p0,
    ImVec2 p1,
    float frac,
    const char* overlay_text = nullptr,
    bool use_baddy_bar = false
) {
    frac = std::clamp(frac, 0.0f, 1.0f);
    const float h = p1.y - p0.y;
    const float end_w = h * 0.75f;

    // Dark recessed interior
    dl->AddRectFilled(ImVec2(p0.x + 4, p0.y + 3), ImVec2(p1.x - 4, p1.y - 3), IM_COL32(6, 9, 18, 210), 4.0f);

    // Gradient fill using authentic in-game playerbar (green->yellow->red) or baddybar
    const SpideySprite& fill_sp = (use_baddy_bar && a.baddybar.valid()) ? a.baddybar : a.playerbar;
    float inner_w = std::max(0.0f, (p1.x - p0.x - 10.0f) * frac);
    if (inner_w > 1.0f && fill_sp.valid()) {
        dl->AddImage(fill_sp.id(),
            ImVec2(p0.x + 5.0f, p0.y + 4.0f),
            ImVec2(p0.x + 5.0f + inner_w, p1.y - 4.0f),
            ImVec2(0.0f, 0.0f), ImVec2(std::max(0.05f, frac), 1.0f));
    }

    // Authentic Spider-Man metallic HUD frame rails (hhbarmiddle + left/right hhbarend)
    if (a.hhbarmiddle.valid()) {
        dl->AddImage(a.hhbarmiddle.id(), ImVec2(p0.x + end_w, p0.y), ImVec2(p1.x - end_w, p1.y));
    }
    if (a.hhbarend.valid()) {
        dl->AddImage(a.hhbarend.id(), p0, ImVec2(p0.x + end_w, p1.y), ImVec2(1, 0), ImVec2(0, 1)); // left cap flipped
        dl->AddImage(a.hhbarend.id(), ImVec2(p1.x - end_w, p0.y), p1, ImVec2(0, 0), ImVec2(1, 1)); // right cap
    }

    if (overlay_text && overlay_text[0]) {
        ImVec2 ts = ImGui::CalcTextSize(overlay_text);
        ImVec2 tp(p0.x + (p1.x - p0.x - ts.x) * 0.5f, p0.y + (h - ts.y) * 0.5f);
        dl->AddText(ImVec2(tp.x + 1, tp.y + 1), IM_COL32(0, 0, 0, 230), overlay_text);
        dl->AddText(tp, IM_COL32(255, 252, 235, 255), overlay_text);
    }
}

// ============================================================================
// Refined Studio Glass Panel with Authentic Spider-Man 9-Slice Metallic Bezel
// ============================================================================
inline void draw_spidey_studio_panel(
    ImDrawList* dl,
    const SpideyGameAssets& a,
    ImVec2 p0,
    ImVec2 p1,
    ImU32 fill_top = IM_COL32(10, 15, 30, 208),
    ImU32 fill_bot = IM_COL32(6, 9, 20, 224),
    ImU32 border_tint = IM_COL32(150, 175, 230, 195),
    float border_scale = 1.10f,
    ImU32 accent_top = 0
) {
    // Soft ambient elevation shadow
    dl->AddRectFilled(ImVec2(p0.x + 2.0f, p0.y + 4.0f), ImVec2(p1.x + 4.0f, p1.y + 6.0f), IM_COL32(0, 0, 0, 115), 5.0f);

    const float cw = (a.tl_corner.valid() ? (float)a.tl_corner.w : 8.0f) * border_scale;
    const float ch = (a.tl_corner.valid() ? (float)a.tl_corner.h : 6.0f) * border_scale;
    const float bw = (a.v_border.valid()  ? (float)a.v_border.w  : 6.0f) * border_scale;
    const float bh = (a.h_border.valid()  ? (float)a.h_border.h  : 4.0f) * border_scale;

    ImVec2 in0(p0.x + bw * 0.45f, p0.y + bh * 0.45f);
    ImVec2 in1(p1.x - bw * 0.45f, p1.y - bh * 0.45f);
    dl->AddRectFilledMultiColor(in0, in1, fill_top, fill_top, fill_bot, fill_bot);

    // Subtle specular top glass sheen
    dl->AddLine(ImVec2(in0.x + 4.0f, in0.y + 1.0f), ImVec2(in1.x - 4.0f, in0.y + 1.0f), IM_COL32(255, 255, 255, 24), 1.0f);
    if (accent_top != 0) {
        dl->AddRectFilled(ImVec2(in0.x + 2.0f, in0.y), ImVec2(in1.x - 2.0f, in0.y + 2.5f), accent_top, 1.0f);
    }

    if (!a.tl_corner.valid()) {
        dl->AddRect(p0, p1, border_tint, 4.0f, 0, 1.5f);
        return;
    }

    if (a.h_border.valid()) {
        dl->AddImage(a.h_border.id(), ImVec2(p0.x + cw, p0.y), ImVec2(p1.x - cw, p0.y + bh), ImVec2(0,0), ImVec2(1,1), border_tint);
        dl->AddImage(a.h_border.id(), ImVec2(p0.x + cw, p1.y - bh), ImVec2(p1.x - cw, p1.y), ImVec2(0,1), ImVec2(1,0), border_tint);
    }
    if (a.v_border.valid()) {
        dl->AddImage(a.v_border.id(), ImVec2(p0.x, p0.y + ch), ImVec2(p0.x + bw, p1.y - ch), ImVec2(0,0), ImVec2(1,1), border_tint);
        dl->AddImage(a.v_border.id(), ImVec2(p1.x - bw, p0.y + ch), ImVec2(p1.x, p1.y - ch), ImVec2(0,0), ImVec2(1,1), border_tint);
    }
    dl->AddImage(a.tl_corner.id(), p0, ImVec2(p0.x + cw, p0.y + ch), ImVec2(0,0), ImVec2(1,1), border_tint);
    if (a.tr_corner.valid())
        dl->AddImage(a.tr_corner.id(), ImVec2(p1.x - cw, p0.y), ImVec2(p1.x, p0.y + ch), ImVec2(0,0), ImVec2(1,1), border_tint);
    if (a.bl_corner.valid())
        dl->AddImage(a.bl_corner.id(), ImVec2(p0.x, p1.y - ch), ImVec2(p0.x + cw, p1.y), ImVec2(0,0), ImVec2(1,1), border_tint);
    if (a.br_corner.valid())
        dl->AddImage(a.br_corner.id(), ImVec2(p1.x - cw, p1.y - ch), p1, ImVec2(0,0), ImVec2(1,1), border_tint);
}

inline void draw_spidey_compass(ImDrawList* dl, const SpideyGameAssets& a, ImVec2 pos, float w, float h) {
    float half_h = h * 0.5f;
    if (a.compass_top.valid())
        dl->AddImage(a.compass_top.id(), pos, ImVec2(pos.x + w, pos.y + half_h));
    if (a.compass_bot.valid())
        dl->AddImage(a.compass_bot.id(), ImVec2(pos.x, pos.y + half_h), ImVec2(pos.x + w, pos.y + h));
}
