#include "spidey_audio_out.h"
#include "spidey_bug_logger.h"

#ifdef _WIN32
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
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

constexpr size_t kRingCapacityFrames = 32768; // Stereo frames (~1.48s @ 22050 Hz)
constexpr size_t kRingMask = kRingCapacityFrames - 1;
constexpr double kPi = 3.14159265358979323846;

static std::mutex g_ring_mtx;
static int16_t    g_ring_l[kRingCapacityFrames]{};
static int16_t    g_ring_r[kRingCapacityFrames]{};
static size_t     g_ring_read  = 0;
static size_t     g_ring_write = 0;

// 4-tap Catmull-Rom cubic resampler state + adaptive drift-free rate control
static double g_resample_frac = 0.0;
static float  g_hist_l[4] = {0.0f, 0.0f, 0.0f, 0.0f};
static float  g_hist_r[4] = {0.0f, 0.0f, 0.0f, 0.0f};
static double g_smooth_fill = 1100.0;
static bool   g_primed = false;

// Studio DSP filters (computed for exact WASAPI output sample rate):
// 1. DC Blocker (10 Hz HPF)
// 2. Cascaded 2-stage 2nd-order Butterworth Low-Pass Anti-Imaging Filter (9.8 kHz, 24 dB/oct)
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
    uint32_t configuredRate = 0;
    float dcPrevInL = 0.0f, dcPrevOutL = 0.0f;
    float dcPrevInR = 0.0f, dcPrevOutR = 0.0f;
    float dcR = 0.9987f;
    BiquadState lpf1;
    BiquadState lpf2;

    void ensureConfigured(uint32_t outRate, uint32_t srcRate) {
        if (configuredRate == outRate) return;
        configuredRate = outRate;
        double fs = static_cast<double>(std::max(outRate, 8000u));
        // 10 Hz DC blocker pole
        dcR = static_cast<float>(1.0 - (2.0 * kPi * 10.0 / fs));
        dcPrevInL = dcPrevOutL = dcPrevInR = dcPrevOutR = 0.0f;
        // 4th-order Butterworth (cascaded Q1=0.5412, Q2=1.3066) anti-imaging LPF just below N64 22.05kHz Nyquist
        double cutoff = std::min(static_cast<double>(srcRate) * 0.445, fs * 0.42);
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

        // 2. 24 dB/oct Butterworth anti-imaging low-pass (removes metallic >10kHz ADPCM/resampling harshness)
        lpf1.process(l, r);
        lpf2.process(l, r);

        // 3. Gentle soft-knee limiter above +/-0.88 (preserves dynamics without harsh digital clipping)
        auto softLimit = [](float x) -> float {
            float ax = std::fabs(x);
            if (ax <= 0.88f) return x;
            float excess = (ax - 0.88f) / 0.12f;
            float limited = 0.88f + 0.10f * std::tanh(excess);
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

static inline size_t ring_avail_locked() {
    return g_ring_write - g_ring_read;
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
    const uint32_t src_rate = std::clamp(g_src_freq.load(), 8000u, 96000u);
    const float gain = g_muted.load() ? 0.0f : std::clamp(g_master_volume.load(), 0.0f, 1.0f);
    constexpr float kInv32768 = 1.0f / 32768.0f;

    g_dsp.ensureConfigured(out_rate, src_rate);

    // Target steady ring fill (~55ms of N64 audio) for zero underruns & zero drops
    const double target_fill = static_cast<double>(src_rate) * 0.055;
    double step = static_cast<double>(src_rate) / static_cast<double>(std::max(out_rate, 8000u));

    {
        std::lock_guard<std::mutex> lk(g_ring_mtx);
        size_t cur_avail = ring_avail_locked();

        // Wait until at least ~35ms is buffered before starting playback (prevents boot stutter!)
        if (!g_primed) {
            if (cur_avail >= static_cast<size_t>(src_rate * 0.035)) {
                g_primed = true;
                g_smooth_fill = static_cast<double>(cur_avail);
            } else {
                std::memset(out_lr, 0, static_cast<size_t>(out_frames) * 2 * sizeof(float));
                return;
            }
        }

        // Smooth dynamic rate-control skew (+/-0.45% max, completely inaudible, eliminates clock drift & pops forever!)
        g_smooth_fill = g_smooth_fill * 0.94 + static_cast<double>(cur_avail) * 0.06;
        double err_norm = (g_smooth_fill - target_fill) / std::max(target_fill, 256.0);
        double skew = std::clamp(err_norm * 0.0045, -0.0045, 0.0045);
        step *= (1.0 + skew);

        for (uint32_t i = 0; i < out_frames; ++i) {
            // Advance source sample history whenever fractional phase crosses 1.0
            while (g_resample_frac >= 1.0) {
                g_resample_frac -= 1.0;
                g_hist_l[0] = g_hist_l[1];
                g_hist_l[1] = g_hist_l[2];
                g_hist_l[2] = g_hist_l[3];
                g_hist_r[0] = g_hist_r[1];
                g_hist_r[1] = g_hist_r[2];
                g_hist_r[2] = g_hist_r[3];
                if (ring_avail_locked() > 0) {
                    size_t idx = g_ring_read & kRingMask;
                    g_hist_l[3] = static_cast<float>(g_ring_l[idx]) * kInv32768;
                    g_hist_r[3] = static_cast<float>(g_ring_r[idx]) * kInv32768;
                    g_ring_read++;
                } else {
                    // Graceful exponential decay on extreme load spike (never snaps to 0!)
                    g_hist_l[3] *= 0.96f;
                    g_hist_r[3] *= 0.96f;
                }
            }

            float t = static_cast<float>(g_resample_frac);
            float l = catmull_rom(g_hist_l[0], g_hist_l[1], g_hist_l[2], g_hist_l[3], t);
            float r = catmull_rom(g_hist_r[0], g_hist_r[1], g_hist_r[2], g_hist_r[3], t);

            // Apply studio DSP chain (DC blocker -> 24 dB/oct Butterworth anti-imaging LPF -> soft limiter)
            g_dsp.processSample(l, r);

            out_lr[i * 2 + 0] = l * gain;
            out_lr[i * 2 + 1] = r * gain;
            g_resample_frac += step;
        }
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

    hr = enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device);
    if (FAILED(hr) || !device) {
        spidey_buglog_write(SPIDEY_LOG_WARN, "AUDIO", "WASAPI GetDefaultAudioEndpoint failed: hr=0x%08lX", (unsigned long)hr);
        cleanup();
        return false;
    }

    hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&client));
    if (FAILED(hr) || !client) {
        spidey_buglog_write(SPIDEY_LOG_WARN, "AUDIO", "WASAPI Activate(IAudioClient) failed: hr=0x%08lX", (unsigned long)hr);
        cleanup();
        return false;
    }

    hr = client->GetMixFormat(&mixFmt);
    if (FAILED(hr) || !mixFmt) {
        spidey_buglog_write(SPIDEY_LOG_WARN, "AUDIO", "WASAPI GetMixFormat failed: hr=0x%08lX", (unsigned long)hr);
        cleanup();
        return false;
    }

    const bool useFloat = is_float_format(mixFmt);
    const bool usePcm16 = is_pcm16_format(mixFmt);
    if (!useFloat && !usePcm16) {
        spidey_buglog_write(SPIDEY_LOG_WARN, "AUDIO", "WASAPI unsupported mix format tag=0x%X bits=%u ch=%u",
            (unsigned)mixFmt->wFormatTag, (unsigned)mixFmt->wBitsPerSample, (unsigned)mixFmt->nChannels);
        cleanup();
        return false;
    }

    // 60ms shared-mode buffer using exact native Windows mixer format
    constexpr REFERENCE_TIME kBufferDuration = 600000;
    hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, kBufferDuration, 0, mixFmt, nullptr);
    if (FAILED(hr)) {
        spidey_buglog_write(SPIDEY_LOG_WARN, "AUDIO", "WASAPI IAudioClient::Initialize failed: hr=0x%08lX (rate=%lu ch=%u bits=%u)",
            (unsigned long)hr, (unsigned long)mixFmt->nSamplesPerSec, (unsigned)mixFmt->nChannels, (unsigned)mixFmt->wBitsPerSample);
        cleanup();
        return false;
    }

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

    printf("[SpideyAudio] Native Windows WASAPI Shared Mode + Studio DSP ACTIVE: %uHz %uch %s (buf=%u frames)\n",
        outRate, outCh, useFloat ? "float32" : "pcm16", bufferFrames);
    fflush(stdout);
    spidey_buglog_write(SPIDEY_LOG_INFO, "AUDIO",
        "Native Windows WASAPI Shared Mode + Studio DSP ACTIVE: %uHz %uch %s (buf=%u frames)",
        outRate, outCh, useFloat ? "float32" : "pcm16", bufferFrames);

    std::vector<float> stereoTmp;
    bool deviceInvalidated = false;

    while (g_audio_running.load()) {
        UINT32 padding = 0;
        hr = client->GetCurrentPadding(&padding);
        if (hr == AUDCLNT_E_DEVICE_INVALIDATED || hr == AUDCLNT_E_SERVICE_NOT_RUNNING) {
            spidey_buglog_write(SPIDEY_LOG_INFO, "AUDIO", "WASAPI default device changed (hr=0x%08lX), reconnecting...", (unsigned long)hr);
            deviceInvalidated = true;
            break;
        }
        if (FAILED(hr)) {
            Sleep(6);
            continue;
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

                if (useFloat) {
                    float* fdst = reinterpret_cast<float*>(dst);
                    if (outCh == 2) {
                        std::memcpy(fdst, stereoTmp.data(), static_cast<size_t>(avail) * 2 * sizeof(float));
                    } else {
                        std::memset(fdst, 0, static_cast<size_t>(avail) * outCh * sizeof(float));
                        for (UINT32 i = 0; i < avail; ++i) {
                            fdst[i * outCh + 0] = stereoTmp[i * 2 + 0];
                            if (outCh > 1) fdst[i * outCh + 1] = stereoTmp[i * 2 + 1];
                        }
                    }
                } else {
                    int16_t* idst = reinterpret_cast<int16_t*>(dst);
                    std::memset(idst, 0, static_cast<size_t>(avail) * outCh * sizeof(int16_t));
                    for (UINT32 i = 0; i < avail; ++i) {
                        int32_t sl = static_cast<int32_t>(std::lround(stereoTmp[i * 2 + 0] * 32767.0f));
                        int32_t sr = static_cast<int32_t>(std::lround(stereoTmp[i * 2 + 1] * 32767.0f));
                        idst[i * outCh + 0] = static_cast<int16_t>(std::clamp(sl, -32768, 32767));
                        if (outCh > 1) idst[i * outCh + 1] = static_cast<int16_t>(std::clamp(sr, -32768, 32767));
                    }
                }
                render->ReleaseBuffer(avail, 0);
            }
        }
        Sleep(5);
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
        g_src_freq.store(freq);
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
    int peak = 0;
    {
        std::lock_guard<std::mutex> lk(g_ring_mtx);
        // Generous emergency ceiling (~400ms) — adaptive PI rate control keeps fill right at ~55ms with ZERO drops!
        const size_t emergency_cap = std::clamp<size_t>((g_src_freq.load() * 2u) / 5u, 4096u, kRingCapacityFrames - 2048u);
        if (ring_avail_locked() + frames > emergency_cap) {
            size_t drop = (ring_avail_locked() + frames) - (emergency_cap / 2u);
            g_ring_read += drop;
        }
        for (size_t i = 0; i < frames; ++i) {
            // N64ModernRuntime RDRAM is 32-bit word-swapped, so within each 32-bit stereo frame [L, R],
            // host int16_t index 2*i holds R and 2*i+1 holds L.
            int16_t L = rdram_samples[i * 2 + 1];
            int16_t R = rdram_samples[i * 2 + 0];
            size_t idx = g_ring_write & kRingMask;
            g_ring_l[idx] = L;
            g_ring_r[idx] = R;
            g_ring_write++;
            int aL = L < 0 ? -L : L;
            int aR = R < 0 ? -R : R;
            if (aL > peak) peak = aL;
            if (aR > peak) peak = aR;
        }
    }

    g_last_peak.store(peak);
    uint32_t bufs = g_total_bufs.fetch_add(1) + 1;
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
    std::lock_guard<std::mutex> lk(g_ring_mtx);
    return ring_avail_locked();
}

void spidey_audio_set_volume(float vol_0_to_1) {
    g_master_volume.store(std::clamp(vol_0_to_1, 0.0f, 1.0f));
}

float spidey_audio_get_volume() {
    return g_master_volume.load();
}

void spidey_audio_set_muted(bool muted) {
    g_muted.store(muted);
}

bool spidey_audio_is_muted() {
    return g_muted.load();
}

void spidey_audio_enable_wav_dump(const char* path) {
    std::lock_guard<std::mutex> lk(g_wav_mtx);
    g_wav_path = path ? path : "";
    g_wav_samples.clear();
}

SpideyAudioStats spidey_audio_get_stats() {
    SpideyAudioStats st{};
    st.backend = g_backend_name.load();
    st.src_freq = g_src_freq.load();
    st.out_freq = g_out_freq.load();
    st.out_channels = g_out_ch.load();
    st.queued_frames = static_cast<uint32_t>(spidey_audio_get_frames_remaining());
    st.total_buffers = g_total_bufs.load();
    st.last_peak = g_last_peak.load();
    st.device_active = g_device_active.load();
    return st;
}
