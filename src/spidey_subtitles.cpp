#include "spidey_subtitles.h"
#include "spidey_menu.h"

#include "imgui/imgui.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <mutex>
#include <string>

namespace {

struct SubtitleCue {
    uint16_t    sound_id;
    float       start_sec;
    float       end_sec;
    const char* speaker;
    const char* text;
};

// Auto-generated verbatim N64 Spider-Man (2000) voice transcript & speaker table.
#include "spidey_subtitles_data.inl"

struct CueRange {
    size_t first = 0;
    size_t last  = 0;
    bool valid() const { return first < last; }
};

CueRange find_subtitle_range(uint32_t sound_id) {
    CueRange r;
    if (sound_id > 0xFFFFu) return r;
    const uint16_t key = static_cast<uint16_t>(sound_id);
    size_t lo = 0;
    size_t hi = kSpideySubtitlesCount;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (kSpideySubtitles[mid].sound_id < key) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    if (lo < kSpideySubtitlesCount && kSpideySubtitles[lo].sound_id == key) {
        size_t end = lo + 1;
        while (end < kSpideySubtitlesCount && kSpideySubtitles[end].sound_id == key) {
            ++end;
        }
        r.first = lo;
        r.last = end;
    }
    return r;
}

ImVec4 get_speaker_color(const char* speaker) {
    if (!speaker || !speaker[0]) return ImVec4(0.95f, 0.96f, 1.0f, 1.0f);
    if (std::strcmp(speaker, "Spider-Man") == 0)       return ImVec4(1.00f, 0.32f, 0.38f, 1.0f);
    if (std::strcmp(speaker, "Impostor Spidey") == 0)  return ImVec4(1.00f, 0.48f, 0.28f, 1.0f);
    if (std::strcmp(speaker, "Stan Lee") == 0)         return ImVec4(1.00f, 0.85f, 0.30f, 1.0f);
    if (std::strcmp(speaker, "Black Cat") == 0)        return ImVec4(0.62f, 0.90f, 1.00f, 1.0f);
    if (std::strcmp(speaker, "Venom") == 0)            return ImVec4(0.80f, 0.85f, 1.00f, 1.0f);
    if (std::strcmp(speaker, "Doc Ock") == 0)          return ImVec4(0.56f, 0.92f, 0.38f, 1.0f);
    if (std::strcmp(speaker, "Scorpion") == 0)         return ImVec4(0.32f, 0.96f, 0.44f, 1.0f);
    if (std::strcmp(speaker, "Rhino") == 0)            return ImVec4(0.76f, 0.80f, 0.86f, 1.0f);
    if (std::strcmp(speaker, "Mysterio") == 0)         return ImVec4(0.78f, 0.50f, 1.00f, 1.0f);
    if (std::strcmp(speaker, "Carnage") == 0)          return ImVec4(1.00f, 0.18f, 0.26f, 1.0f);
    if (std::strcmp(speaker, "Monster-Ock") == 0)      return ImVec4(1.00f, 0.28f, 0.18f, 1.0f);
    if (std::strcmp(speaker, "J. Jonah Jameson") == 0) return ImVec4(1.00f, 0.70f, 0.28f, 1.0f);
    if (std::strcmp(speaker, "Mary Jane") == 0)        return ImVec4(1.00f, 0.56f, 0.46f, 1.0f);
    if (std::strcmp(speaker, "Human Torch") == 0)      return ImVec4(1.00f, 0.60f, 0.22f, 1.0f);
    if (std::strcmp(speaker, "Daredevil") == 0)        return ImVec4(0.92f, 0.30f, 0.38f, 1.0f);
    if (std::strcmp(speaker, "Punisher") == 0)         return ImVec4(0.92f, 0.94f, 0.98f, 1.0f);
    if (std::strcmp(speaker, "Lizard") == 0)           return ImVec4(0.44f, 0.86f, 0.40f, 1.0f);
    if (std::strcmp(speaker, "Captain America") == 0)  return ImVec4(0.38f, 0.68f, 1.00f, 1.0f);
    if (std::strcmp(speaker, "Police") == 0)           return ImVec4(0.42f, 0.72f, 1.00f, 1.0f);
    if (std::strcmp(speaker, "Thug") == 0)             return ImVec4(0.92f, 0.65f, 0.42f, 1.0f);
    if (std::strcmp(speaker, "Hostage") == 0)          return ImVec4(1.00f, 0.90f, 0.64f, 1.0f);
    if (std::strcmp(speaker, "Scientist") == 0)        return ImVec4(0.50f, 0.92f, 0.88f, 1.0f);
    if (std::strcmp(speaker, "Computer") == 0)         return ImVec4(0.30f, 0.95f, 1.00f, 1.0f);
    if (std::strcmp(speaker, "Announcer") == 0)        return ImVec4(0.96f, 0.88f, 0.56f, 1.0f);
    return ImVec4(0.92f, 0.94f, 1.00f, 1.0f);
}

struct ActiveSubtitle {
    bool     active = false;
    uint32_t sound_id = 0;
    uint32_t handle = 0;
    size_t   cue_first = 0;
    size_t   cue_last = 0;
    float    elapsed_sec = 0.0f;
    float    total_duration_sec = 0.0f;
    bool     paused = false;
    std::chrono::steady_clock::time_point last_tick{};
};

std::mutex     g_sub_mtx;
ActiveSubtitle g_sub;
thread_local uint32_t t_pending_sound_id = 0xFFFFFFFFu;

} // namespace

extern "C" void spidey_subtitles_on_sound_start_begin(uint32_t sound_id) {
    t_pending_sound_id = sound_id;
}

extern "C" void spidey_subtitles_on_sound_start_end(uint32_t handle) {
    const uint32_t sound_id = t_pending_sound_id;
    t_pending_sound_id = 0xFFFFFFFFu;
    if (handle == 0u || sound_id == 0xFFFFFFFFu) {
        return;
    }

    const CueRange r = find_subtitle_range(sound_id);
    if (!r.valid()) return;

    std::lock_guard<std::mutex> lk(g_sub_mtx);
    g_sub.active = true;
    g_sub.sound_id = sound_id;
    g_sub.handle = handle;
    g_sub.cue_first = r.first;
    g_sub.cue_last = r.last;
    g_sub.elapsed_sec = 0.0f;
    // Exact audio duration + brief 0.45s reading tail (min 1.65s for ultra-short quips)
    const float clip_end = kSpideySubtitles[r.last - 1].end_sec;
    g_sub.total_duration_sec = std::max(1.65f, clip_end + 0.45f);
    g_sub.last_tick = std::chrono::steady_clock::now();
}

extern "C" void spidey_subtitles_on_handle_stop(uint32_t handle) {
    if (handle == 0u) return;
    std::lock_guard<std::mutex> lk(g_sub_mtx);
    if (!g_sub.active) return;
    if (handle == g_sub.handle) {
        g_sub.active = false;
        g_sub.handle = 0;
    }
}

extern "C" void spidey_subtitles_clear() {
    std::lock_guard<std::mutex> lk(g_sub_mtx);
    g_sub.active = false;
    g_sub.handle = 0;
}

void spidey_subtitles_set_paused(bool paused) {
    std::lock_guard<std::mutex> lk(g_sub_mtx);
    if (g_sub.paused != paused) {
        g_sub.paused = paused;
        g_sub.last_tick = std::chrono::steady_clock::now();
    }
}

void spidey_subtitles_draw() {
    if (!spidey_settings_get().subtitles_enabled) {
        return;
    }

    const char* speaker = nullptr;
    const char* text = nullptr;
    float alpha = 1.0f;

    {
        std::lock_guard<std::mutex> lk(g_sub_mtx);
        if (!g_sub.active || g_sub.cue_first >= g_sub.cue_last) return;

        auto now = std::chrono::steady_clock::now();
        if (g_sub.last_tick.time_since_epoch().count() != 0) {
            float dt = std::chrono::duration<float>(now - g_sub.last_tick).count();
            if (!g_sub.paused && dt > 0.0f && dt < 0.5f) {
                g_sub.elapsed_sec += dt;
            }
        }
        g_sub.last_tick = now;

        if (g_sub.elapsed_sec >= g_sub.total_duration_sec) {
            g_sub.active = false;
            g_sub.handle = 0;
            return;
        }

        // Select the active cue for the current elapsed timestamp
        size_t idx = g_sub.cue_first;
        for (size_t i = g_sub.cue_first; i < g_sub.cue_last; ++i) {
            if (g_sub.elapsed_sec >= kSpideySubtitles[i].start_sec) {
                idx = i;
            } else {
                break;
            }
        }

        const SubtitleCue& cue = kSpideySubtitles[idx];
        const bool is_first = (idx == g_sub.cue_first);
        const bool is_last  = (idx + 1 == g_sub.cue_last);
        const float cue_start = cue.start_sec;
        const float cue_end   = is_last ? g_sub.total_duration_sec : kSpideySubtitles[idx + 1].start_sec;
        const float local_t   = g_sub.elapsed_sec - cue_start;
        const float local_rem = cue_end - g_sub.elapsed_sec;

        // Smooth 110ms fade-in on first cue (60ms on cue swap) and 240ms fade-out on final cue
        const float fade_in  = is_first ? 0.11f : 0.06f;
        const float fade_out = is_last  ? 0.24f : 0.05f;
        if (local_t < fade_in) {
            alpha = std::clamp(local_t / fade_in, 0.0f, 1.0f);
        } else if (local_rem < fade_out) {
            alpha = std::clamp(local_rem / fade_out, 0.0f, 1.0f);
        }

        speaker = cue.speaker;
        text = cue.text;
    }

    if (!text || text[0] == '\0' || alpha <= 0.01f) return;

    ImGuiIO& io = ImGui::GetIO();
    const float dw = io.DisplaySize.x;
    const float dh = io.DisplaySize.y;
    if (dw < 160.0f || dh < 120.0f) return;

    // Responsive sizing across 720p, 1080p, 1440p, and 4K
    const float ui_scale = std::clamp(dh / 720.0f, 0.90f, 2.25f);
    ImFont* font = ImGui::GetFont();
    const float base_font_sz = std::max(13.0f, ImGui::GetFontSize());
    const float speaker_sz = std::round(base_font_sz * 1.18f * ui_scale);
    const float body_sz    = std::round(base_font_sz * 1.48f * ui_scale);

    const float pad_x = std::round(18.0f * ui_scale);
    const float pad_y = std::round(11.0f * ui_scale);
    const float accent_w = std::round(4.0f * ui_scale);
    const float max_wrap_w = std::min(dw * 0.72f, 920.0f * ui_scale);

    // Format uppercase speaker label
    std::string speaker_upper;
    if (speaker && speaker[0] != '\0') {
        speaker_upper.reserve(std::strlen(speaker));
        for (const char* p = speaker; *p; ++p) {
            unsigned char c = static_cast<unsigned char>(*p);
            speaker_upper.push_back((c >= 'a' && c <= 'z') ? static_cast<char>(c - 32) : static_cast<char>(c));
        }
    }

    const ImVec2 body_size = font
        ? font->CalcTextSizeA(body_sz, FLT_MAX, max_wrap_w, text)
        : ImGui::CalcTextSize(text, nullptr, false, max_wrap_w);

    const ImVec2 spk_size = (!speaker_upper.empty() && font)
        ? font->CalcTextSizeA(speaker_sz, FLT_MAX, max_wrap_w, speaker_upper.c_str())
        : ImVec2(0.0f, 0.0f);

    const float pill_pad_x = std::round(9.0f * ui_scale);
    const float pill_pad_y = std::round(3.0f * ui_scale);
    const float spk_row_h  = speaker_upper.empty() ? 0.0f : (spk_size.y + pill_pad_y * 2.0f + std::round(6.0f * ui_scale));

    const float content_w = std::max(body_size.x, spk_size.x + pill_pad_x * 2.0f);
    const float box_w = std::min(dw - 32.0f, content_w + pad_x * 2.0f + accent_w + 6.0f);
    const float box_h = spk_row_h + body_size.y + pad_y * 2.0f;

    const float bottom_margin = std::round(dh * 0.055f);
    const float box_x = std::round((dw - box_w) * 0.5f);
    const float box_y = std::round(dh - bottom_margin - box_h);

    const ImVec4 spk_col = get_speaker_color(speaker);
    const ImU32 bg_col = IM_COL32(8, 12, 22, static_cast<int>(214.0f * alpha));
    const ImU32 border_col = IM_COL32(
        static_cast<int>(spk_col.x * 255.0f),
        static_cast<int>(spk_col.y * 255.0f),
        static_cast<int>(spk_col.z * 255.0f),
        static_cast<int>(155.0f * alpha));
    const ImU32 accent_col = IM_COL32(
        static_cast<int>(spk_col.x * 255.0f),
        static_cast<int>(spk_col.y * 255.0f),
        static_cast<int>(spk_col.z * 255.0f),
        static_cast<int>(245.0f * alpha));
    const ImU32 pill_bg = IM_COL32(
        static_cast<int>(spk_col.x * 90.0f),
        static_cast<int>(spk_col.y * 90.0f),
        static_cast<int>(spk_col.z * 90.0f),
        static_cast<int>(175.0f * alpha));
    const ImU32 shadow_col = IM_COL32(0, 0, 0, static_cast<int>(220.0f * alpha));
    const ImU32 text_col   = IM_COL32(246, 249, 255, static_cast<int>(255.0f * alpha));

    ImDrawList* dl = ImGui::GetForegroundDrawList();
    if (!dl) return;

    const float rounding = std::round(8.0f * ui_scale);
    const ImVec2 p0(box_x, box_y);
    const ImVec2 p1(box_x + box_w, box_y + box_h);

    // Subtle outer drop shadow
    dl->AddRectFilled(ImVec2(p0.x + 2.0f, p0.y + 3.0f), ImVec2(p1.x + 2.0f, p1.y + 3.0f),
        IM_COL32(0, 0, 0, static_cast<int>(115.0f * alpha)), rounding);
    // Main backdrop
    dl->AddRectFilled(p0, p1, bg_col, rounding);
    dl->AddRect(p0, p1, border_col, rounding, 0, std::max(1.0f, 1.25f * ui_scale));
    // Left character-colored accent strip
    dl->AddRectFilled(
        ImVec2(p0.x + 2.0f, p0.y + 4.0f),
        ImVec2(p0.x + 2.0f + accent_w, p1.y - 4.0f),
        accent_col, std::round(2.0f * ui_scale));

    float cur_y = p0.y + pad_y;
    const float text_x = p0.x + pad_x + accent_w + 4.0f;

    // Speaker Name Pill Badge
    if (!speaker_upper.empty() && font) {
        ImVec2 sp0(text_x, cur_y);
        ImVec2 sp1(text_x + spk_size.x + pill_pad_x * 2.0f, cur_y + spk_size.y + pill_pad_y * 2.0f);
        dl->AddRectFilled(sp0, sp1, pill_bg, std::round(4.0f * ui_scale));
        dl->AddRect(sp0, sp1, border_col, std::round(4.0f * ui_scale), 0, 1.0f);
        ImVec2 sp_txt(sp0.x + pill_pad_x, sp0.y + pill_pad_y);
        dl->AddText(font, speaker_sz, ImVec2(sp_txt.x + 1.0f, sp_txt.y + 1.0f), shadow_col, speaker_upper.c_str());
        dl->AddText(font, speaker_sz, sp_txt, accent_col, speaker_upper.c_str());
        cur_y += spk_row_h;
    }

    // Wrapped dialogue line with crisp 1px drop shadow
    if (font) {
        const float wrap_w = std::max(80.0f, box_w - (pad_x * 2.0f + accent_w + 6.0f));
        const float sh = std::max(1.0f, std::round(1.4f * ui_scale));
        dl->AddText(font, body_sz, ImVec2(text_x + sh, cur_y + sh), shadow_col, text, nullptr, wrap_w);
        dl->AddText(font, body_sz, ImVec2(text_x, cur_y), text_col, text, nullptr, wrap_w);
    }
}
