#include "audio.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

// SMOKE_TEST is always defined by the Makefile (as 0 or 1), so test its value.
#if defined(HW_RVL) && !(SMOKE_TEST)
#define ENDLESS_NIGHTS_USE_ASND 1
#include <asndlib.h>
#include <wiiuse/wpad.h>
#else
#define ENDLESS_NIGHTS_USE_ASND 0
#endif

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define AUDIO_MUSIC_VOICE 0
#define AUDIO_SFX_VOICE_BASE 1
#define AUDIO_SFX_VOICE_SLOTS 4
#define AUDIO_MUSIC_CHUNK_SAMPLES 4096u
#define AUDIO_MAX_SFX_SAMPLES (AUDIO_SAMPLE_RATE * 3u)
#define AUDIO_MAX_VOICE_SAMPLES (AUDIO_SAMPLE_RATE * 2u)

/* Death-whistle tracks: raw 44.1 kHz mono s16le, embedded with .incbin. */
#define DEATH_TRACKS_ENABLED 1
/* Set to 1 to restore sound effects, voice cues, ambience, and Wiimote speaker. */
#define AUDIO_SFX_ENABLED 1
/* Ambient fire and weather bed. Rebuilt at most every 2 s, or when its level changes. */
#define AUDIO_AMBIENT_ENABLED 1
#define AUDIO_AMBIENT_REBUILD_SAMPLES (AUDIO_SAMPLE_RATE * 2u)
#define DEATH_PCM_RATE 44100
#define DEATH_PRIMARY_VOICE AUDIO_MUSIC_VOICE
#define DEATH_SHADOW_VOICE 5
#define DEATH_DAY_VOLUME 200
#define DEATH_NIGHT_VOL_MIN 40
#define DEATH_NIGHT_VOL_MAX 255
#define DEATH_NIGHT_RAMP_STEP 3

#if ENDLESS_NIGHTS_USE_ASND && DEATH_TRACKS_ENABLED
__asm__(
    ".section .rodata\n"
    ".balign 32\n"
    ".global endless_death_primary_pcm\n"
    "endless_death_primary_pcm:\n"
    ".incbin \"../source/music/death_whistle_primary.pcm\"\n"
    ".global endless_death_primary_pcm_end\n"
    "endless_death_primary_pcm_end:\n"
    ".balign 32\n"
    ".global endless_death_shadow_pcm\n"
    "endless_death_shadow_pcm:\n"
    ".incbin \"../source/music/death_whistle_shadow.pcm\"\n"
    ".global endless_death_shadow_pcm_end\n"
    "endless_death_shadow_pcm_end:\n"
    ".previous\n");
extern const uint8_t endless_death_primary_pcm[];
extern const uint8_t endless_death_primary_pcm_end[];
extern const uint8_t endless_death_shadow_pcm[];
extern const uint8_t endless_death_shadow_pcm_end[];

typedef struct {
    int vol_cur;
    int vol_tgt;
    int hold_frames;
} DeathVoiceMix;

static DeathVoiceMix s_death_mix[2];
static bool s_death_started = false;
static bool s_death_night = false;
static uint32_t s_death_rng = 0x9E3779B9u;

static uint32_t death_rand(void) {
    s_death_rng ^= s_death_rng << 13;
    s_death_rng ^= s_death_rng >> 17;
    s_death_rng ^= s_death_rng << 5;
    return s_death_rng;
}

static void death_play(int voice, const uint8_t *start, const uint8_t *end, int volume) {
    ASND_SetVoice(voice, VOICE_MONO_16BIT, (s32)DEATH_PCM_RATE, 0,
                  (void *)start, (s32)(end - start), volume, volume, NULL);
}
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
    {"slash",   0.42f, 1011u},
    {"craft",   0.54f, 1012u}
};

static AudioEngineState *s_active_state = NULL;

#if ENDLESS_NIGHTS_USE_ASND
static int s_next_sfx_voice = 0;
static int16_t s_music_ring[2][AUDIO_MUSIC_CHUNK_SAMPLES] __attribute__((aligned(32)));
static int s_music_bank = 0;
static uint32_t s_music_sample_cursor = 0;
static int16_t *s_sfx_pcm[AUDIO_SFX_COUNT] = {NULL};
static int16_t *s_sfx_rev_pcm[AUDIO_SFX_COUNT] = {NULL};
static size_t s_sfx_samples[AUDIO_SFX_COUNT] = {0};
static int16_t *s_ambient_pcm = NULL;
static size_t s_ambient_samples = 0;
static int16_t *s_voice_pcm = NULL;
static size_t s_voice_samples = 0;
static uint8_t s_remote_slice_encoded[256] __attribute__((aligned(32)));
static size_t s_remote_slice_len = 0;
#endif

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

#if ENDLESS_NIGHTS_USE_ASND
static int16_t sample_melody_cycle(uint32_t sample_index, uint32_t phrase_samples, uint32_t pause_samples) {
    const uint32_t cycle_samples = phrase_samples * 2u + pause_samples;
    if (cycle_samples == 0u) return 0;

    const uint32_t pos = sample_index % cycle_samples;
    if (pos >= phrase_samples * 2u) {
        return 0; /* 4-bar rest window */
    }

    const uint32_t phrase_pos = pos % phrase_samples;
    const double seconds_per_beat = 60.0 / (double)AUDIO_MELODY_BPM;
    uint32_t accum = 0u;
    const size_t event_count = sizeof(k_phrase_events) / sizeof(k_phrase_events[0]);

    for (size_t i = 0; i < event_count; ++i) {
        const uint32_t dur = (uint32_t)((double)k_phrase_events[i].beats * seconds_per_beat * (double)AUDIO_SAMPLE_RATE);
        if (dur == 0u) continue;
        if (phrase_pos < accum + dur) {
            const uint32_t note_sample = phrase_pos - accum;
            const float main_freq = k_phrase_events[i].freq_hz;
            const float shadow_freq = main_freq * powf(2.0f, -6.0f / 12.0f);
            const int16_t lead = audio_sample_karplus_strong(note_sample, main_freq, 153u + (uint32_t)i);

            const uint32_t shadow_offset = dur / 2u;
            int16_t shadow = 0;
            if (note_sample >= shadow_offset) {
                shadow = audio_sample_karplus_strong(note_sample - shadow_offset, shadow_freq, 553u + (uint32_t)i);
            }
            const float mixed = clamp_f(((float)lead / 32767.0f) + ((float)shadow / 32767.0f) * 0.25f, -1.0f, 1.0f);
            return (int16_t)(mixed * 32767.0f);
        }
        accum += dur;
    }
    return 0;
}

static void fill_music_chunk(int16_t *dst, uint32_t phrase_samples, uint32_t pause_samples) {
    for (uint32_t i = 0; i < AUDIO_MUSIC_CHUNK_SAMPLES; ++i) {
        dst[i] = sample_melody_cycle(s_music_sample_cursor + i, phrase_samples, pause_samples);
    }
    s_music_sample_cursor += AUDIO_MUSIC_CHUNK_SAMPLES;
}

static void music_voice_callback(s32 voice) {
    (void)voice;
    if (!s_active_state || !s_active_state->playing || !s_active_state->hardware_ready) return;
    int16_t *chunk = s_music_ring[s_music_bank];
    fill_music_chunk(chunk, s_active_state->phrase_samples, s_active_state->pause_samples);
    s_music_bank ^= 1;
    ASND_AddVoice(AUDIO_MUSIC_VOICE, (void *)chunk, (s32)(AUDIO_MUSIC_CHUNK_SAMPLES * sizeof(int16_t)));
}
#endif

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
    s_active_state = state;

#if ENDLESS_NIGHTS_USE_ASND
    ASND_Init();
    ASND_Pause(0);

    for (int i = 0; i < AUDIO_SFX_COUNT; ++i) {
        s_sfx_pcm[i] = (int16_t *)calloc(AUDIO_MAX_SFX_SAMPLES, sizeof(int16_t));
        if (s_sfx_pcm[i]) {
            s_sfx_samples[i] = audio_render_sfx_pcm((AudioSfxId)i, s_sfx_pcm[i], AUDIO_MAX_SFX_SAMPLES);
            if (s_sfx_samples[i] > 1u && (i == AUDIO_SFX_SLASH || i == AUDIO_SFX_KNOCK || i == AUDIO_SFX_CRAFT)) {
                s_sfx_rev_pcm[i] = (int16_t *)malloc(s_sfx_samples[i] * sizeof(int16_t));
                if (s_sfx_rev_pcm[i]) {
                    for (size_t k = 0; k < s_sfx_samples[i]; ++k) {
                        s_sfx_rev_pcm[i][k] = s_sfx_pcm[i][s_sfx_samples[i] - 1u - k];
                    }
                }
            }
        }
    }
    s_ambient_samples = AUDIO_SAMPLE_RATE * 2u;
    s_ambient_pcm = (int16_t *)calloc(s_ambient_samples, sizeof(int16_t));

    s_voice_pcm = (int16_t *)calloc(AUDIO_MAX_VOICE_SAMPLES, sizeof(int16_t));
    if (s_sfx_pcm[AUDIO_SFX_SLASH] && s_sfx_samples[AUDIO_SFX_SLASH] > 0u) {
        size_t copy_samples = s_sfx_samples[AUDIO_SFX_SLASH];
        if (copy_samples > sizeof(s_remote_slice_encoded) * 2u) {
            copy_samples = sizeof(s_remote_slice_encoded) * 2u;
        }
        s_remote_slice_len = (copy_samples + 1u) / 2u;
        for (size_t i = 0; i < s_remote_slice_len; ++i) {
            const uint8_t lo = (uint8_t)(((s_sfx_pcm[AUDIO_SFX_SLASH][i * 2u] >> 12) + 8) & 0x0F);
            const uint8_t hi = (i * 2u + 1u < copy_samples)
                ? (uint8_t)(((s_sfx_pcm[AUDIO_SFX_SLASH][i * 2u + 1u] >> 12) + 8) & 0x0F)
                : 0u;
            s_remote_slice_encoded[i] = (uint8_t)((hi << 4) | lo);
        }
    }
#if DEATH_TRACKS_ENABLED
    s_death_rng ^= (uint32_t)time(NULL) | 1u;
    s_death_started = false;
    s_death_night = false;
#else
    s_music_sample_cursor = 0u;
    s_music_bank = 0;
    fill_music_chunk(s_music_ring[0], state->phrase_samples, state->pause_samples);
    fill_music_chunk(s_music_ring[1], state->phrase_samples, state->pause_samples);

    ASND_SetVoice(AUDIO_MUSIC_VOICE, VOICE_MONO_16BIT, (s32)AUDIO_SAMPLE_RATE, 0,
                  (void *)s_music_ring[0], (s32)(AUDIO_MUSIC_CHUNK_SAMPLES * sizeof(int16_t)),
                  160, 160, music_voice_callback);
    ASND_AddVoice(AUDIO_MUSIC_VOICE, (void *)s_music_ring[1],
                  (s32)(AUDIO_MUSIC_CHUNK_SAMPLES * sizeof(int16_t)));
#endif
    state->hardware_ready = true;
#endif
}

void audio_shutdown(AudioEngineState *state) {
#if ENDLESS_NIGHTS_USE_ASND
    if (state && state->hardware_ready) {
        ASND_StopVoice(AUDIO_MUSIC_VOICE);
#if DEATH_TRACKS_ENABLED
        ASND_StopVoice(DEATH_SHADOW_VOICE);
#endif
        for (int i = 0; i < AUDIO_SFX_VOICE_SLOTS; ++i) {
            ASND_StopVoice(AUDIO_SFX_VOICE_BASE + i);
        }
        ASND_Pause(1);
    }
    for (int i = 0; i < AUDIO_SFX_COUNT; ++i) {
        free(s_sfx_pcm[i]);
        s_sfx_pcm[i] = NULL;
        free(s_sfx_rev_pcm[i]);
        s_sfx_rev_pcm[i] = NULL;
        s_sfx_samples[i] = 0u;
    }
    free(s_ambient_pcm);
    s_ambient_pcm = NULL;
    s_ambient_samples = 0u;
    free(s_voice_pcm);
    s_voice_pcm = NULL;
    s_voice_samples = 0u;
#endif
    if (state) state->hardware_ready = false;
    if (s_active_state == state) s_active_state = NULL;
}

void audio_update_music(AudioEngineState *state, bool night) {
#if ENDLESS_NIGHTS_USE_ASND && DEATH_TRACKS_ENABLED
    if (!state || !state->hardware_ready) return;

    if (!s_death_started) {
        s_death_mix[0] = (DeathVoiceMix){ DEATH_DAY_VOLUME, DEATH_DAY_VOLUME, 0 };
        death_play(DEATH_PRIMARY_VOICE, endless_death_primary_pcm,
                   endless_death_primary_pcm_end, DEATH_DAY_VOLUME);
        s_death_started = true;
    }

    if (night && !s_death_night) {
        /* Dusk into night: restart both tracks together so they line up. */
        s_death_mix[0] = (DeathVoiceMix){ DEATH_NIGHT_VOL_MAX, DEATH_NIGHT_VOL_MAX, 0 };
        s_death_mix[1] = (DeathVoiceMix){ 0, DEATH_NIGHT_VOL_MIN, 0 };
        death_play(DEATH_PRIMARY_VOICE, endless_death_primary_pcm,
                   endless_death_primary_pcm_end, DEATH_NIGHT_VOL_MAX);
        death_play(DEATH_SHADOW_VOICE, endless_death_shadow_pcm,
                   endless_death_shadow_pcm_end, 0);
    } else if (!night && s_death_night) {
        ASND_StopVoice(DEATH_SHADOW_VOICE);
        ASND_ChangeVolumeVoice(DEATH_PRIMARY_VOICE, DEATH_DAY_VOLUME, DEATH_DAY_VOLUME);
        s_death_mix[0] = (DeathVoiceMix){ DEATH_DAY_VOLUME, DEATH_DAY_VOLUME, 0 };
    }
    s_death_night = night;

    /* Loop: restart a track when its voice has finished. */
    if (ASND_StatusVoice(DEATH_PRIMARY_VOICE) == SND_UNUSED) {
        death_play(DEATH_PRIMARY_VOICE, endless_death_primary_pcm,
                   endless_death_primary_pcm_end, night ? s_death_mix[0].vol_cur : DEATH_DAY_VOLUME);
    }
    if (night && ASND_StatusVoice(DEATH_SHADOW_VOICE) == SND_UNUSED) {
        death_play(DEATH_SHADOW_VOICE, endless_death_shadow_pcm,
                   endless_death_shadow_pcm_end, s_death_mix[1].vol_cur);
    }

    if (!night) return;

    /* Night: each track gets its own random volume wander, so they drift apart. */
    for (int v = 0; v < 2; ++v) {
        DeathVoiceMix *m = &s_death_mix[v];
        const int voice = (v == 0) ? DEATH_PRIMARY_VOICE : DEATH_SHADOW_VOICE;
        if (m->hold_frames <= 0) {
            const uint32_t span = (uint32_t)(DEATH_NIGHT_VOL_MAX - DEATH_NIGHT_VOL_MIN + 1);
            m->vol_tgt = DEATH_NIGHT_VOL_MIN + (int)(death_rand() % span);
            m->hold_frames = 60 + (int)(death_rand() % 240u);
        }
        --m->hold_frames;
        if (m->vol_cur < m->vol_tgt) {
            m->vol_cur += DEATH_NIGHT_RAMP_STEP;
            if (m->vol_cur > m->vol_tgt) m->vol_cur = m->vol_tgt;
        } else if (m->vol_cur > m->vol_tgt) {
            m->vol_cur -= DEATH_NIGHT_RAMP_STEP;
            if (m->vol_cur < m->vol_tgt) m->vol_cur = m->vol_tgt;
        }
        ASND_ChangeVolumeVoice(voice, m->vol_cur, m->vol_cur);
    }
#else
    (void)state;
    (void)night;
#endif
}

void audio_set_playing(AudioEngineState *state, bool playing) {
    if (!state) return;
    state->playing = playing;
#if ENDLESS_NIGHTS_USE_ASND
    if (state->hardware_ready) {
        ASND_Pause(playing ? 0 : 1);
    }
#endif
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

void audio_trigger_remote_slice_sfx(int chan, uint32_t seed) {
    (void)seed;
#if !AUDIO_SFX_ENABLED
    (void)chan;
    return;
#endif
#if ENDLESS_NIGHTS_USE_ASND
    // Wii Remote speaker output is disabled: this toolchain's wiiuse headers do
    // not declare WPAD_SetSpeaker. Main audio plays through the TV via ASND.
    (void)chan;
#else
    (void)chan;
#endif
}

void audio_trigger_sfx_varied(AudioEngineState *state, AudioSfxId sfx, uint32_t seed, bool allow_reverse) {
#if !AUDIO_SFX_ENABLED
    (void)state; (void)sfx; (void)seed; (void)allow_reverse;
    return;
#endif
    if (!state || sfx < 0 || sfx >= AUDIO_SFX_COUNT) return;
    state->active_sfx_mask |= (1u << (uint32_t)sfx);
    state->sfx_trigger_count[sfx] += 1u;

#if ENDLESS_NIGHTS_USE_ASND
    if (state->hardware_ready && s_sfx_pcm[sfx] && s_sfx_samples[sfx] > 0u) {
        uint32_t rng = seed ? seed : (0x9E3779B9u ^ state->frame);
        const float jitter = (float)(lcg_next(&rng) & 0xFFFFu) / 65535.0f;
        const float vol_scale = 0.20f + 0.80f * jitter; /* up to 80% differential */
        /* Slash is quieter than the other effects. */
        const float sfx_gain = (sfx == AUDIO_SFX_SLASH) ? 0.55f : 1.0f;
        const int vol = (int)(220.0f * vol_scale * sfx_gain);
        const bool use_rev = allow_reverse
            && (sfx == AUDIO_SFX_SLASH || sfx == AUDIO_SFX_KNOCK || sfx == AUDIO_SFX_CRAFT)
            && s_sfx_rev_pcm[sfx]
            && ((lcg_next(&rng) % 5u) == 0u);
        const int16_t *buf = use_rev ? s_sfx_rev_pcm[sfx] : s_sfx_pcm[sfx];
        const int voice = AUDIO_SFX_VOICE_BASE + (s_next_sfx_voice % AUDIO_SFX_VOICE_SLOTS);
        s_next_sfx_voice = (s_next_sfx_voice + 1) % AUDIO_SFX_VOICE_SLOTS;
        ASND_SetVoice(voice, VOICE_MONO_16BIT, (s32)AUDIO_SAMPLE_RATE, 0,
                      (void *)buf, (s32)(s_sfx_samples[sfx] * sizeof(int16_t)),
                      vol, vol, NULL);
    }
#else
    (void)seed;
    (void)allow_reverse;
#endif
}

void audio_set_ambient(AudioEngineState *state, WeatherState weather, float fire_fuel, float player_fire_dist) {
    if (!state) return;
#if !AUDIO_AMBIENT_ENABLED
    (void)weather; (void)fire_fuel; (void)player_fire_dist;
    return;
#endif
#if ENDLESS_NIGHTS_USE_ASND
    if (!state->hardware_ready || !s_ambient_pcm || s_ambient_samples == 0u) return;
    const float prox = clamp_f(1.0f - (player_fire_dist / 220.0f), 0.0f, 1.0f);
    const float fire_gain = (fire_fuel > 0.0f) ? (0.14f * prox) : 0.0f;
    const float wx_gain = (weather == WEATHER_CLEAR) ? 0.0f : (weather == WEATHER_SNOW ? 0.07f : 0.16f);
    if (fire_gain <= 0.005f && wx_gain <= 0.005f) return;

    /* Rebuild the 2-second bed only when its level changes or it is stale. */
    static uint32_t s_ambient_built_at = 0u;
    static float s_ambient_fire_built = -1.0f;
    static float s_ambient_wx_built = -1.0f;
    const bool level_changed = fabsf(fire_gain - s_ambient_fire_built) > 0.02f
                            || fabsf(wx_gain - s_ambient_wx_built) > 0.02f;
    const bool stale = (state->frame - s_ambient_built_at) >= AUDIO_AMBIENT_REBUILD_SAMPLES;
    if (!level_changed && !stale) return;
    s_ambient_built_at = state->frame;
    s_ambient_fire_built = fire_gain;
    s_ambient_wx_built = wx_gain;

    uint32_t rng = 0x517CC1B7u ^ (uint32_t)weather;
    float lp = 0.0f;
    for (size_t i = 0; i < s_ambient_samples; ++i) {
        const float t = (float)i / (float)AUDIO_SAMPLE_RATE;
        const float n = lcg_unit(&rng);
        lp = lp * 0.88f + n * 0.12f;
        const float pop = (fabsf(n) > 0.94f) ? (n * 0.45f) : 0.0f;
        const float fire_s = (lp * 0.55f + pop) * fire_gain;

        float wx_s = 0.0f;
        if (weather == WEATHER_RAIN) {
            const float tick = (fabsf(n) > 0.82f) ? (n - lp) * 0.45f : 0.0f;
            wx_s = (lp * 0.25f + tick) * wx_gain;
        } else if (weather == WEATHER_HEAVY_WIND) {
            const float gust = 0.5f + 0.5f * sinf(2.0f * (float)M_PI * 0.35f * t);
            wx_s = lp * (0.5f + 0.5f * gust) * wx_gain;
        } else if (weather == WEATHER_SNOW) {
            wx_s = lp * 0.25f * wx_gain;
        }
        s_ambient_pcm[i] = (int16_t)(clamp_f(fire_s + wx_s, -1.0f, 1.0f) * 32767.0f);
    }
    const int voice = AUDIO_SFX_VOICE_BASE + AUDIO_SFX_VOICE_SLOTS - 1;
    if (ASND_StatusVoice(voice) == SND_UNUSED) {
        ASND_SetVoice(voice, VOICE_MONO_16BIT, (s32)AUDIO_SAMPLE_RATE, 0,
                      (void *)s_ambient_pcm, (s32)(s_ambient_samples * sizeof(int16_t)),
                      120, 120, NULL);
    }
#else
    (void)weather;
    (void)fire_fuel;
    (void)player_fire_dist;
#endif
}

void audio_trigger_sfx(AudioEngineState *state, AudioSfxId sfx) {
    audio_trigger_sfx_varied(state, sfx, state ? (state->frame * 2654435761u + (uint32_t)sfx) : 1u, false);
}

void audio_trigger_voice_cue(AudioEngineState *state, const char *cue_text) {
#if !AUDIO_SFX_ENABLED
    (void)state; (void)cue_text;
    return;
#endif
    if (!state || !cue_text || cue_text[0] == '\0') return;
    state->voice_utterance_count += 1u;

#if ENDLESS_NIGHTS_USE_ASND
    if (state->hardware_ready && s_voice_pcm) {
        s_voice_samples = audio_render_voice_pcm(cue_text, s_voice_pcm, AUDIO_MAX_VOICE_SAMPLES);
        if (s_voice_samples > 0u) {
            const int voice = AUDIO_SFX_VOICE_BASE + (s_next_sfx_voice % AUDIO_SFX_VOICE_SLOTS);
            s_next_sfx_voice = (s_next_sfx_voice + 1) % AUDIO_SFX_VOICE_SLOTS;
            ASND_SetVoice(voice, VOICE_MONO_16BIT, (s32)AUDIO_SAMPLE_RATE, 0,
                          (void *)s_voice_pcm, (s32)(s_voice_samples * sizeof(int16_t)),
                          200, 200, NULL);
        }
    }
#endif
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
            case AUDIO_SFX_CRAFT: {
                const float hit_t = fmodf(t, 0.17f);
                const int ding_idx = (int)(t / 0.17f);
                const float freq = (ding_idx == 0) ? 1860.0f : ((ding_idx == 1) ? 2140.0f : 2420.0f);
                sample = (t < 0.51f) ? sinf(2.0f * (float)M_PI * freq * hit_t) * expf(-28.0f * hit_t) * 0.55f : 0.0f;
                break;
            }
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
