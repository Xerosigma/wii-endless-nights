#ifndef ENDLESS_NIGHTS_AUDIO_H
#define ENDLESS_NIGHTS_AUDIO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define AUDIO_SAMPLE_RATE 32000u
#define AUDIO_MELODY_BPM 153.0f
#define AUDIO_PHRASE_MEASURES 7
#define AUDIO_PAUSE_MEASURES 4
#define AUDIO_SFX_COUNT 12

typedef enum {
    AUDIO_SFX_SNARL = 0,
    AUDIO_SFX_HOWL,
    AUDIO_SFX_ROOSTER,
    AUDIO_SFX_CRICKET,
    AUDIO_SFX_CICADA,
    AUDIO_SFX_BIRD1,
    AUDIO_SFX_BIRD2,
    AUDIO_SFX_BIRD3,
    AUDIO_SFX_DOOR,
    AUDIO_SFX_KNOCK,
    AUDIO_SFX_SLASH,
    AUDIO_SFX_CRAFT
} AudioSfxId;

typedef enum {
    WEATHER_CLEAR = 0,
    WEATHER_RAIN,
    WEATHER_SNOW,
    WEATHER_HEAVY_WIND
} WeatherState;

typedef struct {
    const char *name;
    float duration_seconds;
    uint32_t seed;
} AudioSfxSpec;

typedef struct {
    bool playing;
    bool hardware_ready;
    uint32_t frame;
    uint32_t phrase_index;
    uint32_t phrase_samples;
    uint32_t pause_samples;
    uint32_t cycle_samples;
    uint32_t active_sfx_mask;
    uint32_t sfx_trigger_count[AUDIO_SFX_COUNT];
    uint32_t voice_utterance_count;
} AudioEngineState;

void audio_init(AudioEngineState *state);
void audio_shutdown(AudioEngineState *state);
void audio_set_playing(AudioEngineState *state, bool playing);
void audio_tick(AudioEngineState *state, uint32_t frames);
void audio_trigger_sfx(AudioEngineState *state, AudioSfxId sfx);
void audio_trigger_sfx_varied(AudioEngineState *state, AudioSfxId sfx, uint32_t seed, bool allow_reverse);
void audio_set_ambient(AudioEngineState *state, WeatherState weather, float fire_fuel, float player_fire_dist);
void audio_update_music(AudioEngineState *state, bool night);
void audio_trigger_remote_slice_sfx(int chan, uint32_t seed);
void audio_trigger_voice_cue(AudioEngineState *state, const char *cue_text);
int16_t audio_sample_karplus_strong(uint32_t sample_index, float freq_hz, uint32_t seed);
size_t audio_render_sfx_pcm(AudioSfxId sfx, int16_t *dst, size_t max_samples);
size_t audio_render_voice_pcm(const char *text, int16_t *dst, size_t max_samples);
const AudioSfxSpec *audio_sfx_spec(AudioSfxId sfx);

#endif
