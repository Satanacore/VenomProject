#pragma once

#include <cstddef>
#include <cstdint>

struct SpideyAudioStats {
    const char* backend = "none";
    uint32_t src_freq = 22050;
    uint32_t out_freq = 48000;
    uint32_t out_channels = 2;
    uint32_t queued_frames = 0;
    uint32_t total_buffers = 0;
    uint64_t total_frames_in = 0;
    uint32_t underruns = 0;
    uint32_t overflows = 0;
    int      last_peak = 0;
    bool     device_active = false;
};

void spidey_audio_init();
void spidey_audio_shutdown();
void spidey_audio_set_frequency(uint32_t freq);
void spidey_audio_queue_n64_samples(const int16_t* rdram_samples, size_t sample_count);
size_t spidey_audio_get_frames_remaining();

void spidey_audio_set_volume(float vol_0_to_1);
float spidey_audio_get_volume();
void spidey_audio_set_muted(bool muted);
bool spidey_audio_is_muted();

// Optional diagnostic WAV recorder (for automated verification only)
void spidey_audio_enable_wav_dump(const char* path);

SpideyAudioStats spidey_audio_get_stats();
