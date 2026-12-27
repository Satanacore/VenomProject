#include "spidey_audio_out.h"
#include "spidey_bug_logger.h"

#ifdef _WIN32
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <functiondiscoverykeys_devpkey.h>
#include <mmreg.h>
#include <ksmedia.h>
#include <mmsystem.h>
#else
#include <SDL.h>
#endif

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

// Lock-free SPSC ring buffer (power-of-two capacity: ~1.48s @ 22050 Hz).
// Producer = N64 libmus audio thread (osAiSetNextBuffer).
// Consumer = Dedicated THREAD_PRIORITY_TIME_CRITICAL WASAPI event-driven clock thread.
constexpr size_t kRingCapacityFrames = 32768;
constexpr size_t kRingMask = kRingCapacityFrames - 1;
constexpr double kPi = 3.14159265358979323846;

alignas(64) static std::atomic<uint64_t> g_ring_read{0};
alignas(64) static std::atomic<uint64_t> g_ring_write{0};
static int16_t g_ring_l[kRingCapacityFrames]{};
static int16_t g_ring_r[kRingCapacityFrames]{};

// Consumer-only 4-tap Catmull-Rom cubic resampler state + clickless fade envelope
static double g_resample_frac = 0.0;
static float  g_hist_l[4] = {0.0f, 0.0f, 0.0f, 0.0f};
static float  g_hist_r[4] = {0.0f, 0.0f, 0.0f, 0.0f};
static double g_smooth_fill = 1433.0;
static bool   g_primed = false;
static float  g_fade_gain = 0.0f;
static bool   g_in_underrun = false;

// Studio DSP filters (computed for exact WASAPI output rate AND N64 source rate):
// 1. DC Blocker (10 Hz HPF)
// 2. Cascaded 4th-order Butterworth Low-Pass Anti-Imaging Filter (24 dB/oct @ ~10.0 kHz for 22.05 kHz N64 audio)
struct BiquadState {
    float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f;
    float a1 = 0.0f, a2 = 0.0f;
    float z1L = 0.0f, z2L = 0.0f;
    float z1R = 0.0f, z2R = 0.0f;

    void configureLowpass(double sampleRate, double cutoffHz, double Q) {
        double fc = std::clamp(cutoffHz, 1000.0, sampleRate * 0.45);
        double w0 = 2.0 * kPi * fc / sampleRate;
        double cosw = std::cos(w0);
        double alpha = std::sin(w0) / (2.0 * Q);
        double a0 = 1.0 + alpha;
        b0 = static_cast<float>(((1.0 - cosw) * 0.5) / a0);
        b1 = static_cast<float>((1.0 - cosw) / a0);
        b2 = static_cast<float>(((1.0 - cosw) * 0.5) / a0);
        a1 = static_cast<float>((-2.0 * cosw) / a0);
        a2 = static_cast<float>((1.0 - alpha) / a0);
        z1L = z2L = z1R = z2R = 0.0f;
    }

    inline void process(float& l, float& r) {
        float yL = b0 * l + z1L;
        z1L = b1 * l - a1 * yL + z2L;
        z2L = b2 * l - a2 * yL;
        l = yL;

        float yR = b0 * r + z1R;
        z1R = b1 * r - a1 * yR + z2R;
        z2R = b2 * r - a2 * yR;
        r = yR;
    }
};

struct AudioDSPChain {
    uint32_t configuredOutRate = 0;
    uint32_t configuredSrcRate = 0;
    float dcPrevInL = 0.0f, dcPrevOutL = 0.0f;
    float dcPrevInR = 0.0f, dcPrevOutR = 0.0f;
    float dcR = 0.9987f;
    BiquadState lpf1;
    BiquadState lpf2;

    void ensureConfigured(uint32_t outRate, uint32_t srcRate) {
        if (configuredOutRate == outRate && configuredSrcRate == srcRate) return;
        configuredOutRate = outRate;
        configuredSrcRate = srcRate;
        double fs = static_cast<double>(std::max(outRate, 8000u));
        // 10 Hz DC blocker pole
        dcR = static_cast<float>(1.0 - (2.0 * kPi * 10.0 / fs));
        dcPrevInL = dcPrevOutL = dcPrevInR = dcPrevOutR = 0.0f;
        // 4th-order Butterworth (cascaded Q1=0.5412, Q2=1.3066) anti-imaging LPF cleanly
        // below N64 Nyquist (e.g. ~10.0 kHz for 22.05 kHz): crisp treble with zero metallic imaging.
        double cutoff = std::min(static_cast<double>(srcRate) * 0.4535, fs * 0.42);
        lpf1.configureLowpass(fs, cutoff, 0.54119610);
        lpf2.configureLowpass(fs, cutoff, 1.30656296);
    }

    inline void processSample(float& l, float& r) {
        // 1. DC Blocker
        float outL = l - dcPrevInL + dcR * dcPrevOutL;
        dcPrevInL = l; dcPrevOutL = outL;
        float outR = r - dcPrevInR + dcR * dcPrevOutR;
        dcPrevInR = r; dcPrevOutR = outR;
        l = outL; r = outR;

        // 2. 24 dB/oct Butterworth anti-imaging low-pass
        lpf1.process(l, r);
        lpf2.process(l, r);

        // 3. Gentle soft-knee limiter above +/-0.90 (preserves dynamics without digital clipping)
        auto softLimit = [](float x) -> float {
            float ax = std::fabs(x);
            if (ax <= 0.90f) return x;
            float excess = (ax - 0.90f) / 0.10f;
            float limited = 0.90f + 0.085f * std::tanh(excess);
            return (x < 0.0f) ? -limited : limited;
        };
        l = softLimit(l);
        r = softLimit(r);
    }
};

static AudioDSPChain g_dsp;

static std::atomic<bool>        g_audio_running{false};
static std::atomic<bool>        g_audio_shutting_down{false};
static std::atomic<uint32_t>    g_src_freq{22050};
static std::atomic<uint32_t>    g_out_freq{48000};
static std::atomic<uint32_t>    g_out_ch{2};
static std::atomic<uint32_t>    g_total_bufs{0};
static std::atomic<uint64_t>    g_total_frames_in{0};
static std::atomic<uint32_t>    g_underrun_count{0};
static std::atomic<uint32_t>    g_overflow_count{0};
static std::atomic<int>         g_last_peak{0};
static std::atomic<bool>        g_device_active{false};
static std::atomic<const char*> g_backend_name{"starting"};
static std::atomic<float>       g_master_volume{1.0f};
static std::atomic<bool>        g_muted{false};

static std::thread g_audio_thread;

// Optional diagnostic WAV capture (records exact post-DSP resampled 48kHz WASAPI output!)
static std::mutex  g_wav_mtx;
static std::string g_wav_path;
static std::vector<int16_t> g_wav_samples;
static uint32_t    g_wav_rate = 48000;

static inline uint64_t ring_avail_consumer(uint64_t& r_out, uint64_t& w_out) {
    r_out = g_ring_read.load(std::memory_order_relaxed);
    w_out = g_ring_write.load(std::memory_order_acquire);
    return (w_out >= r_out) ? (w_out - r_out) : 0;
}

static inline float catmull_rom(float y0, float y1, float y2, float y3, float t) {
    float c0 = y1;
    float c1 = 0.5f * (y2 - y0);
    float c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
    float c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
    return ((c3 * t + c2) * t + c1) * t + c0;
}

static void write_wav_if_enabled();

static void pull_resampled_stereo_float(float* out_lr, uint32_t out_frames, uint32_t out_rate) {
    const uint32_t src_rate = std::clamp(g_src_freq.load(std::memory_order_relaxed), 8000u, 96000u);
    const float master_gain = g_muted.load(std::memory_order_relaxed)
        ? 0.0f
        : std::clamp(g_master_volume.load(std::memory_order_relaxed), 0.0f, 1.0f);
    constexpr float kInv32768 = 1.0f / 32768.0f;

    g_dsp.ensureConfigured(out_rate, src_rate);

    // Steady target cushion (~85ms of native N64 audio).
    // Hardware AI FIFO status (osAiGetStatus) paces libmus right into [70ms .. 98ms],
    // absorbing heavy comic-panel CPU decodes while staying completely decoupled from video FPS.
    const double target_fill = static_cast<double>(src_rate) * 0.085;
    const double base_step   = static_cast<double>(src_rate) / static_cast<double>(std::max(out_rate, 8000u));
    const float  fade_up_inc = 1.0f / std::max(1.0f, static_cast<float>(out_rate) * 0.006f); // 6ms clickless fade-in
    const float  fade_dn_dec = 1.0f / std::max(1.0f, static_cast<float>(out_rate) * 0.004f); // 4ms clickless fade-out

    uint64_t r = 0, w = 0;
    uint64_t cur_avail = ring_avail_consumer(r, w);

    // Wait until ~55ms is buffered before starting playback (prevents boot stutter & clicks)
    if (!g_primed) {
        if (cur_avail >= static_cast<uint64_t>(src_rate * 0.055)) {
            g_primed = true;
            g_smooth_fill = static_cast<double>(cur_avail);
            g_fade_gain = 0.0f;
            g_in_underrun = false;
            g_resample_frac = 0.0;
            // Preload 4-tap Catmull-Rom history cleanly from first frames
            for (int h = 0; h < 4 && r < w; ++h) {
                size_t idx = static_cast<size_t>(r & kRingMask);
                g_hist_l[h] = static_cast<float>(g_ring_l[idx]) * kInv32768;
                g_hist_r[h] = static_cast<float>(g_ring_r[idx]) * kInv32768;
                r++;
            }
            g_ring_read.store(r, std::memory_order_release);
            cur_avail = w - r;
        } else {
            std::memset(out_lr, 0, static_cast<size_t>(out_frames) * 2 * sizeof(float));
            return;
        }
    }

    // Ultra-gentle, deadband-gated crystal drift trim (+/-0.12% max -> completely inaudible,
    // zero pitch wobble). Inside +/-16ms of target_fill, step is 100% exact src_rate / out_rate.
    g_smooth_fill = g_smooth_fill * 0.97 + static_cast<double>(cur_avail) * 0.03;
    const double deadband = static_cast<double>(src_rate) * 0.016;
    double err = g_smooth_fill - target_fill;
    double skew = 0.0;
    if (std::fabs(err) > deadband) {
        double adj = (err > 0.0) ? (err - deadband) : (err + deadband);
        double err_norm = adj / std::max(target_fill, 256.0);
        skew = std::clamp(err_norm * 0.0012, -0.0012, 0.0012);
    }
    const double step = base_step * (1.0 + skew);

    bool had_underrun_this_block = false;
    const uint64_t kResumeFrames = static_cast<uint64_t>(src_rate * 0.025); // 25ms cushion before resuming after stall
    for (uint32_t i = 0; i < out_frames; ++i) {
        if (g_in_underrun) {
            // Check every output sample if producer refilled enough cushion to resume cleanly!
            if ((w - r) >= kResumeFrames) {
                g_in_underrun = false;
                g_resample_frac = 0.0;
                for (int h = 0; h < 4 && r < w; ++h) {
                    size_t idx = static_cast<size_t>(r & kRingMask);
                    g_hist_l[h] = static_cast<float>(g_ring_l[idx]) * kInv32768;
                    g_hist_r[h] = static_cast<float>(g_ring_r[idx]) * kInv32768;
                    r++;
                }
            }
        }

        if (!g_in_underrun) {
            while (g_resample_frac >= 1.0) {
                g_resample_frac -= 1.0;
                if (r < w) {
                    g_hist_l[0] = g_hist_l[1];
                    g_hist_l[1] = g_hist_l[2];
                    g_hist_l[2] = g_hist_l[3];
                    g_hist_r[0] = g_hist_r[1];
                    g_hist_r[1] = g_hist_r[2];
                    g_hist_r[2] = g_hist_r[3];
                    size_t idx = static_cast<size_t>(r & kRingMask);
                    g_hist_l[3] = static_cast<float>(g_ring_l[idx]) * kInv32768;
                    g_hist_r[3] = static_cast<float>(g_ring_r[idx]) * kInv32768;
                    r++;
                } else {
                    // Extreme OS stall underrun: pause phase and fade out smoothly; resumes automatically
                    // once producer refills >= 25ms!
                    g_resample_frac = 0.0;
                    g_in_underrun = true;
                    had_underrun_this_block = true;
                    break;
                }
            }
        }

        if (g_in_underrun) {
            g_fade_gain = std::max(0.0f, g_fade_gain - fade_dn_dec);
        } else {
            g_fade_gain = std::min(1.0f, g_fade_gain + fade_up_inc);
        }

        float t = static_cast<float>(g_resample_frac);
        float l = catmull_rom(g_hist_l[0], g_hist_l[1], g_hist_l[2], g_hist_l[3], t);
        float r_s = catmull_rom(g_hist_r[0], g_hist_r[1], g_hist_r[2], g_hist_r[3], t);

        g_dsp.processSample(l, r_s);

        const float g = master_gain * g_fade_gain;
        out_lr[i * 2 + 0] = l * g;
        out_lr[i * 2 + 1] = r_s * g;
        if (!g_in_underrun) {
            g_resample_frac += step;
        }
    }

    // Publish updated consumer read cursor atomically (lock-free!)
    g_ring_read.store(r, std::memory_order_release);

    if (had_underrun_this_block) {
        g_underrun_count.fetch_add(1, std::memory_order_relaxed);
    }

    // Optional post-DSP WAV recording (exact 48 kHz output sent to Windows!)
    bool flush_wav = false;
    {
        std::lock_guard<std::mutex> lk(g_wav_mtx);
        if (!g_wav_path.empty()) {
            g_wav_rate = out_rate;
            for (uint32_t i = 0; i < out_frames; ++i) {
                int32_t sl = static_cast<int32_t>(std::lround(out_lr[i * 2 + 0] * 32767.0f));
                int32_t sr = static_cast<int32_t>(std::lround(out_lr[i * 2 + 1] * 32767.0f));
                g_wav_samples.push_back(static_cast<int16_t>(std::clamp(sl, -32768, 32767)));
                g_wav_samples.push_back(static_cast<int16_t>(std::clamp(sr, -32768, 32767)));
            }
            if (g_wav_samples.size() >= static_cast<size_t>(out_rate) * 2u * 12u) {
                flush_wav = true;
            }
        }
    }
    if (flush_wav) {
        write_wav_if_enabled();
        std::lock_guard<std::mutex> lk(g_wav_mtx);
        g_wav_path.clear();
    }
}

#ifdef _WIN32
static bool is_float_format(const WAVEFORMATEX* fmt) {
    if (!fmt) return false;
    if (fmt->wFormatTag == WAVE_FORMAT_IEEE_FLOAT) return true;
    if (fmt->wFormatTag == WAVE_FORMAT_EXTENSIBLE && fmt->cbSize >= 22) {
        const auto* ext = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(fmt);
        return IsEqualGUID(ext->SubFormat, KSDATAFORMAT_SUBTYPE_IEEE_FLOAT) != 0;
    }
    return false;
}

static bool is_pcm16_format(const WAVEFORMATEX* fmt) {
    if (!fmt || fmt->wBitsPerSample != 16) return false;
    if (fmt->wFormatTag == WAVE_FORMAT_PCM) return true;
    if (fmt->wFormatTag == WAVE_FORMAT_EXTENSIBLE && fmt->cbSize >= 22) {
        const auto* ext = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(fmt);
        return IsEqualGUID(ext->SubFormat, KSDATAFORMAT_SUBTYPE_PCM) != 0;
    }
    return false;
}

static std::string get_device_friendly_name_utf8(IMMDevice* dev) {
    if (!dev) return "(null)";
    IPropertyStore* props = nullptr;
    PROPVARIANT varName;
    PropVariantInit(&varName);
    std::string result = "(unknown)";
    if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &props)) && props) {
        if (SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &varName)) &&
            varName.vt == VT_LPWSTR && varName.pwszVal) {
            int n = WideCharToMultiByte(CP_UTF8, 0, varName.pwszVal, -1, nullptr, 0, nullptr, nullptr);
            if (n > 1) {
                result.assign(static_cast<size_t>(n - 1), '\0');
                WideCharToMultiByte(CP_UTF8, 0, varName.pwszVal, -1, result.data(), n, nullptr, nullptr);
            }
        }
        props->Release();
    }
    PropVariantClear(&varName);
    return result;
}

static std::wstring get_device_id_w(IMMDevice* dev) {
    if (!dev) return L"";
    LPWSTR raw = nullptr;
    std::wstring id;
    if (SUCCEEDED(dev->GetId(&raw)) && raw) {
        id = raw;
        CoTaskMemFree(raw);
    }
    return id;
}

static bool try_init_wasapi_device(IMMDevice* dev, IAudioClient** outClient, WAVEFORMATEX** outFmt, HRESULT* outHr) {
    *outClient = nullptr;
    *outFmt = nullptr;
    if (outHr) *outHr = E_POINTER;
    if (!dev) return false;

    IAudioClient* client = nullptr;
    WAVEFORMATEX* mixFmt = nullptr;
    HRESULT hr = dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&client));
    if (FAILED(hr) || !client) {
        if (outHr) *outHr = hr;
        return false;
    }

    // Check DevicePeriod first: a Bluetooth A2DP sink suspended by Hands-Free HFP reports defaultPeriod == 0
    // and blocks for ~2s per Initialize() call before failing with AUDCLNT_E_UNSUPPORTED_FORMAT (0x88890008).
    // Skipping immediately makes Bluetooth A2DP <-> Hands-Free failover and hot-swap instantaneous (<10ms)!
    REFERENCE_TIME defPeriod = 0, minPeriod = 0;
    HRESULT perHr = client->GetDevicePeriod(&defPeriod, &minPeriod);
    if (FAILED(perHr) || defPeriod <= 0) {
        if (outHr) *outHr = FAILED(perHr) ? perHr : AUDCLNT_E_UNSUPPORTED_FORMAT;
        client->Release();
        return false;
    }

    hr = client->GetMixFormat(&mixFmt);
    if (FAILED(hr) || !mixFmt) {
        if (outHr) *outHr = hr;
        client->Release();
        return false;
    }

    WAVEFORMATEX* closestFmt = nullptr;
    HRESULT fmtHr = client->IsFormatSupported(AUDCLNT_SHAREMODE_SHARED, mixFmt, &closestFmt);
    if (fmtHr == S_FALSE && closestFmt) {
        CoTaskMemFree(mixFmt);
        mixFmt = closestFmt;
    } else if (closestFmt) {
        CoTaskMemFree(closestFmt);
    }

    if (!is_float_format(mixFmt) && !is_pcm16_format(mixFmt)) {
        if (outHr) *outHr = AUDCLNT_E_UNSUPPORTED_FORMAT;
        CoTaskMemFree(mixFmt);
        client->Release();
        return false;
    }

    constexpr REFERENCE_TIME kBufferDuration = 600000; // 60ms shared buffer
    hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, kBufferDuration, 0, mixFmt, nullptr);
    if (FAILED(hr)) {
        // Retry with duration = 0 (let Windows Audio Engine choose its native period)
        client->Release(); client = nullptr;
        if (SUCCEEDED(dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&client))) && client) {
            hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, 0, 0, mixFmt, nullptr);
        }
    }
    if (FAILED(hr)) {
        // Retry with AUTOCONVERTPCM float32 stereo 48kHz
        if (client) { client->Release(); client = nullptr; }
        if (SUCCEEDED(dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&client))) && client) {
            WAVEFORMATEX fltFmt{};
            fltFmt.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
            fltFmt.nChannels = 2;
            fltFmt.nSamplesPerSec = 48000;
            fltFmt.wBitsPerSample = 32;
            fltFmt.nBlockAlign = 8;
            fltFmt.nAvgBytesPerSec = 48000 * 8;
            hr = client->Initialize(
                AUDCLNT_SHAREMODE_SHARED,
                AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
                0, 0, &fltFmt, nullptr);
            if (SUCCEEDED(hr)) {
                CoTaskMemFree(mixFmt);
                mixFmt = reinterpret_cast<WAVEFORMATEX*>(CoTaskMemAlloc(sizeof(WAVEFORMATEX)));
                if (mixFmt) {
                    std::memcpy(mixFmt, &fltFmt, sizeof(WAVEFORMATEX));
                } else {
                    hr = E_OUTOFMEMORY;
                }
            }
        }
    }

    if (FAILED(hr) || !client || !mixFmt) {
        if (outHr) *outHr = hr;
        if (mixFmt) CoTaskMemFree(mixFmt);
        if (client) client->Release();
        return false;
    }

    if (outHr) *outHr = S_OK;
    *outClient = client;
    *outFmt = mixFmt;
    return true;
}

static bool run_wasapi_session() {
    IMMDeviceEnumerator* enumerator = nullptr;
    IMMDevice* device = nullptr;
    IAudioClient* client = nullptr;
    IAudioRenderClient* render = nullptr;
    WAVEFORMATEX* mixFmt = nullptr;

    auto cleanup = [&]() {
        if (client) { client->Stop(); }
        if (render) { render->Release(); render = nullptr; }
        if (mixFmt) { CoTaskMemFree(mixFmt); mixFmt = nullptr; }
        if (client) { client->Release(); client = nullptr; }
        if (device) { device->Release(); device = nullptr; }
        if (enumerator) { enumerator->Release(); enumerator = nullptr; }
        g_device_active.store(false);
    };

    HRESULT hr = CoCreateInstance(
        __uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
        __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&enumerator));
    if (FAILED(hr) || !enumerator) {
        spidey_buglog_write(SPIDEY_LOG_WARN, "AUDIO", "WASAPI CoCreateInstance(MMDeviceEnumerator) failed: hr=0x%08lX", (unsigned long)hr);
        cleanup();
        return false;
    }

    std::wstring primaryDefaultId;
    std::wstring activeDeviceId;
    std::string activeDeviceName;
    bool usingPrimaryDefault = false;

    // 1. Try Windows default Multimedia / Console endpoint first (full Stereo 48kHz).
    // 2. If suspended (e.g., Bluetooth A2DP temporarily locked out by Hands-Free HFP returning 0x88890008),
    //    seamlessly fall back to eCommunications (the active Bluetooth Hands-Free headset!) or any
    //    other working active eRender WASAPI endpoint — and automatically hot-swap back once A2DP recovers!
    const ERole roles[] = { eMultimedia, eConsole, eCommunications };
    std::vector<std::wstring> triedIds;
    for (int rIdx = 0; rIdx < 3 && !client; ++rIdx) {
        IMMDevice* cand = nullptr;
        if (FAILED(enumerator->GetDefaultAudioEndpoint(eRender, roles[rIdx], &cand)) || !cand) continue;
        std::wstring cid = get_device_id_w(cand);
        if (rIdx == 0) primaryDefaultId = cid;
        bool alreadyTried = std::find(triedIds.begin(), triedIds.end(), cid) != triedIds.end();
        if (!alreadyTried) {
            triedIds.push_back(cid);
            HRESULT initHr = S_OK;
            if (try_init_wasapi_device(cand, &client, &mixFmt, &initHr)) {
                device = cand;
                activeDeviceId = cid;
                activeDeviceName = get_device_friendly_name_utf8(cand);
                usingPrimaryDefault = (rIdx == 0);
                break;
            } else {
                std::string cname = get_device_friendly_name_utf8(cand);
                spidey_buglog_write(SPIDEY_LOG_WARN, "AUDIO",
                    "WASAPI role=%d ('%s') Initialize failed: hr=0x%08lX (trying next active endpoint)",
                    rIdx, cname.c_str(), (unsigned long)initHr);
            }
        }
        cand->Release();
    }

    // 3. If all default roles failed, enumerate all active eRender endpoints and pick the first healthy one.
    if (!client) {
        IMMDeviceCollection* col = nullptr;
        if (SUCCEEDED(enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &col)) && col) {
            UINT cnt = 0;
            col->GetCount(&cnt);
            for (UINT i = 0; i < cnt && !client; ++i) {
                IMMDevice* cand = nullptr;
                if (FAILED(col->Item(i, &cand)) || !cand) continue;
                std::wstring cid = get_device_id_w(cand);
                bool alreadyTried = std::find(triedIds.begin(), triedIds.end(), cid) != triedIds.end();
                if (!alreadyTried) {
                    triedIds.push_back(cid);
                    HRESULT initHr = S_OK;
                    if (try_init_wasapi_device(cand, &client, &mixFmt, &initHr)) {
                        device = cand;
                        activeDeviceId = cid;
                        activeDeviceName = get_device_friendly_name_utf8(cand);
                        usingPrimaryDefault = false;
                        break;
                    }
                }
                cand->Release();
            }
            col->Release();
        }
    }

    if (!client || !mixFmt) {
        spidey_buglog_write(SPIDEY_LOG_WARN, "AUDIO", "WASAPI: no active render endpoint could be initialized.");
        cleanup();
        return false;
    }

    const bool finalUseFloat = is_float_format(mixFmt);
    UINT32 bufferFrames = 0;
    hr = client->GetBufferSize(&bufferFrames);
    if (FAILED(hr) || bufferFrames == 0) {
        cleanup();
        return false;
    }

    hr = client->GetService(__uuidof(IAudioRenderClient), reinterpret_cast<void**>(&render));
    if (FAILED(hr) || !render) {
        cleanup();
        return false;
    }

    BYTE* initDst = nullptr;
    if (SUCCEEDED(render->GetBuffer(bufferFrames, &initDst)) && initDst) {
        std::memset(initDst, 0, static_cast<size_t>(bufferFrames) * mixFmt->nBlockAlign);
        render->ReleaseBuffer(bufferFrames, AUDCLNT_BUFFERFLAGS_SILENT);
    }

    hr = client->Start();
    if (FAILED(hr)) {
        spidey_buglog_write(SPIDEY_LOG_WARN, "AUDIO", "WASAPI IAudioClient::Start failed: hr=0x%08lX", (unsigned long)hr);
        cleanup();
        return false;
    }

    const uint32_t outRate = mixFmt->nSamplesPerSec;
    const uint32_t outCh   = mixFmt->nChannels;
    g_out_freq.store(outRate);
    g_out_ch.store(outCh);
    g_backend_name.store("WASAPI-DSP");
    g_device_active.store(true);

    printf("[SpideyAudio] Native Windows WASAPI Shared Mode + Lock-Free Studio DSP ACTIVE: '%s' %uHz %uch %s (buf=%u frames, primary=%d)\n",
        activeDeviceName.c_str(), outRate, outCh, finalUseFloat ? "float32" : "pcm16", bufferFrames, usingPrimaryDefault ? 1 : 0);
    fflush(stdout);
    spidey_buglog_write(SPIDEY_LOG_INFO, "AUDIO",
        "Native Windows WASAPI Shared Mode + Lock-Free Studio DSP ACTIVE: '%s' %uHz %uch %s (buf=%u frames, primary=%d)",
        activeDeviceName.c_str(), outRate, outCh, finalUseFloat ? "float32" : "pcm16", bufferFrames, usingPrimaryDefault ? 1 : 0);

    std::vector<float> stereoTmp;
    stereoTmp.reserve(static_cast<size_t>(bufferFrames) * 2);
    bool deviceInvalidated = false;
    DWORD lastDefaultCheckMs = GetTickCount();

    while (g_audio_running.load(std::memory_order_relaxed)) {
        UINT32 padding = 0;
        hr = client->GetCurrentPadding(&padding);
        if (hr == AUDCLNT_E_DEVICE_INVALIDATED || hr == AUDCLNT_E_SERVICE_NOT_RUNNING) {
            spidey_buglog_write(SPIDEY_LOG_INFO, "AUDIO", "WASAPI active device invalidated (hr=0x%08lX), reconnecting...", (unsigned long)hr);
            deviceInvalidated = true;
            break;
        }
        if (FAILED(hr)) {
            Sleep(4);
            continue;
        }

        // Every 2 seconds, check if Windows' default output device changed OR if primary Bluetooth A2DP recovered.
        DWORD nowMs = GetTickCount();
        if (static_cast<DWORD>(nowMs - lastDefaultCheckMs) >= 2000u) {
            lastDefaultCheckMs = nowMs;
            IMMDevice* defDev = nullptr;
            if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eRender, eMultimedia, &defDev)) && defDev) {
                std::wstring defId = get_device_id_w(defDev);
                bool shouldSwap = false;
                if (!defId.empty() && defId != activeDeviceId) {
                    // Only hot-swap if the new default endpoint is actually ready (DevicePeriod > 0),
                    // preventing audio drops while Bluetooth A2DP is still negotiating or in Hands-Free mode.
                    IAudioClient* probeClient = nullptr;
                    if (SUCCEEDED(defDev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&probeClient))) && probeClient) {
                        REFERENCE_TIME dp = 0, mp = 0;
                        if (SUCCEEDED(probeClient->GetDevicePeriod(&dp, &mp)) && dp > 0) {
                            shouldSwap = true;
                        }
                        probeClient->Release();
                    }
                }
                defDev->Release();
                if (shouldSwap) {
                    spidey_buglog_write(SPIDEY_LOG_INFO, "AUDIO", "WASAPI primary default endpoint changed/recovered, hot-swapping...");
                    deviceInvalidated = true;
                    break;
                }
            }
        }

        UINT32 avail = (bufferFrames > padding) ? (bufferFrames - padding) : 0;
        if (avail >= 64) {
            BYTE* dst = nullptr;
            hr = render->GetBuffer(avail, &dst);
            if (hr == AUDCLNT_E_DEVICE_INVALIDATED) {
                deviceInvalidated = true;
                break;
            }
            if (SUCCEEDED(hr) && dst) {
                stereoTmp.resize(static_cast<size_t>(avail) * 2);
                pull_resampled_stereo_float(stereoTmp.data(), avail, outRate);

                if (finalUseFloat) {
                    float* fdst = reinterpret_cast<float*>(dst);
                    if (outCh == 2) {
                        std::memcpy(fdst, stereoTmp.data(), static_cast<size_t>(avail) * 2 * sizeof(float));
                    } else if (outCh == 1) {
                        for (UINT32 i = 0; i < avail; ++i) {
                            fdst[i] = 0.5f * (stereoTmp[i * 2 + 0] + stereoTmp[i * 2 + 1]);
                        }
                    } else {
                        std::memset(fdst, 0, static_cast<size_t>(avail) * outCh * sizeof(float));
                        for (UINT32 i = 0; i < avail; ++i) {
                            fdst[i * outCh + 0] = stereoTmp[i * 2 + 0];
                            fdst[i * outCh + 1] = stereoTmp[i * 2 + 1];
                        }
                    }
                } else {
                    int16_t* idst = reinterpret_cast<int16_t*>(dst);
                    if (outCh == 1) {
                        for (UINT32 i = 0; i < avail; ++i) {
                            float m = 0.5f * (stereoTmp[i * 2 + 0] + stereoTmp[i * 2 + 1]);
                            int32_t sm = static_cast<int32_t>(std::lround(m * 32767.0f));
                            idst[i] = static_cast<int16_t>(std::clamp(sm, -32768, 32767));
                        }
                    } else {
                        std::memset(idst, 0, static_cast<size_t>(avail) * outCh * sizeof(int16_t));
                        for (UINT32 i = 0; i < avail; ++i) {
                            int32_t sl = static_cast<int32_t>(std::lround(stereoTmp[i * 2 + 0] * 32767.0f));
                            int32_t sr = static_cast<int32_t>(std::lround(stereoTmp[i * 2 + 1] * 32767.0f));
                            idst[i * outCh + 0] = static_cast<int16_t>(std::clamp(sl, -32768, 32767));
                            idst[i * outCh + 1] = static_cast<int16_t>(std::clamp(sr, -32768, 32767));
                        }
                    }
                }
                render->ReleaseBuffer(avail, 0);
            }
        }
        Sleep(2);
    }

    cleanup();
    return deviceInvalidated;
}

static void run_waveout_fallback() {
    constexpr uint32_t kRate = 48000;
    constexpr uint32_t kChunkFrames = 960; // 20 ms
    constexpr int      kNumBufs = 4;

    WAVEFORMATEX wfx{};
    wfx.wFormatTag      = WAVE_FORMAT_PCM;
    wfx.nChannels       = 2;
    wfx.nSamplesPerSec  = kRate;
    wfx.wBitsPerSample  = 16;
    wfx.nBlockAlign     = 4;
    wfx.nAvgBytesPerSec = kRate * 4;

    HWAVEOUT hwo = nullptr;
    MMRESULT res = waveOutOpen(&hwo, WAVE_MAPPER, &wfx, 0, 0, CALLBACK_NULL);
    if (res != MMSYSERR_NOERROR || !hwo) {
        g_backend_name.store("silent-no-device");
        spidey_buglog_write(SPIDEY_LOG_WARN, "AUDIO", "waveOutOpen fallback also failed (mmr=%u) - running silent.", (unsigned)res);
        std::vector<float> dummy(kChunkFrames * 2);
        while (g_audio_running.load()) {
            pull_resampled_stereo_float(dummy.data(), kChunkFrames, kRate);
            Sleep(20);
        }
        return;
    }

    g_out_freq.store(kRate);
    g_out_ch.store(2);
    g_backend_name.store("WinMM-DSP");
    g_device_active.store(true);
    printf("[SpideyAudio] WinMM waveOut + Studio DSP Fallback ACTIVE: %uHz 2ch pcm16\n", kRate);
    fflush(stdout);
    spidey_buglog_write(SPIDEY_LOG_INFO, "AUDIO", "WinMM waveOut + Studio DSP Fallback ACTIVE: %uHz 2ch pcm16", kRate);

    std::vector<int16_t> pcmBufs[kNumBufs];
    WAVEHDR hdrs[kNumBufs]{};
    for (int i = 0; i < kNumBufs; ++i) {
        pcmBufs[i].assign(kChunkFrames * 2, 0);
        hdrs[i].lpData = reinterpret_cast<LPSTR>(pcmBufs[i].data());
        hdrs[i].dwBufferLength = kChunkFrames * 2 * sizeof(int16_t);
        waveOutPrepareHeader(hwo, &hdrs[i], sizeof(WAVEHDR));
        waveOutWrite(hwo, &hdrs[i], sizeof(WAVEHDR));
    }

    std::vector<float> stereoTmp(kChunkFrames * 2);
    while (g_audio_running.load()) {
        bool wroteAny = false;
        for (int i = 0; i < kNumBufs; ++i) {
            if (hdrs[i].dwFlags & WHDR_DONE) {
                pull_resampled_stereo_float(stereoTmp.data(), kChunkFrames, kRate);
                for (uint32_t s = 0; s < kChunkFrames * 2; ++s) {
                    int32_t v = static_cast<int32_t>(std::lround(stereoTmp[s] * 32767.0f));
                    pcmBufs[i][s] = static_cast<int16_t>(std::clamp(v, -32768, 32767));
                }
                waveOutWrite(hwo, &hdrs[i], sizeof(WAVEHDR));
                wroteAny = true;
            }
        }
        if (!wroteAny) Sleep(5);
    }

    waveOutReset(hwo);
    for (int i = 0; i < kNumBufs; ++i) {
        waveOutUnprepareHeader(hwo, &hdrs[i], sizeof(WAVEHDR));
    }
    waveOutClose(hwo);
    g_device_active.store(false);
}

static void audio_render_thread_main() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    HRESULT comHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    while (g_audio_running.load()) {
        bool wantReconnect = run_wasapi_session();
        if (!g_audio_running.load()) break;
        if (wantReconnect) {
            Sleep(200);
            continue;
        }
        run_waveout_fallback();
        break;
    }

    if (SUCCEEDED(comHr)) {
        CoUninitialize();
    }
}
#else
static SDL_AudioDeviceID g_sdl_audio_dev = 0;

static void sdl_audio_callback(void*, Uint8* stream, int len) {
    if (!stream || len <= 0) return;
    uint32_t out_frames = static_cast<uint32_t>(len) / (2u * sizeof(float));
    uint32_t out_rate = g_out_freq.load();
    if (out_rate == 0) out_rate = 48000;
    pull_resampled_stereo_float(reinterpret_cast<float*>(stream), out_frames, out_rate);
}

static void audio_render_thread_main() {
    if ((SDL_WasInit(SDL_INIT_AUDIO) & SDL_INIT_AUDIO) == 0) {
        if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) {
            spidey_buglog_write(SPIDEY_LOG_WARN, "AUDIO", "SDL_InitSubSystem(SDL_INIT_AUDIO) failed: %s", SDL_GetError());
            return;
        }
    }

    SDL_AudioSpec want{}, have{};
    want.freq     = 48000;
    want.format   = AUDIO_F32SYS;
    want.channels = 2;
    want.samples  = 512;
    want.callback = sdl_audio_callback;

    g_sdl_audio_dev = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
    if (g_sdl_audio_dev == 0) {
        spidey_buglog_write(SPIDEY_LOG_WARN, "AUDIO", "SDL_OpenAudioDevice failed: %s", SDL_GetError());
        return;
    }

    g_out_freq.store(static_cast<uint32_t>(have.freq > 0 ? have.freq : 48000));
    g_backend_name.store("SDL2-DSP");
    g_device_active.store(true);

    printf("[SpideyAudio] Linux SDL2 Audio + Studio DSP ACTIVE: %uHz %uch float32 (buf=%u frames)\n",
        g_out_freq.load(), (unsigned)have.channels, (unsigned)have.samples);
    fflush(stdout);
    spidey_buglog_write(SPIDEY_LOG_INFO, "AUDIO",
        "Linux SDL2 Audio + Studio DSP ACTIVE: %uHz %uch float32 (buf=%u frames)",
        g_out_freq.load(), (unsigned)have.channels, (unsigned)have.samples);

    SDL_PauseAudioDevice(g_sdl_audio_dev, 0);
    while (g_audio_running.load()) {
        SDL_Delay(20);
    }

    SDL_CloseAudioDevice(g_sdl_audio_dev);
    g_sdl_audio_dev = 0;
    g_device_active.store(false);
}
#endif

static void write_wav_if_enabled() {
    std::lock_guard<std::mutex> lk(g_wav_mtx);
    if (g_wav_path.empty() || g_wav_samples.empty()) return;
    std::ofstream f(g_wav_path, std::ios::binary);
    if (!f.is_open()) return;
    uint32_t dataBytes = static_cast<uint32_t>(g_wav_samples.size() * sizeof(int16_t));
    uint32_t riffSize = 36u + dataBytes;
    uint16_t audioFmt = 1, channels = 2, blockAlign = 4, bitsPerSample = 16;
    uint32_t sampleRate = g_wav_rate;
    uint32_t byteRate = sampleRate * blockAlign;
    uint32_t fmtSize = 16;
    f.write("RIFF", 4); f.write(reinterpret_cast<const char*>(&riffSize), 4);
    f.write("WAVE", 4);
    f.write("fmt ", 4); f.write(reinterpret_cast<const char*>(&fmtSize), 4);
    f.write(reinterpret_cast<const char*>(&audioFmt), 2);
    f.write(reinterpret_cast<const char*>(&channels), 2);
    f.write(reinterpret_cast<const char*>(&sampleRate), 4);
    f.write(reinterpret_cast<const char*>(&byteRate), 4);
    f.write(reinterpret_cast<const char*>(&blockAlign), 2);
    f.write(reinterpret_cast<const char*>(&bitsPerSample), 2);
    f.write("data", 4); f.write(reinterpret_cast<const char*>(&dataBytes), 4);
    f.write(reinterpret_cast<const char*>(g_wav_samples.data()), dataBytes);
    f.close();
    printf("[SpideyAudio] Saved post-DSP WAV: %s (%zu stereo frames @ %uHz)\n",
        g_wav_path.c_str(), g_wav_samples.size() / 2, sampleRate);
    fflush(stdout);
    g_wav_samples.clear();
}

} // namespace

void spidey_audio_init() {
    if (g_audio_shutting_down.load()) return;
    bool expected = false;
    if (!g_audio_running.compare_exchange_strong(expected, true)) return;
    g_audio_thread = std::thread(audio_render_thread_main);
}

void spidey_audio_shutdown() {
    g_audio_shutting_down.store(true);
    if (!g_audio_running.exchange(false)) return;
    if (g_audio_thread.joinable()) g_audio_thread.join();
    write_wav_if_enabled();
}

void spidey_audio_set_frequency(uint32_t freq) {
    if (g_audio_shutting_down.load()) return;
    if (freq >= 8000 && freq <= 96000) {
        g_src_freq.store(freq, std::memory_order_relaxed);
        printf("[SpideyAudio] N64 AI sample rate set to %uHz (Catmull-Rom cubic + 24dB/oct LPF -> %s @ %uHz)\n",
            freq, g_backend_name.load(), g_out_freq.load());
        fflush(stdout);
        spidey_buglog_write(SPIDEY_LOG_INFO, "AUDIO",
            "N64 AI sample rate set to %uHz (Catmull-Rom cubic + 24dB/oct LPF -> %s @ %uHz)",
            freq, g_backend_name.load(), g_out_freq.load());
    }
    if (!g_audio_running.load()) {
        spidey_audio_init();
    }
}

void spidey_audio_queue_n64_samples(const int16_t* rdram_samples, size_t sample_count) {
    if (!rdram_samples || sample_count < 2 || g_audio_shutting_down.load()) return;
    if (!g_audio_running.load()) spidey_audio_init();

    const size_t frames = sample_count / 2;
    const uint64_t r = g_ring_read.load(std::memory_order_acquire);
    uint64_t w = g_ring_write.load(std::memory_order_relaxed);
    const uint64_t used = (w >= r) ? (w - r) : 0;
    const uint64_t free_space = (kRingCapacityFrames > used + 64) ? (kRingCapacityFrames - used - 64) : 0;

    size_t to_write = frames;
    if (to_write > free_space) {
        // Strictly lock-free SPSC: producer NEVER mutates g_ring_read.
        // With osAiGetStatus FIFO pacing active, this emergency path should stay at 0 overflows.
        g_overflow_count.fetch_add(1, std::memory_order_relaxed);
        to_write = static_cast<size_t>(free_space);
    }

    int peak = 0;
    for (size_t i = 0; i < to_write; ++i) {
        // N64ModernRuntime RDRAM is 32-bit word-swapped, so within each 32-bit stereo frame [L, R],
        // host int16_t index 2*i holds R and 2*i+1 holds L.
        int16_t L = rdram_samples[i * 2 + 1];
        int16_t R = rdram_samples[i * 2 + 0];
        size_t idx = static_cast<size_t>(w & kRingMask);
        g_ring_l[idx] = L;
        g_ring_r[idx] = R;
        w++;
        int aL = L < 0 ? -L : L;
        int aR = R < 0 ? -R : R;
        if (aL > peak) peak = aL;
        if (aR > peak) peak = aR;
    }
    if (to_write > 0) {
        g_ring_write.store(w, std::memory_order_release);
        g_total_frames_in.fetch_add(to_write, std::memory_order_relaxed);
    }

    g_last_peak.store(peak, std::memory_order_relaxed);
    uint32_t bufs = g_total_bufs.fetch_add(1, std::memory_order_relaxed) + 1;
    static bool s_logged_nonzero = false;
    if (!s_logged_nonzero && peak > 64) {
        s_logged_nonzero = true;
        printf("[SpideyAudio] LIVE STUDIO DSP PCM ACTIVE! buf#%u frames=%zu src=%uHz out=%s@%uHz peak=%d active=%d\n",
            bufs, frames, g_src_freq.load(), g_backend_name.load(), g_out_freq.load(), peak, (int)g_device_active.load());
        fflush(stdout);
        spidey_buglog_write(SPIDEY_LOG_INFO, "AUDIO",
            "LIVE STUDIO DSP PCM ACTIVE! buf#%u frames=%zu src=%uHz out=%s@%uHz peak=%d active=%d",
            bufs, frames, g_src_freq.load(), g_backend_name.load(), g_out_freq.load(), peak, (int)g_device_active.load());
    }
}

size_t spidey_audio_get_frames_remaining() {
    uint64_t r = g_ring_read.load(std::memory_order_acquire);
    uint64_t w = g_ring_write.load(std::memory_order_acquire);
    return (w >= r) ? static_cast<size_t>(w - r) : 0;
}

void spidey_audio_set_volume(float vol_0_to_1) {
    g_master_volume.store(std::clamp(vol_0_to_1, 0.0f, 1.0f), std::memory_order_relaxed);
}

float spidey_audio_get_volume() {
    return g_master_volume.load(std::memory_order_relaxed);
}

void spidey_audio_set_muted(bool muted) {
    g_muted.store(muted, std::memory_order_relaxed);
}

bool spidey_audio_is_muted() {
    return g_muted.load(std::memory_order_relaxed);
}

void spidey_audio_enable_wav_dump(const char* path) {
    std::lock_guard<std::mutex> lk(g_wav_mtx);
    g_wav_path = path ? path : "";
    g_wav_samples.clear();
}

SpideyAudioStats spidey_audio_get_stats() {
    SpideyAudioStats st{};
    st.backend = g_backend_name.load();
    st.src_freq = g_src_freq.load(std::memory_order_relaxed);
    st.out_freq = g_out_freq.load(std::memory_order_relaxed);
    st.out_channels = g_out_ch.load(std::memory_order_relaxed);
    st.queued_frames = static_cast<uint32_t>(spidey_audio_get_frames_remaining());
    st.total_buffers = g_total_bufs.load(std::memory_order_relaxed);
    st.total_frames_in = g_total_frames_in.load(std::memory_order_relaxed);
    st.underruns = g_underrun_count.load(std::memory_order_relaxed);
    st.overflows = g_overflow_count.load(std::memory_order_relaxed);
    st.last_peak = g_last_peak.load(std::memory_order_relaxed);
    st.device_active = g_device_active.load(std::memory_order_relaxed);
    return st;
}
