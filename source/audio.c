#include "audio.h"

#include <math.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

typedef struct {
    float freq_hz;
    float beats;
} MelodyEvent;

static const MelodyEvent k_phrase_events[] = {
    {195.998f, 2.0f}, {195.998f, 1.0f}, /* G3 x 2, G3 x 1 */
    {246.942f, 2.0f}, {293.665f, 1.0f}, /* B3 x 2, D4 x 1 */
    {246.942f, 3.0f},                 /* B3 x 3 */
    {195.998f, 3.0f},                 /* G3 x 3 */
    {220.000f, 2.0f}, {220.000f, 1.0f}, /* A3 x 2, A3 x 1 */
    {261.626f, 2.0f}, {261.626f, 1.0f}, /* C4 x 2, C4 x 1 */
    {138.591f, 3.0f}                  /* C#3 x 3 */
};

static const AudioSfxSpec k_sfx_specs[AUDIO_SFX_COUNT] = {
    {"snarl",   0.85f, 1001u},
    {"howl",    2.80f, 1002u},
    {"rooster", 1.00f, 1003u},
    {"cricket", 0.65f, 1004u},
    {"cicada",  2.20f, 1005u},
    {"bird1",   0.48f, 1006u},
    {"bird2",   0.54f, 1007u},
    {"bird3",   0.68f, 1008u},
    {"door",    1.36f, 1009u},
    {"knock",   0.60f, 1010u},
    {"slash",   0.42f, 1011u}
};

static uint32_t lcg_next(uint32_t *state) {
    *state = (uint32_t)((uint64_t)(*state) * 1664525ull + 1013904223ull);
    return *state;
}

static float lcg_unit(uint32_t *state) {
    return (float)(lcg_next(state) & 0x00ffffffu) / 8388608.0f - 1.0f;
}

static float clamp_f(float v, float lo, float hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

void audio_init(AudioEngineState *state) {
    if (!state) return;
    memset(state, 0, sizeof(*state));

    const double seconds_per_beat = 60.0 / (double)AUDIO_MELODY_BPM;
    double phrase_beats = 0.0;
    for (size_t i = 0; i < sizeof(k_phrase_events) / sizeof(k_phrase_events[0]); ++i) {
        phrase_beats += (double)k_phrase_events[i].beats;
    }

    state->phrase_samples = (uint32_t)(phrase_beats * seconds_per_beat * (double)AUDIO_SAMPLE_RATE);
    state->pause_samples = (uint32_t)((double)AUDIO_PAUSE_MEASURES * 3.0 * seconds_per_beat * (double)AUDIO_SAMPLE_RATE);
    state->cycle_samples = state->phrase_samples * 2u + state->pause_samples;
    state->playing = true;
}

void audio_set_playing(AudioEngineState *state, bool playing) {
    if (!state) return;
    state->playing = playing;
}

void audio_tick(AudioEngineState *state, uint32_t frames) {
    if (!state || !state->playing || state->cycle_samples == 0u) return;
    state->frame += frames;
    const uint32_t pos = state->frame % state->cycle_samples;
    if (pos < state->phrase_samples) {
        state->phrase_index = 0u;
    } else if (pos < state->phrase_samples * 2u) {
        state->phrase_index = 1u;
    } else {
        state->phrase_index = 2u; /* 4-bar rest window */
    }
}

void audio_trigger_sfx(AudioEngineState *state, AudioSfxId sfx) {
    if (!state || sfx < 0 || sfx >= AUDIO_SFX_COUNT) return;
    state->active_sfx_mask |= (1u << (uint32_t)sfx);
    state->sfx_trigger_count[sfx] += 1u;
}

void audio_trigger_voice_cue(AudioEngineState *state, const char *cue_text) {
    if (!state || !cue_text || cue_text[0] == '\0') return;
    state->voice_utterance_count += 1u;
}

int16_t audio_sample_karplus_strong(uint32_t sample_index, float freq_hz, uint32_t seed) {
    const float safe_freq = freq_hz > 20.0f ? freq_hz : 195.998f;
    uint32_t delay = (uint32_t)((float)AUDIO_SAMPLE_RATE / safe_freq + 0.5f);
    if (delay < 2u) delay = 2u;
    if (delay > 512u) delay = 512u;

    float ring[512];
    uint32_t rng = seed ? seed : 153u;
    for (uint32_t i = 0; i < delay; ++i) {
        ring[i] = lcg_unit(&rng) * 0.78f;
    }

    uint32_t cursor = 0u;
    float sample = 0.0f;
    const uint32_t steps = sample_index % 4096u;
    for (uint32_t i = 0; i <= steps; ++i) {
        const uint32_t next = (cursor + 1u) % delay;
        sample = ring[cursor];
        ring[cursor] = (ring[cursor] + ring[next]) * 0.497f;
        cursor = next;
    }

    const float env = clamp_f((float)sample_index / (float)(AUDIO_SAMPLE_RATE / 16u), 0.0f, 1.0f);
    const float scaled = clamp_f(sample * env * 0.52f, -1.0f, 1.0f);
    return (int16_t)(scaled * 32767.0f);
}

size_t audio_render_sfx_pcm(AudioSfxId sfx, int16_t *dst, size_t max_samples) {
    if (!dst || max_samples == 0u || sfx < 0 || sfx >= AUDIO_SFX_COUNT) return 0u;
    const AudioSfxSpec *spec = &k_sfx_specs[sfx];
    size_t count = (size_t)(spec->duration_seconds * (float)AUDIO_SAMPLE_RATE);
    if (count > max_samples) count = max_samples;

    uint32_t rng = spec->seed;
    float prev = 0.0f;
    for (size_t i = 0; i < count; ++i) {
        const float t = (float)i / (float)AUDIO_SAMPLE_RATE;
        const float env = sinf((float)M_PI * (float)i / (float)(count > 1u ? count : 1u));
        const float noise = lcg_unit(&rng);
        float sample = 0.0f;

        switch (sfx) {
            case AUDIO_SFX_SNARL:
                sample = (noise * 0.6f + sinf(2.0f * (float)M_PI * (92.0f - 34.0f * t) * t) * 0.4f) * 0.45f;
                break;
            case AUDIO_SFX_HOWL:
                sample = sinf(2.0f * (float)M_PI * (185.0f + 125.0f * (t / 2.8f)) * t + sinf(2.0f * (float)M_PI * 5.2f * t) * 1.4f) * 0.35f;
                break;
            case AUDIO_SFX_ROOSTER:
                sample = sinf(2.0f * (float)M_PI * (520.0f + 380.0f * t) * t) * (t < 0.9f ? 0.4f : 0.1f);
                break;
            case AUDIO_SFX_CRICKET:
                sample = (sinf(2.0f * (float)M_PI * 4400.0f * t) >= 0.0f ? 0.25f : -0.25f) * (sinf(2.0f * (float)M_PI * 12.0f * t) > 0.0f ? 1.0f : 0.0f);
                break;
            case AUDIO_SFX_CICADA:
                sample = (noise * 0.5f + (sinf(2.0f * (float)M_PI * 5400.0f * t) >= 0.0f ? 0.2f : -0.2f)) * 0.3f;
                break;
            case AUDIO_SFX_BIRD1:
            case AUDIO_SFX_BIRD2:
            case AUDIO_SFX_BIRD3: {
                const float base = sfx == AUDIO_SFX_BIRD1 ? 1600.0f : (sfx == AUDIO_SFX_BIRD2 ? 2100.0f : 1250.0f);
                sample = sinf(2.0f * (float)M_PI * (base + 500.0f * sinf(18.0f * t)) * t) * 0.25f;
                break;
            }
            case AUDIO_SFX_DOOR:
                sample = (noise * 0.35f + sinf(2.0f * (float)M_PI * (145.0f - 90.0f * t) * t) * 0.35f) * 0.45f;
                break;
            case AUDIO_SFX_KNOCK:
                sample = sinf(2.0f * (float)M_PI * 120.0f * t) * expf(-14.0f * fmodf(t, 0.24f)) * 0.65f;
                break;
            case AUDIO_SFX_SLASH:
                sample = (noise - prev) * 0.7f;
                prev = noise;
                break;
        }

        const float out = clamp_f(sample * env, -1.0f, 1.0f);
        dst[i] = (int16_t)(out * 32767.0f);
    }
    return count;
}

size_t audio_render_voice_pcm(const char *text, int16_t *dst, size_t max_samples) {
    if (!text || !dst || max_samples == 0u) return 0u;
    size_t len = strlen(text);
    if (len > 16u) len = 16u;
    const size_t per_glyph = AUDIO_SAMPLE_RATE / 12u;
    size_t total = len * per_glyph;
    if (total > max_samples) total = max_samples;

    for (size_t i = 0; i < total; ++i) {
        const size_t idx = i / per_glyph;
        const unsigned char ch = (unsigned char)text[idx];
        const float f1 = 260.0f + (float)(ch % 19u) * 28.0f;
        const float f2 = f1 * 2.35f;
        const float t = (float)i / (float)AUDIO_SAMPLE_RATE;
        const float env = sinf((float)M_PI * (float)(i % per_glyph) / (float)per_glyph);
        const float v = (0.65f * sinf(2.0f * (float)M_PI * f1 * t) +
                         0.35f * sinf(2.0f * (float)M_PI * f2 * t)) * 0.28f * env;
        dst[i] = (int16_t)(clamp_f(v, -1.0f, 1.0f) * 32767.0f);
    }
    return total;
}

const AudioSfxSpec *audio_sfx_spec(AudioSfxId sfx) {
    if (sfx < 0 || sfx >= AUDIO_SFX_COUNT) return NULL;
    return &k_sfx_specs[sfx];
}
