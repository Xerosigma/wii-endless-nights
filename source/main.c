#include <grrlib.h>

#include <math.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <ogc/lwp_watchdog.h>
#include <time.h>
#include <wiiuse/wpad.h>
#include "audio.h"

#ifndef SMOKE_TEST
#define SMOKE_TEST 0
#endif

#define SCREEN_W 640.0f
#define SCREEN_H 480.0f
#define GROUND_TOP 220.0f
#define CHUNK_SIZE 512.0f
#define CHUNK_RADIUS 2

#define FIRE_X 320.0f
#define FIRE_Y 305.0f
#define FIRE_SAFE_RADIUS 90.0f
#define FIRE_STOP_RADIUS 95.0f
#define TORCH_SAFE_RADIUS 48.0f
#define TORCH_STOP_RADIUS 52.0f
#define TORCH_MAX_FUEL 90.0f

#define CAMERA_YAW_STEP_RAD (45.0f * 0.0174532925f)
#define CAMERA_YAW_SMOOTH_RATE 10.0f
#define PI_F 3.14159265f
#define TWO_PI_F 6.28318530f

#define MAX_PLAYERS 4
#define MAX_STAT_CAP 90.0f
#define INV_SLOT_COUNT 4
#define CAMERA_SPLIT_DIST_PX 500.0f
#define IR_MOVE_DEADZONE_PX 24.0f
#define CAMERA_REJOIN_DIST_PX 400.0f

#define EVENT_LOG_MAX 5
#define EVENT_LOG_TTL_FRAMES 240
#define DAY_CYCLE_RATE_MULTIPLIER 1.0f

typedef struct {
    char text[64];
    uint32_t color;
    int ttl;
    bool active;
} EventLogEntry;

static EventLogEntry g_event_log[EVENT_LOG_MAX];

static void push_event_log(uint32_t color, const char *text) {
    for (int i = EVENT_LOG_MAX - 1; i > 0; --i) {
        g_event_log[i] = g_event_log[i - 1];
    }
    snprintf(g_event_log[0].text, sizeof(g_event_log[0].text), "%s", text);
    g_event_log[0].color = color;
    g_event_log[0].ttl = EVENT_LOG_TTL_FRAMES;
    g_event_log[0].active = true;
}

static void __attribute__((unused)) tick_event_log(void) {
    for (int i = 0; i < EVENT_LOG_MAX; ++i) {
        if (!g_event_log[i].active) continue;
        if (--g_event_log[i].ttl <= 0) {
            g_event_log[i].active = false;
        }
    }
}

static void draw_text(const char *text, float x, float y, float scale, unsigned int color);

static void draw_event_log(float x, float y) {
    int visible = 0;
    for (int i = 0; i < EVENT_LOG_MAX; ++i) {
        if (g_event_log[i].active) ++visible;
    }
    if (visible == 0) return;

    const float box_w = 200.0f;
    const float line_h = 10.0f;
    const float box_h = (float)visible * line_h + 4.0f;
    GRRLIB_Rectangle(x, y, box_w, box_h, 0x0E141CA8, true);

    float row_y = y + 2.0f;
    for (int i = 0; i < EVENT_LOG_MAX; ++i) {
        if (!g_event_log[i].active) continue;
        draw_text(g_event_log[i].text, x + 4.0f, row_y + 1.0f, 1.0f, g_event_log[i].color);
        row_y += line_h;
    }
}

static const char *player_name(int idx) {
    switch (idx) {
        case 0: return "Player one";
        case 1: return "Player two";
        case 2: return "Player three";
        case 3: return "Player four";
        default: return "Player";
    }
}
#define RECONNECT_GRACE_FRAMES 600
#define SWING_ACCEL_THRESHOLD_SQ 5.2f
#define WPAD_POWER_BUTTON 1

static volatile bool g_power_exit_requested = false;

static void console_power_callback(void) {
    g_power_exit_requested = true;
}

static void wpad_power_callback(s32 chan) {
    (void)chan;
    g_power_exit_requested = true;
}
#define SWING_COOLDOWN_FRAMES 18
#define GYRO_SMOOTH_DEADZONE_RAD_S 0.14f
#define GYRO_TARGET_GAIN_PX 42.0f

#define GRAVITY_Z 28.0f
#define JUMP_VELOCITY_Z 7.5f
#define MAX_AUTO_JUMP_DELTA_Z 0.65f
#define STEP_TOLERANCE_Z 0.16f

static float camera_game_x = 320.0f;
static float camera_game_y = 350.0f;
static int player_camera_yaw_step[MAX_PLAYERS] = {1, 1, 1, 1};
static float player_camera_target_yaw_rad[MAX_PLAYERS] = {
    CAMERA_YAW_STEP_RAD, CAMERA_YAW_STEP_RAD, CAMERA_YAW_STEP_RAD, CAMERA_YAW_STEP_RAD
};
static float player_camera_yaw_rad[MAX_PLAYERS] = {
    CAMERA_YAW_STEP_RAD, CAMERA_YAW_STEP_RAD, CAMERA_YAW_STEP_RAD, CAMERA_YAW_STEP_RAD
};
static float camera_yaw_rad = CAMERA_YAW_STEP_RAD;

static float wrap_angle_rad(float angle) {
    while (angle > PI_F) angle -= TWO_PI_F;
    while (angle < -PI_F) angle += TWO_PI_F;
    return angle;
}

typedef struct {
    float x;
    float y;
    float z;
    float vz;
    float half_height;
    bool grounded;
    bool active;
    float home_x;
    float home_y;
    float vx;
    float vy;
    float patrol_angle;
    int flee_timer;
    int stuck_frames;
    int target_player;
    int hp;
} Entity;

typedef struct {
    float health;
    float stamina;
    float fire_fuel;
    int wood;
    int meat;
    int scrap;
    int bag_bonus;
    int selected; // 0 = wood, 1 = meat, 2 = axe, 3 = bag
    bool torch_lit;
    float torch_fuel;
    bool has_spear;
    int spear_durability;
    bool has_compass;
    bool aiming_throw;
    int throw_charge_frames;
} Survival;

static void draw_hotbar_slot_badge(const Survival *survival, int slot_index, float x, float y);

typedef struct {
    float ax;
    float ay;
    float bx;
    float by;
    float radius;
    float z_min;
    float z_max;
} CapsuleCollider;

typedef struct {
    float x;
    float y;
    float radius;
    float z_min;
    float z_max;
} CircleCollider;

typedef struct {
    float min_x;
    float min_y;
    float max_x;
    float max_y;
    float z_min;
    float z_max;
} AabbCollider;

typedef struct {
    float x;
    float y;
    float z;
    int type; // 0 = wood, 1 = meat, 2 = metal scrap, 3 = thrown spear
    int durability;
    bool active;
} DroppedItem;

static int roll_die(int sides, uint32_t seed);
static uint32_t chunk_hash(int chunk_x, int chunk_y, uint32_t salt);

typedef struct {
    int cx;
    int cy;
    unsigned char tree_mask;
    unsigned char tree_hp[3];
    unsigned char rabbit_hp;
    unsigned char wolf_hp;
    unsigned char fish_mask;
    unsigned char scrap_mask;
    bool rabbit_dead;
    bool wolf_dead;
    bool used;
} ChunkOverride;

#define CHUNK_OVERRIDE_CAPACITY 64
static ChunkOverride chunk_overrides[CHUNK_OVERRIDE_CAPACITY];
static int chunk_override_cursor = 0;

static ChunkOverride *find_chunk_override(int cx, int cy, bool create) {
    for (int i = 0; i < CHUNK_OVERRIDE_CAPACITY; ++i) {
        if (chunk_overrides[i].used && chunk_overrides[i].cx == cx && chunk_overrides[i].cy == cy) {
            return &chunk_overrides[i];
        }
    }
    if (!create) return NULL;
    ChunkOverride *entry = &chunk_overrides[chunk_override_cursor];
    chunk_override_cursor = (chunk_override_cursor + 1) % CHUNK_OVERRIDE_CAPACITY;
    *entry = (ChunkOverride){
        cx, cy, 0u,
        {
            (unsigned char)roll_die(6, chunk_hash(cx, cy, 501u)),
            (unsigned char)roll_die(6, chunk_hash(cx, cy, 502u)),
            (unsigned char)roll_die(6, chunk_hash(cx, cy, 503u))
        },
        (unsigned char)roll_die(3, chunk_hash(cx, cy, 504u)),
        (unsigned char)roll_die(6, chunk_hash(cx, cy, 505u)),
        0u, 0u,
        false, false, true
    };
    return entry;
}

typedef struct {
    int chan;
    bool active;
    bool reconnecting;
    int reconnect_frames;
    bool wpad_configured;
    float x;
    float y;
    float z;
    float vz;
    float half_height;
    bool grounded;
    float target_x;
    float target_y;
    float facing_x;
    float facing_y;
    float pointer_x;
    float pointer_y;
    bool pointer_valid;
    int swing_cooldown;
    bool motion_plus_active;
    float gyro_yaw_offset_px;
    float gyro_pitch_offset_px;
    unsigned int color;
    Survival survival;
} PlayerSlot;

typedef struct {
    int active_count;
    bool split_active;
    float split_blend;
    int primary_idx;
    int secondary_idx;
    int left_owner;
    int right_owner;
    float divider_x;
    float mid_x;
    float mid_y;
    float separation_px;
} MultiplayerCameraState;

typedef struct {
    float worst_frame_ms;
    unsigned int over_16ms_frames;
    unsigned int over_33ms_frames;
    int drawn_chunks;
    int drawn_prims;
    int drawn_draws;
    bool split_2x2_enabled;
    unsigned int ir_valid_mask;
    unsigned int mp_active_mask;
} TelemetryState;

typedef struct {
    float intensity;
    float radius;
    float flicker_target;
    float flame_scale;
    float ring_alpha;
    int tier; // 0 = out, 1 = low (1..50), 2 = high (>50)
} FireAnimState;

static const unsigned char *glyph_rows(char c) {
    static const unsigned char glyphs[][7] = {
        {14,17,17,31,17,17,17}, {30,17,17,30,17,17,30},
        {14,17,16,16,16,17,14}, {30,17,17,17,17,17,30},
        {31,16,16,30,16,16,31}, {31,16,16,30,16,16,16},
        {14,17,16,23,17,17,14}, {17,17,17,31,17,17,17},
        {31,4,4,4,4,4,31}, {1,1,1,1,17,17,14},
        {17,18,20,24,20,18,17}, {16,16,16,16,16,16,31},
        {17,27,21,21,17,17,17}, {17,25,21,19,17,17,17},
        {14,17,17,17,17,17,14}, {30,17,17,30,16,16,16},
        {14,17,17,17,21,18,13}, {30,17,17,30,20,18,17},
        {15,16,16,14,1,1,30}, {31,4,4,4,4,4,4},
        {17,17,17,17,17,17,14}, {17,17,17,17,17,10,4},
        {17,17,17,21,21,21,10}, {17,17,10,4,10,17,17},
        {17,17,10,4,4,4,4}, {31,1,2,4,8,16,31},
        {14,17,19,21,25,17,14}, {4,12,4,4,4,4,14},
        {14,17,1,2,4,8,31}, {30,1,1,14,1,1,30},
        {2,6,10,18,31,2,2}, {31,16,16,30,1,1,30},
        {14,16,16,30,17,17,14}, {31,1,2,4,8,8,8},
        {14,17,17,14,17,17,14}, {14,17,17,15,1,1,14}
    };
    static const unsigned char blank[7] = {0,0,0,0,0,0,0};

    if (c >= 'A' && c <= 'Z') return glyphs[c - 'A'];
    if (c >= '0' && c <= '9') return glyphs[26 + c - '0'];
    return blank;
}

static void draw_text(const char *text, float x, float y, float scale, unsigned int color) {
    for (size_t i = 0; text[i] != '\0'; ++i) {
        char c = text[i];
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        const unsigned char *rows = glyph_rows(c);
        for (int row = 0; row < 7; ++row) {
            for (int col = 0; col < 5; ++col) {
                if (rows[row] & (1u << (4 - col))) {
                    GRRLIB_Rectangle(x + ((float)i * 6.0f + (float)col) * scale,
                                     y + (float)row * scale, scale, scale, color, true);
                }
            }
        }
    }
}

static int roll_die(int sides, uint32_t seed) {
    seed ^= seed >> 13;
    seed *= 0x85ebca6bu;
    seed ^= seed >> 16;
    return (int)(seed % (uint32_t)sides) + 1;
}

static float roll_range_f(float min_val, float max_val, uint32_t seed) {
    seed ^= seed >> 13;
    seed *= 0x85ebca6bu;
    seed ^= seed >> 16;
    const float unit = (float)(seed & 0xffffu) / 65535.0f;
    return min_val + (max_val - min_val) * unit;
}

static float distance_between(float ax, float ay, float bx, float by) {
    const float dx = bx - ax;
    const float dy = by - ay;
    return sqrtf(dx * dx + dy * dy);
}

static float clampf(float value, float minimum, float maximum) {
    if (value < minimum) return minimum;
    if (value > maximum) return maximum;
    return value;
}

static float lerpf(float a, float b, float t) {
    return a + (b - a) * clampf(t, 0.0f, 1.0f);
}

static float smoothstep01(float edge0, float edge1, float x) {
    if (edge1 <= edge0) return x >= edge1 ? 1.0f : 0.0f;
    float t = clampf((x - edge0) / (edge1 - edge0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

static uint32_t chunk_hash(int chunk_x, int chunk_y, uint32_t salt) {
    uint32_t value = (uint32_t)chunk_x * 0x8da6b343u;
    value ^= (uint32_t)chunk_y * 0xd8163841u;
    value ^= salt * 0xcb1ab31fu;
    value ^= value >> 13;
    value *= 0x85ebca6bu;
    return value ^ (value >> 16);
}

static float hash_unit(int chunk_x, int chunk_y, uint32_t salt) {
    return (float)(chunk_hash(chunk_x, chunk_y, salt) & 0xffffu) / 65535.0f;
}

static float chunk_base_z(int cx, int cy) {
    if (cx == 1 && cy == 1) return 0.0f;
    const int step = (int)(chunk_hash(cx, cy, 77u) % 3u) - 1;
    return (float)step * 0.14f;
}

typedef struct {
    bool has_pool;
    float a_cx, a_cy, a_half;
    float b_cx, b_cy, b_half;
    float basin_depth;
    int fish_count;
    float fish_x[6];
    float fish_y[6];
    float fish_angle[6];
} ChunkPoolSpec;

static ChunkPoolSpec make_chunk_pool(int cx, int cy) {
    ChunkPoolSpec spec = {0};
    if (cx == 1 && cy == 1) return spec;
    if ((chunk_hash(cx, cy, 91u) % 2u) != 0u) return spec;

    const float ox = (float)cx * CHUNK_SIZE;
    const float oy = (float)cy * CHUNK_SIZE;
    spec.has_pool = true;
    spec.a_cx = ox + 84.0f + hash_unit(cx, cy, 92u) * (CHUNK_SIZE - 168.0f);
    spec.a_cy = oy + 84.0f + hash_unit(cx, cy, 93u) * (CHUNK_SIZE - 168.0f);
    spec.a_half = 54.0f + hash_unit(cx, cy, 94u) * 28.0f;

    spec.b_cx = spec.a_cx + (hash_unit(cx, cy, 95u) * 2.0f - 1.0f) * (spec.a_half * 0.85f);
    spec.b_cy = spec.a_cy + (hash_unit(cx, cy, 96u) * 2.0f - 1.0f) * (spec.a_half * 0.85f);
    spec.b_half = 46.0f + hash_unit(cx, cy, 97u) * 26.0f;
    spec.basin_depth = 0.28f;

    spec.fish_count = 1 + (int)(chunk_hash(cx, cy, 98u) % 6u);
    for (int i = 0; i < spec.fish_count; ++i) {
        const bool use_b = (i & 1) && (chunk_hash(cx, cy, 120u + (uint32_t)i) & 1u);
        const float pcx = use_b ? spec.b_cx : spec.a_cx;
        const float pcy = use_b ? spec.b_cy : spec.a_cy;
        const float ph = (use_b ? spec.b_half : spec.a_half) * 0.55f;
        spec.fish_x[i] = pcx + (hash_unit(cx, cy, 200u + (uint32_t)i * 2u) * 2.0f - 1.0f) * ph;
        spec.fish_y[i] = pcy + (hash_unit(cx, cy, 201u + (uint32_t)i * 2u) * 2.0f - 1.0f) * ph;
        spec.fish_angle[i] = hash_unit(cx, cy, 250u + (uint32_t)i) * TWO_PI_F;
    }
    return spec;
}

static bool point_in_pool(const ChunkPoolSpec *pool, float x, float y) {
    if (!pool->has_pool) return false;
    const bool in_a = fabsf(x - pool->a_cx) <= pool->a_half && fabsf(y - pool->a_cy) <= pool->a_half;
    const bool in_b = fabsf(x - pool->b_cx) <= pool->b_half && fabsf(y - pool->b_cy) <= pool->b_half;
    return in_a || in_b;
}

static bool point_clear_of_pools(float x, float y) {
    const int cx = (int)floorf(x / CHUNK_SIZE);
    const int cy = (int)floorf(y / CHUNK_SIZE);
    for (int oy = cy - 1; oy <= cy + 1; ++oy) {
        for (int ox = cx - 1; ox <= cx + 1; ++ox) {
            ChunkPoolSpec pool = make_chunk_pool(ox, oy);
            if (!pool.has_pool) continue;
            const float pad_a = pool.a_half + 18.0f;
            const float pad_b = pool.b_half + 18.0f;
            if ((fabsf(x - pool.a_cx) <= pad_a && fabsf(y - pool.a_cy) <= pad_a)
                || (fabsf(x - pool.b_cx) <= pad_b && fabsf(y - pool.b_cy) <= pad_b)) {
                return false;
            }
        }
    }
    return true;
}

static float terrain_surface_z_at(float x, float y) {
    const int cx = (int)floorf(x / CHUNK_SIZE);
    const int cy = (int)floorf(y / CHUNK_SIZE);
    float z = chunk_base_z(cx, cy);
    ChunkPoolSpec pool = make_chunk_pool(cx, cy);
    if (point_in_pool(&pool, x, y)) z -= pool.basin_depth;
    return z;
}

static unsigned int modulate_color_with_fog(unsigned int color, unsigned int fog_color, float t) {
    t = clampf(t, 0.0f, 1.0f);
    const float r = ((color >> 24) & 255) * (1.0f - t) + ((fog_color >> 24) & 255) * t;
    const float g = ((color >> 16) & 255) * (1.0f - t) + ((fog_color >> 16) & 255) * t;
    const float b = ((color >> 8) & 255) * (1.0f - t) + ((fog_color >> 8) & 255) * t;
    const unsigned char a = (unsigned char)(color & 255);
    return ((unsigned int)clampf(r, 0.0f, 255.0f) << 24)
         | ((unsigned int)clampf(g, 0.0f, 255.0f) << 16)
         | ((unsigned int)clampf(b, 0.0f, 255.0f) << 8)
         | (unsigned int)a;
}

static unsigned int blend_ambient_with_camp_tint(unsigned int base_ambient,
                                                 float fire_fuel,
                                                 bool any_torch_lit,
                                                 const FireAnimState *fire) {
    float warmth = 0.0f;
    if (fire_fuel > 0.0f) {
        warmth = clampf(0.20f + 0.24f * fire->intensity, 0.15f, 0.48f);
    } else if (any_torch_lit) {
        warmth = 0.12f;
    }
    const unsigned int warm_tint = 0xB87648FF;
    return modulate_color_with_fog(base_ambient, warm_tint, warmth);
}

static void apply_time_of_day_gx_fog(int phase, unsigned int fog_color) {
    static const f32 fog_start[4] = { 16.0f, 24.0f, 14.0f, 9.5f };
    static const f32 fog_end[4]   = { 44.0f, 62.0f, 38.0f, 26.0f };
    GXColor gx_fog = {
        (u8)((fog_color >> 24) & 255),
        (u8)((fog_color >> 16) & 255),
        (u8)((fog_color >> 8) & 255),
        255
    };
    GX_SetFog(GX_FOG_LIN, fog_start[phase], fog_end[phase], 0.1f, 100.0f, gx_fog);
}

static void update_fire_animation(FireAnimState *fire, float fuel, int phase,
                                 unsigned int frame, float dt) {
    const float fuel_ratio = clampf(fuel / MAX_STAT_CAP, 0.0f, 1.0f);
    if (fuel <= 0.0f) {
        fire->tier = 0;
        fire->flicker_target = 0.0f;
        fire->intensity = lerpf(fire->intensity, 0.0f, 1.0f - expf(-10.0f * dt));
        fire->radius = lerpf(fire->radius, 0.0f, 1.0f - expf(-8.0f * dt));
        fire->flame_scale = lerpf(fire->flame_scale, 0.0f, 1.0f - expf(-12.0f * dt));
        fire->ring_alpha = lerpf(fire->ring_alpha, 0.0f, 1.0f - expf(-8.0f * dt));
        return;
    }

    fire->tier = (fuel > 50.0f) ? 2 : 1;

    if ((frame % 5u) == 0u) {
        const float wave = 0.5f + 0.5f * sinf((float)frame * 0.23f);
        const float jitter = roll_range_f(-0.18f, 0.22f, frame ^ 0x4F1BBCDCu);
        const float tier_floor = (fire->tier == 2) ? 0.88f : 0.58f;
        fire->flicker_target = clampf(tier_floor + wave * 0.24f + jitter, 0.42f, 1.32f);
    }

    const float night_boost = (phase == 3) ? 1.35f : (phase == 2 ? 1.15f : 0.90f);
    const float target_intensity = (0.55f + 0.75f * fuel_ratio) * fire->flicker_target * night_boost;
    const float target_radius = (15.0f + 13.0f * fuel_ratio) * (0.92f + 0.12f * fire->flicker_target);
    const float target_flame = (0.65f + 0.50f * fuel_ratio) * fire->flicker_target;
    const float target_ring_alpha = (fire->tier == 2 ? 0.62f : 0.36f)
        * (0.85f + 0.15f * sinf((float)frame * 0.09f));

    const float lerp_rate = (fire->tier == 1) ? 14.0f : 9.0f;
    const float blend = 1.0f - expf(-lerp_rate * dt);

    fire->intensity = lerpf(fire->intensity, target_intensity, blend);
    fire->radius = lerpf(fire->radius, target_radius, blend);
    fire->flame_scale = lerpf(fire->flame_scale, target_flame, blend);
    fire->ring_alpha = lerpf(fire->ring_alpha, target_ring_alpha, 1.0f - expf(-6.0f * dt));
}

static bool camera_player_eligible(const PlayerSlot *player) {
    return player->active && !player->reconnecting && player->survival.health > 0.0f;
}

static void transfer_camera_yaw(int old_driver, int new_driver) {
    if (old_driver < 0 || old_driver >= MAX_PLAYERS ||
        new_driver < 0 || new_driver >= MAX_PLAYERS ||
        old_driver == new_driver) {
        return;
    }
    player_camera_yaw_step[new_driver] = player_camera_yaw_step[old_driver];
    player_camera_target_yaw_rad[new_driver] = player_camera_target_yaw_rad[old_driver];
    player_camera_yaw_rad[new_driver] = player_camera_yaw_rad[old_driver];
}

static int camera_driver_for_player(const PlayerSlot players[MAX_PLAYERS],
                                    const MultiplayerCameraState *cam,
                                    int player_idx) {
    if (!cam->split_active || cam->right_owner < 0 || cam->left_owner < 0) {
        return cam->primary_idx;
    }
    const float left_dist = distance_between(players[player_idx].x, players[player_idx].y,
                                             players[cam->left_owner].x, players[cam->left_owner].y);
    const float right_dist = distance_between(players[player_idx].x, players[player_idx].y,
                                              players[cam->right_owner].x, players[cam->right_owner].y);
    return (left_dist <= right_dist) ? cam->left_owner : cam->right_owner;
}

static void update_multiplayer_camera(PlayerSlot players[MAX_PLAYERS],
                                      MultiplayerCameraState *cam) {
    int eligible[MAX_PLAYERS];
    int count = 0;
    float sum_x = 0.0f;
    float sum_y = 0.0f;
    const int old_primary = cam->primary_idx;
    const int old_left = cam->left_owner;
    const int old_right = cam->right_owner;
    const bool was_split = cam->split_active;

    for (int i = 0; i < MAX_PLAYERS; ++i) {
        if (!camera_player_eligible(&players[i])) continue;
        eligible[count++] = i;
        sum_x += players[i].x;
        sum_y += players[i].y;
    }

    cam->active_count = count;
    cam->primary_idx = (count > 0) ? eligible[0] : 0;
    cam->secondary_idx = -1;
    cam->separation_px = 0.0f;

    if (count == 0) {
        cam->left_owner = 0;
        cam->right_owner = -1;
        cam->split_active = false;
        cam->split_blend = clampf(cam->split_blend - 0.1f, 0.0f, 1.0f);
        cam->divider_x = lerpf(cam->divider_x, SCREEN_W, 0.2f);
        return;
    }

    cam->mid_x = sum_x / (float)count;
    cam->mid_y = sum_y / (float)count;

    if (count == 1) {
        cam->left_owner = cam->primary_idx;
        cam->right_owner = -1;
        cam->split_active = false;
        cam->split_blend = clampf(cam->split_blend - 0.1f, 0.0f, 1.0f);
        cam->divider_x = lerpf(cam->divider_x, SCREEN_W, 0.2f);
        if (old_primary != cam->primary_idx &&
            (old_primary < 0 || !camera_player_eligible(&players[old_primary]))) {
            transfer_camera_yaw(old_primary, cam->primary_idx);
        }
        return;
    }

    int anchor_a = eligible[0];
    int anchor_b = eligible[1];
    float farthest_dist = -1.0f;
    for (int a = 0; a < count; ++a) {
        for (int b = a + 1; b < count; ++b) {
            const float dist = distance_between(players[eligible[a]].x, players[eligible[a]].y,
                                                players[eligible[b]].x, players[eligible[b]].y);
            if (dist > farthest_dist) {
                farthest_dist = dist;
                anchor_a = eligible[a];
                anchor_b = eligible[b];
            }
        }
    }

    int left_anchor = anchor_a;
    int right_anchor = anchor_b;
    if (players[left_anchor].x > players[right_anchor].x ||
        (players[left_anchor].x == players[right_anchor].x && left_anchor > right_anchor)) {
        left_anchor = anchor_b;
        right_anchor = anchor_a;
    }

    int left_driver = -1;
    int right_driver = -1;
    for (int n = 0; n < count; ++n) {
        const int i = eligible[n];
        const float left_dist = distance_between(players[i].x, players[i].y,
                                                 players[left_anchor].x, players[left_anchor].y);
        const float right_dist = distance_between(players[i].x, players[i].y,
                                                  players[right_anchor].x, players[right_anchor].y);
        if (left_dist <= right_dist) {
            if (left_driver < 0 || i < left_driver) left_driver = i;
        } else {
            if (right_driver < 0 || i < right_driver) right_driver = i;
        }
    }
    if (left_driver < 0) left_driver = left_anchor;
    if (right_driver < 0) right_driver = right_anchor;

    cam->left_owner = left_driver;
    cam->right_owner = right_driver;
    cam->secondary_idx = right_driver;
    cam->separation_px = farthest_dist;

    if (!cam->split_active && farthest_dist > CAMERA_SPLIT_DIST_PX) {
        cam->split_active = true;
    } else if (cam->split_active && farthest_dist < CAMERA_REJOIN_DIST_PX) {
        cam->split_active = false;
    }

    if (!was_split && cam->split_active) {
        /* Both new viewports inherit the shared view angle, avoiding a jump. */
        transfer_camera_yaw(old_primary, cam->left_owner);
        transfer_camera_yaw(old_primary, cam->right_owner);
    } else {
        if (old_left != cam->left_owner &&
            (old_left < 0 || !camera_player_eligible(&players[old_left]))) {
            transfer_camera_yaw(old_left, cam->left_owner);
        }
        if (old_right != cam->right_owner &&
            (old_right < 0 || !camera_player_eligible(&players[old_right]))) {
            transfer_camera_yaw(old_right, cam->right_owner);
        }
    }

    const float target_blend = cam->split_active
        ? smoothstep01(CAMERA_REJOIN_DIST_PX, CAMERA_SPLIT_DIST_PX, farthest_dist)
        : 0.0f;
    const float alpha = 1.0f - expf(-8.0f * (1.0f / 60.0f));
    cam->split_blend += (target_blend - cam->split_blend) * alpha;
    if (cam->split_blend < 0.01f && !cam->split_active) cam->split_blend = 0.0f;
    const float target_divider = cam->split_active ? (SCREEN_W * 0.5f) : SCREEN_W;
    cam->divider_x = lerpf(cam->divider_x, target_divider, alpha);
}

static bool vertical_overlap(float a_min, float a_max, float b_min, float b_max) {
    return (a_min <= b_max + STEP_TOLERANCE_Z) && (b_min <= a_max + STEP_TOLERANCE_Z);
}

static float point_segment_distance(float px, float py, const CapsuleCollider *capsule) {
    const float dx = capsule->bx - capsule->ax;
    const float dy = capsule->by - capsule->ay;
    const float length_sq = dx * dx + dy * dy;
    float t = 0.0f;
    if (length_sq > 0.0f) {
        t = ((px - capsule->ax) * dx + (py - capsule->ay) * dy) / length_sq;
        t = clampf(t, 0.0f, 1.0f);
    }
    const float closest_x = capsule->ax + dx * t;
    const float closest_y = capsule->ay + dy * t;
    return distance_between(px, py, closest_x, closest_y);
}

static bool capsule_circle_overlap(const CapsuleCollider *capsule,
                                   const CircleCollider *circle) {
    if (!vertical_overlap(capsule->z_min, capsule->z_max, circle->z_min, circle->z_max)) {
        return false;
    }
    return point_segment_distance(circle->x, circle->y, capsule)
        < capsule->radius + circle->radius;
}

static bool capsule_capsule_overlap(const CapsuleCollider *a,
                                    const CapsuleCollider *b) {
    if (!vertical_overlap(a->z_min, a->z_max, b->z_min, b->z_max)) {
        return false;
    }
    const float radius = a->radius + b->radius;
    return point_segment_distance(a->ax, a->ay, b) < radius
        || point_segment_distance(a->bx, a->by, b) < radius
        || point_segment_distance(b->ax, b->ay, a) < radius
        || point_segment_distance(b->bx, b->by, a) < radius;
}

static bool __attribute__((unused)) capsule_aabb_overlap(const CapsuleCollider *capsule,
                                 const AabbCollider *box) {
    if (!vertical_overlap(capsule->z_min, capsule->z_max, box->z_min, box->z_max)) {
        return false;
    }
    const float center_x = (capsule->ax + capsule->bx) * 0.5f;
    const float center_y = (capsule->ay + capsule->by) * 0.5f;
    const float closest_x = clampf(center_x, box->min_x, box->max_x);
    const float closest_y = clampf(center_y, box->min_y, box->max_y);
    return distance_between(center_x, center_y, closest_x, closest_y) < capsule->radius;
}

static CapsuleCollider make_capsule(float x, float y, float facing_x,
                                    float facing_y, float half_length, float radius,
                                    float z, float half_height) {
    const float length = sqrtf(facing_x * facing_x + facing_y * facing_y);
    if (length > 0.0f) {
        facing_x /= length;
        facing_y /= length;
    } else {
        facing_x = 1.0f;
        facing_y = 0.0f;
    }
    return (CapsuleCollider) {
        x - facing_x * half_length, y - facing_y * half_length,
        x + facing_x * half_length, y + facing_y * half_length, radius,
        z - half_height, z + half_height
    };
}

static bool move_toward(float *x, float *y, float target_x, float target_y, float speed) {
    const float dx = target_x - *x;
    const float dy = target_y - *y;
    const float distance = sqrtf(dx * dx + dy * dy);
    if (distance <= speed) {
        *x = target_x;
        *y = target_y;
        return false;
    }
    if (distance > 0.0f) {
        *x += dx / distance * speed;
        *y += dy / distance * speed;
    }
    return true;
}

static float world_x(float game_x) {
    return (game_x - camera_game_x) / 28.0f;
}

static float world_z(float game_y) {
    return (game_y - camera_game_y) / 28.0f;
}

static void draw_box(float screen_x, float screen_y, float elevation,
                     float width, float height, float depth, unsigned int color) {
    GRRLIB_ObjectView(world_x(screen_x), elevation, world_z(screen_y),
                      0, 0, 0, width, height, depth);
    GRRLIB_DrawCube(1.0f, true, color);
}

static void draw_box_counted(float screen_x, float screen_y, float elevation,
                             float width, float height, float depth, unsigned int color,
                             TelemetryState *telemetry, int approx_tris) {
    draw_box(screen_x, screen_y, elevation, width, height, depth, color);
    if (telemetry) {
        telemetry->drawn_draws++;
        telemetry->drawn_prims += approx_tris;
    }
}

static void draw_capsule(const PlayerSlot *player, unsigned int frame, TelemetryState *telemetry) {
    const float wx = world_x(player->x);
    const float wz = world_z(player->y);
    GRRLIB_ObjectView(wx, player->z + 0.65f, wz, 0, 0, 0, 1, 1, 1);
    GRRLIB_DrawCylinder(0.28f, 0.8f, 12, true, player->color);
    GRRLIB_ObjectView(wx, player->z + 1.45f, wz, 0, 0, 0, 1, 1, 1);
    GRRLIB_DrawSphere(0.28f, 8, 8, true, player->color);
    if (telemetry) {
        telemetry->drawn_draws += 2;
        telemetry->drawn_prims += 160;
    }

    if (player->survival.torch_lit && player->survival.torch_fuel > 0.0f) {
        const float tx = player->x + player->facing_x * 11.0f;
        const float ty = player->y + player->facing_y * 11.0f;
        const float flicker = 0.85f + 0.25f * sinf((float)frame * 0.31f + (float)player->chan);
        draw_box_counted(tx, ty, player->z + 1.05f, 0.14f, 0.65f, 0.14f, 0x6B3519FF, telemetry, 12);
        GRRLIB_ObjectView(world_x(tx), player->z + 1.52f, world_z(ty), 0, 0, 0, flicker, flicker, flicker);
        GRRLIB_DrawCone(0.22f, 0.56f, 8, true, 0xFF9A3CFF);
        if (telemetry) {
            telemetry->drawn_draws++;
            telemetry->drawn_prims += 24;
        }
    }
}

static void draw_target(float x, float y) {
    draw_box(x, y, terrain_surface_z_at(x, y) + 0.035f, 0.7f, 0.05f, 0.7f, 0xFFD34EFF);
}

static void draw_pointer(float x, float y) {
    GRRLIB_Rectangle(x - 8, y - 1, 17, 3, 0xFFFFFFFF, true);
    GRRLIB_Rectangle(x - 1, y - 8, 3, 17, 0xFFFFFFFF, true);
}

static void draw_tree(const Entity *tree, unsigned int frame, TelemetryState *telemetry) {
    const float wx = world_x(tree->x);
    const float wz = world_z(tree->y);
    const float base = tree->z;
    if (!tree->active) {
        GRRLIB_ObjectView(wx, base + 0.16f, wz, 0, 0, 0, 1, 1, 1);
        GRRLIB_DrawCylinder(0.26f, 0.3f, 10, true, 0x75401FFF);
        if (telemetry) {
            telemetry->drawn_draws++;
            telemetry->drawn_prims += 40;
        }
        return;
    }
    GRRLIB_ObjectView(wx, base + 1.5f, wz, 0, 0, 0, 1, 1, 1);
    GRRLIB_DrawCylinder(0.30f, 3.0f, 10, true, 0x75401FFF);
    const float fade_t = (tree->flee_timer > 0) ? clampf((float)tree->flee_timer / 30.0f, 0.0f, 1.0f) : 1.0f;
    const float crown_scale = 0.35f + 0.90f * fade_t;
    const unsigned char crown_alpha = (unsigned char)(clampf(fade_t, 0.15f, 1.0f) * 255.0f);
    const unsigned int crown_color = (tree->flee_timer > 0)
        ? (0x318C4900u | crown_alpha)
        : 0x318C49FF;
    if (tree->flee_timer > 0) GX_SetZMode(GX_TRUE, GX_LEQUAL, GX_FALSE);
    GRRLIB_ObjectView(wx, base + 3.6f - (1.0f - fade_t) * 1.4f, wz,
                      (1.0f - fade_t) * 24.0f * sinf((float)frame * 0.25f), 0, 0,
                      crown_scale, crown_scale * 0.84f, crown_scale);
    GRRLIB_DrawSphere(1.15f, 8, 8, true, crown_color);
    if (tree->flee_timer > 0) GX_SetZMode(GX_TRUE, GX_LEQUAL, GX_TRUE);
    if (telemetry) {
        telemetry->drawn_draws += 2;
        telemetry->drawn_prims += 168;
    }
}

static void draw_rabbit(const Entity *rabbit, TelemetryState *telemetry) {
    if (!rabbit->active) return;
    draw_box_counted(rabbit->x, rabbit->y, rabbit->z + 0.24f, 0.42f, 0.38f, 0.55f, 0x8B5A2BFF, telemetry, 12);
    draw_box_counted(rabbit->x - 4, rabbit->y - 2, rabbit->z + 0.62f, 0.10f, 0.42f, 0.10f, 0x8B5A2BFF, telemetry, 12);
    draw_box_counted(rabbit->x + 4, rabbit->y - 2, rabbit->z + 0.62f, 0.10f, 0.42f, 0.10f, 0x8B5A2BFF, telemetry, 12);
}

static void draw_wolf(const Entity *wolf, bool big, TelemetryState *telemetry) {
    if (!wolf->active) return;
    const float scale = big ? 1.45f : 1.0f;
    draw_box_counted(wolf->x, wolf->y, wolf->z + 0.38f * scale,
                     0.95f * scale, 0.58f * scale, 1.35f * scale,
                     big ? 0x30343BFF : 0x777D85FF, telemetry, 12);
    draw_box_counted(wolf->x, wolf->y - 18, wolf->z + 0.48f * scale,
                     0.62f * scale, 0.55f * scale, 0.55f * scale,
                     big ? 0x30343BFF : 0x777D85FF, telemetry, 12);
}

static void draw_protection_ring(float x, float y, float fuel,
                                 const FireAnimState *fire, unsigned int frame, TelemetryState *telemetry) {
    if (fuel <= 0.0f || fire->ring_alpha <= 0.02f) return;

    const int segments = 24;
    const float radius_game = FIRE_SAFE_RADIUS * (fire->tier == 2 ? 1.0f : 0.86f);
    const unsigned char alpha = (unsigned char)(clampf(fire->ring_alpha, 0.0f, 1.0f) * 255.0f);
    const unsigned int base_color = (fire->tier == 2)
        ? (0xFF9A3C00u | alpha)
        : (0xCC442200u | (unsigned char)(alpha * 0.78f));

    GX_SetZMode(GX_TRUE, GX_LEQUAL, GX_FALSE);
    for (int i = 0; i < segments; ++i) {
        if (fire->tier == 1 && ((i + (int)(frame / 6u)) % 2) != 0) {
            continue;
        }
        const float angle = ((float)i / (float)segments) * TWO_PI_F;
        const float sx = x + cosf(angle) * radius_game;
        const float sy = y + sinf(angle) * radius_game;
        const float sz = terrain_surface_z_at(sx, sy) + 0.05f;
        draw_box_counted(sx, sy, sz, 0.72f, 0.05f, 0.24f, base_color, telemetry, 12);
    }
    GX_SetZMode(GX_TRUE, GX_LEQUAL, GX_TRUE);
}

static void draw_torch_ring(const PlayerSlot *player, unsigned int frame, TelemetryState *telemetry) {
    if (!player->active || !player->survival.torch_lit || player->survival.torch_fuel <= 0.0f) return;
    const int segments = 12;
    const float fuel_ratio = clampf(player->survival.torch_fuel / TORCH_MAX_FUEL, 0.0f, 1.0f);
    const unsigned char alpha = (unsigned char)((0.20f + 0.24f * fuel_ratio) * 255.0f);
    const unsigned int color = 0xFF9A3C00u | alpha;

    GX_SetZMode(GX_TRUE, GX_LEQUAL, GX_FALSE);
    for (int i = 0; i < segments; ++i) {
        if (((i + (int)(frame / 8u)) % 2) != 0) continue;
        const float angle = ((float)i / (float)segments) * TWO_PI_F;
        const float sx = player->x + cosf(angle) * TORCH_SAFE_RADIUS;
        const float sy = player->y + sinf(angle) * TORCH_SAFE_RADIUS;
        const float sz = terrain_surface_z_at(sx, sy) + 0.04f;
        draw_box_counted(sx, sy, sz, 0.42f, 0.04f, 0.16f, color, telemetry, 12);
    }
    GX_SetZMode(GX_TRUE, GX_LEQUAL, GX_TRUE);
}

static void draw_fire(float x, float y, float z, float fuel, const FireAnimState *fire, TelemetryState *telemetry) {
    draw_box_counted(x, y, z + 0.10f, 1.2f, 0.18f, 0.28f, 0x6B3519FF, telemetry, 12);
    draw_box_counted(x, y, z + 0.10f, 0.28f, 0.18f, 1.2f, 0x6B3519FF, telemetry, 12);
    if (fuel > 0.0f) {
        const float s = clampf(fire->flame_scale, 0.35f, 1.45f);
        GRRLIB_ObjectView(world_x(x), z + 0.62f, world_z(y), 0, 0, 0, s, s, s);
        GRRLIB_DrawCone(0.42f, 1.15f, 12, true, 0xFF5A16FF);
        GRRLIB_ObjectView(world_x(x), z + 0.70f, world_z(y), 0, 0, 0, s * 0.9f, s * 1.05f, s * 0.9f);
        GRRLIB_DrawCone(0.22f, 0.78f, 10, true, 0xFFD34EFF);
        if (telemetry) {
            telemetry->drawn_draws += 2;
            telemetry->drawn_prims += 44;
        }
    }
}

static bool procedural_collision(const CapsuleCollider *player,
                                 float player_x, float player_y, unsigned int frame) {
    const int center_x = (int)floorf(player_x / CHUNK_SIZE);
    const int center_y = (int)floorf(player_y / CHUNK_SIZE);
    for (int cy = center_y - 1; cy <= center_y + 1; ++cy) {
        for (int cx = center_x - 1; cx <= center_x + 1; ++cx) {
            const float origin_x = (float)cx * CHUNK_SIZE;
            const float origin_y = (float)cy * CHUNK_SIZE;
            const float base_z = chunk_base_z(cx, cy);
            const ChunkOverride *ov = find_chunk_override(cx, cy, false);
            for (uint32_t slot = 0; slot < 3; ++slot) {
                if (ov && (ov->tree_mask & (1u << slot))) continue;
                const float tx = origin_x + 24.0f + hash_unit(cx, cy, slot * 2u) * (CHUNK_SIZE - 48.0f);
                const float ty = origin_y + 24.0f + hash_unit(cx, cy, slot * 2u + 1u) * (CHUNK_SIZE - 48.0f);
                if (!point_clear_of_pools(tx, ty)) continue;
                CircleCollider tree = {tx, ty, 14.0f, base_z, base_z + 3.0f};
                if (distance_between(tree.x, tree.y, 320.0f, 350.0f) > 115.0f
                    && capsule_circle_overlap(player, &tree)) return true;
            }
            if ((chunk_hash(cx, cy, 20u) & 1u) == 0u && !(ov && ov->rabbit_dead)) {
                const float rabbit_x = origin_x + 30.0f
                    + hash_unit(cx, cy, 21u) * (CHUNK_SIZE - 60.0f)
                    + sinf((float)frame * 0.025f + (float)cx) * 12.0f;
                const float rabbit_y = origin_y + 30.0f
                    + hash_unit(cx, cy, 22u) * (CHUNK_SIZE - 60.0f);
                CapsuleCollider rabbit = make_capsule(rabbit_x, rabbit_y, 1, 0, 9, 7,
                                                    base_z + 0.35f, 0.35f);
                if (capsule_capsule_overlap(player, &rabbit)) return true;
            }
            if ((chunk_hash(cx, cy, 30u) % 7u) == 0u && !(ov && ov->wolf_dead)) {
                const float angle = hash_unit(cx, cy, 33u) * 6.2831853f;
                const float wolf_x = origin_x + 36.0f
                    + hash_unit(cx, cy, 31u) * (CHUNK_SIZE - 72.0f);
                const float wolf_y = origin_y + 36.0f
                    + hash_unit(cx, cy, 32u) * (CHUNK_SIZE - 72.0f);
                CapsuleCollider wolf = make_capsule(wolf_x, wolf_y,
                    cosf(angle), sinf(angle), 15, 9, base_z + 0.55f, 0.55f);
                if (capsule_capsule_overlap(player, &wolf)) return true;
            }
        }
    }
    return false;
}

static bool fixed_collision(const CapsuleCollider *player, Entity *trees, int tree_count,
                            Entity *rabbits, int rabbit_count, Entity *wolf,
                            Entity *big_wolf) {
    for (int i = 0; i < tree_count; ++i) {
        CircleCollider tree = {trees[i].x, trees[i].y, 14.0f, trees[i].z, trees[i].z + 3.0f};
        if (trees[i].active && capsule_circle_overlap(player, &tree)) return true;
    }
    for (int i = 0; i < rabbit_count; ++i) {
        CapsuleCollider animal = make_capsule(rabbits[i].x, rabbits[i].y, 1, 0, 9, 7,
                                            rabbits[i].z + 0.35f, 0.35f);
        if (rabbits[i].active && capsule_capsule_overlap(player, &animal)) return true;
    }
    if (wolf->active) {
        CapsuleCollider animal = make_capsule(wolf->x, wolf->y, 1, 0, 15, 9,
                                            wolf->z + 0.55f, 0.55f);
        if (capsule_capsule_overlap(player, &animal)) return true;
    }
    if (big_wolf->active) {
        CapsuleCollider animal = make_capsule(big_wolf->x, big_wolf->y, 1, 0, 22, 13,
                                            big_wolf->z + 0.75f, 0.75f);
        if (capsule_capsule_overlap(player, &animal)) return true;
    }
    return false;
}

static void draw_cliff_skirt(float x0, float z0, float x1, float z1,
                             float top_y, float bot_y, unsigned int color, TelemetryState *telemetry) {
    if (fabsf(top_y - bot_y) < 0.01f) return;
    const float mid_x = (x0 + x1) * 0.5f;
    const float mid_z = (z0 + z1) * 0.5f;
    const float height = fabsf(top_y - bot_y);
    const float center_y = (top_y + bot_y) * 0.5f;
    const float span_x = fabsf(x1 - x0);
    const float span_z = fabsf(z1 - z0);
    GRRLIB_ObjectView(mid_x, center_y, mid_z, 0, 0, 0,
                      span_x > 0.01f ? span_x : 0.14f,
                      height,
                      span_z > 0.01f ? span_z : 0.14f);
    GRRLIB_DrawCube(1.0f, true, color);
    if (telemetry) {
        telemetry->drawn_draws++;
        telemetry->drawn_prims += 12;
    }
}

static void draw_procedural_chunks(float player_x, float player_y,
                                   unsigned int frame, unsigned int ground_color,
                                   unsigned int fog_color, TelemetryState *telemetry) {
    const int center_x = (int)floorf(player_x / CHUNK_SIZE);
    const int center_y = (int)floorf(player_y / CHUNK_SIZE);
    static const unsigned int cliff_browns[3] = {0x6E472BFF, 0x5A3821FF, 0x472C19FF};
    const float chunk_world_scale = CHUNK_SIZE / 28.0f;

    for (int cy = center_y - CHUNK_RADIUS; cy <= center_y + CHUNK_RADIUS; ++cy) {
        for (int cx = center_x - CHUNK_RADIUS; cx <= center_x + CHUNK_RADIUS; ++cx) {
            if (telemetry) telemetry->drawn_chunks++;
            const float origin_x = (float)cx * CHUNK_SIZE;
            const float origin_y = (float)cy * CHUNK_SIZE;
            const float base_z = chunk_base_z(cx, cy);
            const float dist_chunks = fmaxf(fabsf((float)(cx - center_x)), fabsf((float)(cy - center_y)));
            const float fog_t = clampf((dist_chunks - 1.0f) / 2.2f, 0.0f, 0.72f);

            const ChunkOverride *ov = find_chunk_override(cx, cy, false);
            draw_box_counted(origin_x + CHUNK_SIZE * 0.5f, origin_y + CHUNK_SIZE * 0.5f,
                             base_z - 0.35f, chunk_world_scale + 0.02f, 0.5f, chunk_world_scale + 0.02f,
                             modulate_color_with_fog(ground_color, fog_color, fog_t), telemetry, 12);

            const float x0 = world_x(origin_x);
            const float x1 = world_x(origin_x + CHUNK_SIZE);
            const float z0 = world_z(origin_y);
            const float z1 = world_z(origin_y + CHUNK_SIZE);
            const float n_z = chunk_base_z(cx, cy - 1);
            const float s_z = chunk_base_z(cx, cy + 1);
            const float w_z = chunk_base_z(cx - 1, cy);
            const float e_z = chunk_base_z(cx + 1, cy);
            if (base_z > n_z) draw_cliff_skirt(x0, z0, x1, z0, base_z - 0.1f, n_z - 0.6f, modulate_color_with_fog(cliff_browns[0], fog_color, fog_t), telemetry);
            if (base_z > s_z) draw_cliff_skirt(x0, z1, x1, z1, base_z - 0.1f, s_z - 0.6f, modulate_color_with_fog(cliff_browns[1], fog_color, fog_t), telemetry);
            if (base_z > w_z) draw_cliff_skirt(x0, z0, x0, z1, base_z - 0.1f, w_z - 0.6f, modulate_color_with_fog(cliff_browns[2], fog_color, fog_t), telemetry);
            if (base_z > e_z) draw_cliff_skirt(x1, z0, x1, z1, base_z - 0.1f, e_z - 0.6f, modulate_color_with_fog(cliff_browns[0], fog_color, fog_t), telemetry);

            ChunkPoolSpec pool = make_chunk_pool(cx, cy);
            if (pool.has_pool) {
                const float basin_z = base_z - pool.basin_depth;
                draw_box_counted(pool.a_cx, pool.a_cy, basin_z - 0.30f,
                                 (pool.a_half * 2.0f) / 28.0f, 0.24f, (pool.a_half * 2.0f) / 28.0f,
                                 modulate_color_with_fog(0x2B1E15FF, fog_color, fog_t), telemetry, 12);
                draw_box_counted(pool.b_cx, pool.b_cy, basin_z - 0.31f,
                                 (pool.b_half * 2.0f) / 28.0f, 0.24f, (pool.b_half * 2.0f) / 28.0f,
                                 modulate_color_with_fog(0x231810FF, fog_color, fog_t), telemetry, 12);

                for (int fi = 0; fi < pool.fish_count; ++fi) {
                    const float swim = sinf((float)frame * 0.05f + (float)fi * 1.7f) * 14.0f;
                    const float fx = pool.fish_x[fi] + cosf(pool.fish_angle[fi]) * swim;
                    const float fy = pool.fish_y[fi] + sinf(pool.fish_angle[fi]) * swim;
                    draw_box_counted(fx, fy, basin_z - 0.12f, 0.34f, 0.05f, 0.16f, 0x0C0F14FF, telemetry, 12);
                }

                GX_SetZMode(GX_TRUE, GX_LEQUAL, GX_FALSE);
                const unsigned int water_tint = modulate_color_with_fog(0x1E6FB8B8, fog_color, fog_t * 0.5f);
                draw_box_counted(pool.a_cx, pool.a_cy, basin_z + 0.06f,
                                 (pool.a_half * 1.96f) / 28.0f, 0.05f, (pool.a_half * 1.96f) / 28.0f,
                                 water_tint, telemetry, 12);
                draw_box_counted(pool.b_cx, pool.b_cy, basin_z + 0.055f,
                                 (pool.b_half * 1.96f) / 28.0f, 0.05f, (pool.b_half * 1.96f) / 28.0f,
                                 water_tint, telemetry, 12);
                GX_SetZMode(GX_TRUE, GX_LEQUAL, GX_TRUE);
            }

            for (uint32_t slot = 0; slot < 3; ++slot) {
                const bool harvested = ov && (ov->tree_mask & (1u << slot));
                const float tx = origin_x + 24.0f + hash_unit(cx, cy, slot * 2u) * (CHUNK_SIZE - 48.0f);
                const float ty = origin_y + 24.0f + hash_unit(cx, cy, slot * 2u + 1u) * (CHUNK_SIZE - 48.0f);
                if (!point_clear_of_pools(tx, ty)) continue;
                Entity tree = {tx, ty, base_z, 0.0f, 1.5f, true, !harvested, tx, ty, 0.0f, 0.0f, 0.0f, 0, 0, 0, 0};
                draw_tree(&tree, frame, telemetry);
            }

            if ((chunk_hash(cx, cy, 20u) & 1u) == 0u && !(ov && ov->rabbit_dead)) {
                const float rx = origin_x + 30.0f + hash_unit(cx, cy, 21u) * (CHUNK_SIZE - 60.0f)
                    + sinf((float)frame * 0.025f + (float)cx) * 12.0f;
                const float ry = origin_y + 30.0f + hash_unit(cx, cy, 22u) * (CHUNK_SIZE - 60.0f);
                Entity rabbit = {
                    rx, ry, base_z, 0.0f, 0.35f, true, true,
                    rx, ry, 0.0f, 0.0f, 0.0f, 0, 0, 0, 0
                };
                draw_rabbit(&rabbit, telemetry);
            }

            if ((chunk_hash(cx, cy, 30u) % 7u) == 0u && !(ov && ov->wolf_dead)) {
                const float wx = origin_x + 36.0f + hash_unit(cx, cy, 31u) * (CHUNK_SIZE - 72.0f);
                const float wy = origin_y + 36.0f + hash_unit(cx, cy, 32u) * (CHUNK_SIZE - 72.0f);
                Entity roaming_wolf = {
                    wx, wy, base_z, 0.0f, 0.55f, true, true,
                    wx, wy, 0.0f, 0.0f, 0.0f, 0, 0, 0, 0
                };
                draw_wolf(&roaming_wolf, false, telemetry);
            }

            if ((chunk_hash(cx, cy, 411u) % 5u) == 0u && !(ov && (ov->scrap_mask & 1u))) {
                const float sx = origin_x + 44.0f + hash_unit(cx, cy, 412u) * (CHUNK_SIZE - 88.0f);
                const float sy = origin_y + 44.0f + hash_unit(cx, cy, 413u) * (CHUNK_SIZE - 88.0f);
                if (point_clear_of_pools(sx, sy)) {
                    draw_box_counted(sx, sy, base_z + 0.14f, 0.52f, 0.22f, 0.36f, 0x8F9AA8FF, telemetry, 12);
                }
            }
        }
    }
}

static void draw_bar(float x, float y, float width, float value, unsigned int color) {
    GRRLIB_Rectangle(x, y, width, 8, 0x15181FFF, true);
    GRRLIB_Rectangle(x + 1, y + 1, (width - 2.0f) * clampf(value, 0.0f, MAX_STAT_CAP) / MAX_STAT_CAP,
                     6, color, true);
}

static void draw_skyrim_compass(float yaw_rad, bool has_compass) {
    if (!has_compass) return;
    const float bar_x = 188.0f;
    const float bar_y = 44.0f;
    const float bar_w = 264.0f;
    const float bar_h = 16.0f;
    const float center_x = bar_x + bar_w * 0.5f;
    const float px_per_rad = bar_w / PI_F;

    GRRLIB_Rectangle(bar_x, bar_y, bar_w, bar_h, 0x0C1018C0, true);
    GRRLIB_Rectangle(center_x - 1.0f, bar_y - 2.0f, 2.0f, bar_h + 4.0f, 0xFFD34EFF, true);

    static const struct {
        float angle;
        const char *label;
    } cardinals[4] = {
        { 0.0f, "N" },
        { PI_F * 0.5f, "E" },
        { PI_F, "S" },
        { -PI_F * 0.5f, "W" }
    };

    for (int t = -6; t <= 6; ++t) {
        const float tick_angle = (float)t * (PI_F / 6.0f);
        const float tx = center_x + tick_angle * px_per_rad;
        if (tx < bar_x + 4.0f || tx > bar_x + bar_w - 4.0f) continue;
        GRRLIB_Rectangle(tx - 0.5f, bar_y + bar_h - 5.0f, 1.0f, 5.0f, 0x8C96A6FF, true);
    }

    for (int c = 0; c < 4; ++c) {
        const float rel = wrap_angle_rad(cardinals[c].angle - yaw_rad);
        const float cx = center_x + rel * px_per_rad;
        if (cx < bar_x + 6.0f || cx > bar_x + bar_w - 6.0f) continue;
        GRRLIB_Rectangle(cx - 1.0f, bar_y + 2.0f, 2.0f, bar_h - 2.0f, 0xFFFFFFFF, true);
        draw_text(cardinals[c].label, cx - 2.5f, bar_y + 2.0f, 1, 0xFFD34EFF);
    }
}

static void draw_ballistic_arc(const PlayerSlot *player, float yaw_rad) {
    if (!player->active || !player->survival.aiming_throw) return;
    const float dist = clampf(distance_between(player->x, player->y, player->target_x, player->target_y), 32.0f, 185.0f);
    const float dx = player->facing_x * dist;
    const float dy = player->facing_y * dist;
    const float yaw = yaw_rad;
    const float sx0 = SCREEN_W * 0.5f + (player->x - camera_game_x) * cosf(yaw) - (player->y - camera_game_y) * sinf(yaw);
    const float sy0 = 300.0f + (player->x - camera_game_x) * sinf(yaw) + (player->y - camera_game_y) * cosf(yaw);
    const float sx1 = sx0 + dx * 0.45f;
    const float sy1 = sy0 + dy * 0.45f;

    for (int s = 1; s <= 10; ++s) {
        const float u = (float)s / 10.0f;
        const float px = sx0 + (sx1 - sx0) * u;
        const float arc_lift = 4.0f * u * (1.0f - u) * 34.0f;
        const float py = sy0 + (sy1 - sy0) * u - arc_lift;
        const unsigned char alpha = (unsigned char)(110 + (s * 12));
        GRRLIB_Rectangle(px - 2.5f, py - 2.5f, 5.0f, 5.0f, 0x7CE8FF00u | alpha, true);
    }
}

static void draw_hotbar(const Survival *survival, float center_x, float y) {
    static const unsigned int slot_colors[INV_SLOT_COUNT] = {
        0x75401FFF, // 0: wood (brown)
        0xE88A9AFF, // 1: meat (pink)
        0xC0C6CEFF, // 2: axe/spear (silver)
        0x7B46C8FF  // 3: bag/compass (purple)
    };
    const int counts[INV_SLOT_COUNT] = {
        survival->wood,
        survival->meat,
        survival->has_spear ? survival->spear_durability : 1,
        survival->bag_bonus + (survival->torch_lit ? 1 : 0) + (survival->has_compass ? 1 : 0)
    };

    const float slot_w = 42.0f;
    const float slot_h = 26.0f;
    const float gap = 4.0f;
    const float total_w = INV_SLOT_COUNT * slot_w + (INV_SLOT_COUNT - 1) * gap;
    const float start_x = center_x - total_w * 0.5f;

    for (int i = 0; i < INV_SLOT_COUNT; ++i) {
        const float sx = start_x + (float)i * (slot_w + gap);
        const bool selected = (survival->selected == i);
        if (selected) {
            GRRLIB_Rectangle(sx - 2.0f, y - 2.0f, slot_w + 4.0f, slot_h + 4.0f, 0xFFD34EFF, true);
        }
        GRRLIB_Rectangle(sx, y, slot_w, slot_h, slot_colors[i], true);
        char label[8];
        if (i == 0) snprintf(label, sizeof(label), "W%d", counts[i]);
        else if (i == 1) snprintf(label, sizeof(label), "M%d", counts[i]);
        else if (i == 2) snprintf(label, sizeof(label), survival->has_spear ? "SPR" : "AXE");
        else snprintf(label, sizeof(label), survival->has_compass ? "CMP" : (survival->torch_lit ? "TRC" : "BAG"));
        draw_text(label, sx + 4.0f, y + 9.0f, 1, 0xFFFFFFFF);
    }
}

static void draw_compact_bar(float x, float y, float width, float value,
                             unsigned int color) {
    GRRLIB_Rectangle(x, y, width, 5.0f, 0x15181FD8, true);
    GRRLIB_Rectangle(x + 1.0f, y + 1.0f,
                     (width - 2.0f) * clampf(value, 0.0f, MAX_STAT_CAP) / MAX_STAT_CAP,
                     3.0f, color, true);
}

static void draw_hotbar_slot_badge(const Survival *survival, int slot_index, float x, float y) {
    static const unsigned int slot_colors[INV_SLOT_COUNT] = {
        0x75401FFF, // 0: wood (brown)
        0xE88A9AFF, // 1: meat (pink)
        0xC0C6CEFF, // 2: axe/spear (silver)
        0x7B46C8FF  // 3: bag/compass (purple)
    };
    const int counts[INV_SLOT_COUNT] = {
        survival->wood,
        survival->meat,
        survival->has_spear ? survival->spear_durability : 1,
        survival->bag_bonus + (survival->torch_lit ? 1 : 0) + (survival->has_compass ? 1 : 0)
    };

    if (survival->selected == slot_index) {
        GRRLIB_Rectangle(x - 1.0f, y - 1.0f, 29.0f, 20.0f, 0xFFD34EFF, true);
    }
    GRRLIB_Rectangle(x, y, 27.0f, 18.0f, slot_colors[slot_index], true);
    char label[8];
    if (slot_index == 0) snprintf(label, sizeof(label), "W%d", counts[slot_index]);
    else if (slot_index == 1) snprintf(label, sizeof(label), "M%d", counts[slot_index]);
    else if (slot_index == 2) snprintf(label, sizeof(label), survival->has_spear ? "SP" : "AX");
    else snprintf(label, sizeof(label), survival->has_compass ? "CP" : (survival->torch_lit ? "TR" : "BG"));
    draw_text(label, x + 3.0f, y + 5.0f, 1.0f, 0xFFFFFFFF);
}

static void draw_player_hud_panel(const PlayerSlot *player, int player_index,
                                  float x, float y, float width,
                                  float communal_fire_fuel) {
    const Survival *survival = &player->survival;
    const unsigned int border = player->active ? player->color : 0x666A72FF;
    const float height = 66.0f;

    GRRLIB_Rectangle(x, y, width, height, 0x0E141CC8, true);
    GRRLIB_Rectangle(x, y, width, 1.0f, border, true);
    GRRLIB_Rectangle(x, y + height - 1.0f, width, 1.0f, border, true);
    GRRLIB_Rectangle(x, y, 1.0f, height, border, true);
    GRRLIB_Rectangle(x + width - 1.0f, y, 1.0f, height, border, true);

    char player_label[4];
    snprintf(player_label, sizeof(player_label), "P%d", player_index + 1);
    draw_text(player_label, x + 5.0f, y + 7.0f, 1.0f, border);

    const float slot_w = 27.0f;
    const float gap = 3.0f;
    const float start_x = x + 31.0f;
    for (int i = 0; i < INV_SLOT_COUNT; ++i) {
        draw_hotbar_slot_badge(survival, i, start_x + (float)i * (slot_w + gap), y + 5.0f);
    }

    const float bar_x = x + 6.0f;
    const float bar_w = width - 12.0f;
    draw_compact_bar(bar_x, y + 30.0f, bar_w, survival->health, 0xE43B44FF);
    draw_compact_bar(bar_x, y + 42.0f, bar_w, survival->stamina, 0xE6CC38FF);
    draw_compact_bar(bar_x, y + 54.0f, bar_w,
                     survival->torch_lit ? survival->torch_fuel : communal_fire_fuel,
                     0xFF7A1AFF);
}

static void draw_debug_hud(unsigned int frame, float frame_ms, float fps,
                           const PlayerSlot players[MAX_PLAYERS],
                           const MultiplayerCameraState *mp_cam,
                           const TelemetryState *telemetry,
                           float communal_fire_fuel) {
    const int center_x = (int)floorf(players[mp_cam->primary_idx].x / CHUNK_SIZE);
    const int center_y = (int)floorf(players[mp_cam->primary_idx].y / CHUNK_SIZE);
    const int loaded_chunks = telemetry ? telemetry->drawn_chunks : (CHUNK_RADIUS * 2 + 1) * (CHUNK_RADIUS * 2 + 1);
    const int prims = telemetry ? telemetry->drawn_prims : 0;
    const float worst_ms = telemetry ? telemetry->worst_frame_ms : frame_ms;
    const unsigned int over_16 = telemetry ? telemetry->over_16ms_frames : 0u;
    const unsigned int over_33 = telemetry ? telemetry->over_33ms_frames : 0u;
    const unsigned int ir_mask = telemetry ? telemetry->ir_valid_mask : 0u;
    const unsigned int mp_mask = telemetry ? telemetry->mp_active_mask : 0u;
    const uint64_t now_ticks = gettime();
    const uint32_t ms_tick = ticks_to_millisecs(now_ticks);

    char line1[48], line2[48], line3[48], line4[48], line5[48], line6[48];
    const int draws = telemetry ? telemetry->drawn_draws : 0;
    const bool split_2x2 = telemetry ? telemetry->split_2x2_enabled : false;
    snprintf(line1, sizeof(line1), "FPS %d %dMS W%d", (int)(fps + 0.5f), (int)(frame_ms + 0.5f), (int)(worst_ms + 0.5f));
    snprintf(line2, sizeof(line2), "OVR 16:%u 33:%u", over_16, over_33);
    snprintf(line3, sizeof(line3), "CHK %d D%d T%d", loaded_chunks, draws, prims);
    snprintf(line4, sizeof(line4), "PLY %d 2X2:%d (%d,%d)", mp_cam->active_count, split_2x2 ? 1 : 0, center_x, center_y);
    snprintf(line5, sizeof(line5), "IR %X MP %X", ir_mask, mp_mask);
    snprintf(line6, sizeof(line6), "F%u T%u", frame % 10000u, (communal_fire_fuel > 0.0f ? 1u : 0u) * 1000u + (ms_tick % 1000u));

    GRRLIB_Rectangle(466.0f, 8.0f, 166.0f, 66.0f, 0x0C1018B8, true);
    draw_text(line1, 472.0f, 12.0f, 1, 0x7CFF9EFF);
    draw_text(line2, 472.0f, 22.0f, 1, over_16 > 0u ? 0xFF7A66FF : 0xA8E6B8FF);
    draw_text(line3, 472.0f, 32.0f, 1, 0xFFFFFFFF);
    draw_text(line4, 472.0f, 42.0f, 1, 0xFFD34EFF);
    draw_text(line5, 472.0f, 52.0f, 1, 0xA8C6FFFF);
    draw_text(line6, 472.0f, 62.0f, 1, 0xA8C6FFFF);
}

#ifndef WPAD_EXP_MOTIONPLUS
#define WPAD_EXP_MOTIONPLUS EXP_MOTION_PLUS
#endif

static bool __attribute__((unused)) detect_melee_swing(PlayerSlot *player, unsigned int frame, AudioEngineState *audio) {
    if (!player || !player->active) return false;
    if (player->swing_cooldown > 0) {
        player->swing_cooldown--;
        return false;
    }

    vec3w_t accel;
    WPAD_Accel(player->chan, &accel);
    const float ax = (float)accel.x;
    const float ay = (float)accel.y;
    const float az = (float)accel.z;
    const float norm_sq = ax * ax + ay * ay + az * az;

    if (norm_sq > SWING_ACCEL_THRESHOLD_SQ) {
        player->swing_cooldown = SWING_COOLDOWN_FRAMES;
        audio_trigger_sfx(audio, AUDIO_SFX_SLASH);
        audio_trigger_remote_slice_sfx(player->chan, frame);
        return true;
    }
    return false;
}

static void __attribute__((unused)) update_motion_plus_targeting(PlayerSlot *player, float dt) {
    if (!player || !player->active) return;

    u32 ext = 0;
    if (WPAD_Probe(player->chan, &ext) != WPAD_ERR_NONE || ext != WPAD_EXP_MOTIONPLUS) {
        player->motion_plus_active = false;
        player->gyro_yaw_offset_px *= expf(-12.0f * dt);
        player->gyro_pitch_offset_px *= expf(-12.0f * dt);
        return;
    }

    player->motion_plus_active = true;
    expansion_t exp_data;
    WPAD_Expansion(player->chan, &exp_data);

    float yaw_rate = (float)exp_data.mp.ry;
    float pitch_rate = (float)exp_data.mp.rx;
    if (fabsf(yaw_rate) < GYRO_SMOOTH_DEADZONE_RAD_S) yaw_rate = 0.0f;
    if (fabsf(pitch_rate) < GYRO_SMOOTH_DEADZONE_RAD_S) pitch_rate = 0.0f;

    const float target_yaw_px = clampf(yaw_rate * GYRO_TARGET_GAIN_PX, -28.0f, 28.0f);
    const float target_pitch_px = clampf(pitch_rate * GYRO_TARGET_GAIN_PX, -22.0f, 22.0f);
    const float blend = 1.0f - expf(-14.0f * dt);

    player->gyro_yaw_offset_px = lerpf(player->gyro_yaw_offset_px, target_yaw_px, blend);
    player->gyro_pitch_offset_px = lerpf(player->gyro_pitch_offset_px, target_pitch_px, blend);
}

#define DROP_ITEM_CAPACITY 32

static void spawn_dropped_item_dur(DroppedItem *items, float x, float y, int type, int durability, unsigned int seed) {
    for (int d = 0; d < DROP_ITEM_CAPACITY; ++d) {
        if (!items[d].active) {
            const float angle = roll_range_f(0.0f, TWO_PI_F, seed ^ (uint32_t)(d * 97u));
            const float dist = roll_range_f(6.0f, 20.0f, seed ^ (uint32_t)(d * 193u));
            const float dx = clampf(x + cosf(angle) * dist, 15.0f, SCREEN_W - 15.0f);
            const float dy = clampf(y + sinf(angle) * dist, GROUND_TOP + 15.0f, SCREEN_H - 15.0f);
            items[d] = (DroppedItem){
                dx, dy, terrain_surface_z_at(dx, dy) + 0.35f,
                type, durability, true
            };
            return;
        }
    }
}

static void spawn_dropped_item(DroppedItem *items, float x, float y, int type, unsigned int seed) {
    spawn_dropped_item_dur(items, x, y, type, 0, seed);
}

static void roll_spear_durability(Survival *survival, uint32_t seed, int player_idx) {
    if (!survival || !survival->has_spear) return;
    if (roll_die(6, seed) != 1) {
        survival->spear_durability -= 1;
        if (survival->spear_durability <= 0) {
            survival->has_spear = false;
            survival->spear_durability = 0;
            char msg[64];
            snprintf(msg, sizeof(msg), "%s spear broke!", player_name(player_idx));
            push_event_log(0xE43B44FF, msg);
        }
    }
}

static void spawn_dropped_burst(DroppedItem *items, float x, float y, int type, int count, unsigned int seed) {
    if (count < 1) count = 1;
    for (int k = 0; k < count; ++k) {
        spawn_dropped_item(items, x, y, type, seed ^ (uint32_t)(k * 0x9E3779B9u + 17u));
    }
}

typedef struct {
    int action; // 0 = none, 1 = feed fire, 2 = light torch, 3 = craft spear, 4 = craft compass, 5 = chop tree, 6 = hunt rabbit, 7 = hunt wolf, 8 = hunt big wolf, 9 = fish, 10 = scrap, 11 = eat meat
    char label[28];
    float world_x;
    float world_y;
    float world_z;
    unsigned int color;
} ResolvedInteraction;

static ResolvedInteraction resolve_interaction(
    int player_idx, uint32_t player_color,
    float px, float py, float pz,
    const Entity *trees, int tree_count,
    const Entity *rabbits, int rabbit_count,
    const Entity *wolf, const Entity *big_wolf,
    const Survival *survival, float communal_fire_fuel,
    unsigned int frame) {
    ResolvedInteraction out = {0, "", px, py, pz + 2.25f, player_color};

    if (survival->selected == 1 && survival->meat > 0) {
        out.action = 11;
        snprintf(out.label, sizeof(out.label), "UP - EAT MEAT");
        return out;
    }

    if (fabsf(pz - terrain_surface_z_at(FIRE_X + 34.0f, FIRE_Y)) <= 2.2f
        && distance_between(px, py, FIRE_X + 34.0f, FIRE_Y) < 52.0f) {
        if (!survival->has_spear && survival->wood >= 3) {
            out.action = 3;
            snprintf(out.label, sizeof(out.label), "B - CRAFT SPEAR");
            out.world_x = FIRE_X + 34.0f;
            out.world_y = FIRE_Y;
            out.world_z = terrain_surface_z_at(FIRE_X + 34.0f, FIRE_Y) + 1.8f;
            out.color = 0xC0C6CEFF;
            return out;
        }
        if (!survival->has_compass && survival->scrap >= 2) {
            out.action = 4;
            snprintf(out.label, sizeof(out.label), "B - CRAFT COMPASS");
            out.world_x = FIRE_X + 34.0f;
            out.world_y = FIRE_Y;
            out.world_z = terrain_surface_z_at(FIRE_X + 34.0f, FIRE_Y) + 1.8f;
            out.color = 0xFFD34EFF;
            return out;
        }
    }

    const float reach = survival->has_spear ? 76.0f : 50.0f;
    for (int i = 0; i < tree_count; ++i) {
        if (trees[i].active && fabsf(pz - trees[i].z) <= 2.2f
            && distance_between(px, py, trees[i].x, trees[i].y) < reach) {
            out.action = 5;
            snprintf(out.label, sizeof(out.label), "B - CHOP TREE");
            out.world_x = trees[i].x;
            out.world_y = trees[i].y;
            out.world_z = trees[i].z + 3.4f;
            out.color = 0x7CFF9EFF;
            return out;
        }
    }
    for (int i = 0; i < rabbit_count; ++i) {
        if (rabbits[i].active && fabsf(pz - rabbits[i].z) <= 2.0f
            && distance_between(px, py, rabbits[i].x, rabbits[i].y) < 45.0f) {
            out.action = 6;
            snprintf(out.label, sizeof(out.label), "B - HUNT RABBIT");
            out.world_x = rabbits[i].x;
            out.world_y = rabbits[i].y;
            out.world_z = rabbits[i].z + 1.5f;
            out.color = 0xE88A9AFF;
            return out;
        }
    }
    if (wolf->active && fabsf(pz - wolf->z) <= 2.0f
        && distance_between(px, py, wolf->x, wolf->y) < 48.0f) {
        out.action = 7;
        snprintf(out.label, sizeof(out.label), "B - HUNT WOLF");
        out.world_x = wolf->x;
        out.world_y = wolf->y;
        out.world_z = wolf->z + 1.9f;
        out.color = 0xFF7A66FF;
        return out;
    }
    if (big_wolf->active && fabsf(pz - big_wolf->z) <= 2.2f
        && distance_between(px, py, big_wolf->x, big_wolf->y) < 52.0f) {
        out.action = 8;
        snprintf(out.label, sizeof(out.label), "B - HUNT BIG WOLF");
        out.world_x = big_wolf->x;
        out.world_y = big_wolf->y;
        out.world_z = big_wolf->z + 2.3f;
        out.color = 0xFF4B4BFF;
        return out;
    }

    if (fabsf(pz - terrain_surface_z_at(FIRE_X, FIRE_Y)) <= 2.2f
        && distance_between(px, py, FIRE_X, FIRE_Y) < 75.0f) {
        if (survival->selected == 0 && survival->wood > 0) {
            out.action = 1;
            snprintf(out.label, sizeof(out.label), "B - FEED FIRE");
            out.world_x = FIRE_X;
            out.world_y = FIRE_Y;
            out.world_z = terrain_surface_z_at(FIRE_X, FIRE_Y) + 2.1f;
            out.color = 0xFF9A3CFF;
            return out;
        }
        if (survival->selected == 3 && communal_fire_fuel > 0.0f) {
            out.action = 2;
            snprintf(out.label, sizeof(out.label), "B - LIGHT TORCH");
            out.world_x = FIRE_X;
            out.world_y = FIRE_Y;
            out.world_z = terrain_surface_z_at(FIRE_X, FIRE_Y) + 2.1f;
            out.color = 0xFFD34EFF;
            return out;
        }
    }

    const int center_x = (int)floorf(px / CHUNK_SIZE);
    const int center_y = (int)floorf(py / CHUNK_SIZE);
    for (int cy = center_y - 1; cy <= center_y + 1; ++cy) {
        for (int cx = center_x - 1; cx <= center_x + 1; ++cx) {
            const float origin_x = (float)cx * CHUNK_SIZE;
            const float origin_y = (float)cy * CHUNK_SIZE;
            const float base_z = chunk_base_z(cx, cy);
            if (fabsf(pz - base_z) > 2.2f) continue;
            const ChunkOverride *ov = find_chunk_override(cx, cy, false);
            for (uint32_t slot = 0; slot < 3; ++slot) {
                if (ov && (ov->tree_mask & (1u << slot))) continue;
                const float tx = origin_x + 24.0f + hash_unit(cx, cy, slot * 2u) * (CHUNK_SIZE - 48.0f);
                const float ty = origin_y + 24.0f + hash_unit(cx, cy, slot * 2u + 1u) * (CHUNK_SIZE - 48.0f);
                if (!point_clear_of_pools(tx, ty)) continue;
                if (distance_between(px, py, tx, ty) < 50.0f) {
                    out.action = 5;
                    snprintf(out.label, sizeof(out.label), "B - CHOP TREE");
                    out.world_x = tx;
                    out.world_y = ty;
                    out.world_z = base_z + 3.4f;
                    out.color = 0x7CFF9EFF;
                    return out;
                }
            }
            const ChunkPoolSpec pool = make_chunk_pool(cx, cy);
            if (pool.has_pool) {
                for (int fi = 0; fi < pool.fish_count; ++fi) {
                    if (ov && (ov->fish_mask & (1u << fi))) continue;
                    const float swim = sinf((float)frame * 0.05f + (float)fi * 1.7f) * 14.0f;
                    const float fx = pool.fish_x[fi] + cosf(pool.fish_angle[fi]) * swim;
                    const float fy = pool.fish_y[fi] + sinf(pool.fish_angle[fi]) * swim;
                    if (distance_between(px, py, fx, fy) < 36.0f) {
                        out.action = 9;
                        snprintf(out.label, sizeof(out.label), "B - CATCH FISH");
                        out.world_x = fx;
                        out.world_y = fy;
                        out.world_z = base_z + 1.2f;
                        out.color = 0x7CE8FFFF;
                        return out;
                    }
                }
            }
            if ((chunk_hash(cx, cy, 411u) % 5u) == 0u && !(ov && (ov->scrap_mask & 1u))) {
                const float sx = origin_x + 44.0f + hash_unit(cx, cy, 412u) * (CHUNK_SIZE - 88.0f);
                const float sy = origin_y + 44.0f + hash_unit(cx, cy, 413u) * (CHUNK_SIZE - 88.0f);
                if (point_clear_of_pools(sx, sy) && distance_between(px, py, sx, sy) < reach) {
                    out.action = 10;
                    snprintf(out.label, sizeof(out.label), "B - PICK UP SCRAP");
                    out.world_x = sx;
                    out.world_y = sy;
                    out.world_z = base_z + 1.3f;
                    out.color = 0x8F9AA8FF;
                    return out;
                }
            }
        }
    }
    (void)player_idx;
    return out;
}

static void draw_projected_player_prompts(const PlayerSlot players[MAX_PLAYERS],
                                            const MultiplayerCameraState *mp_cam,
                                            const TelemetryState *telemetry,
                                            const Entity *trees, int tree_count,
                                            const Entity *rabbits, int rabbit_count,
                                            const Entity *wolf, const Entity *big_wolf,
                                            float communal_fire_fuel,
                                            unsigned int frame) {
    const bool use_lr_split = !telemetry->split_2x2_enabled && mp_cam->split_active && mp_cam->secondary_idx >= 0;
    const float div_x = clampf(mp_cam->divider_x, 160.0f, 480.0f);

    for (int i = 0; i < MAX_PLAYERS; ++i) {
        if (!players[i].active || players[i].survival.health <= 0.0f) continue;
        const ResolvedInteraction res = resolve_interaction(
            i, players[i].color, players[i].x, players[i].y, players[i].z,
            trees, tree_count, rabbits, rabbit_count, wolf, big_wolf,
            &players[i].survival, communal_fire_fuel, frame);
        if (res.action == 0 || res.action == 11) continue;

        float vx = 0.0f, vy = 0.0f, vw = SCREEN_W, vh = SCREEN_H;
        int driver = mp_cam->primary_idx;
        if (telemetry->split_2x2_enabled) {
            vx = (float)((i % 2) * 320);
            vy = (float)((i / 2) * 240);
            vw = 320.0f;
            vh = 240.0f;
            driver = i;
        } else if (use_lr_split) {
            driver = camera_driver_for_player(players, mp_cam, i);
            if (driver == mp_cam->right_owner) {
                vx = div_x;
                vw = SCREEN_W - div_x;
            } else {
                vx = 0.0f;
                vw = div_x;
            }
        }

        const float cam_x = (telemetry->split_2x2_enabled || use_lr_split)
            ? players[driver].x
            : camera_game_x;
        const float cam_y = (telemetry->split_2x2_enabled || use_lr_split)
            ? players[driver].y
            : camera_game_y;
        const float yaw = player_camera_yaw_rad[driver];
        const float head_z = players[i].z + 2.25f;

        const float rel_x = (players[i].x - cam_x) / 28.0f;
        const float rel_z = (players[i].y - cam_y) / 28.0f;
        const float rx = rel_x * cosf(yaw) - rel_z * sinf(yaw);
        const float rz = rel_x * sinf(yaw) + rel_z * cosf(yaw);
        const float ry = head_z - 1.25f;

        float sx = vx + vw * 0.5f + rx * 28.0f;
        float sy = vy + vh * 0.52f - rz * 14.0f - ry * 24.0f;
        sx = clampf(sx, vx + 8.0f, vx + vw - 92.0f);
        sy = clampf(sy, vy + 10.0f, vy + vh - 24.0f);

        GRRLIB_Rectangle(sx - 2.0f, sy - 2.0f, 88.0f, 12.0f, 0x0C1018D0, true);
        draw_text(res.label, sx, sy, 0.7f, res.color);
    }
}

static void draw_bench_overlay(const PlayerSlot *player, bool bench_open, int bench_recipe_idx) {
    if (!bench_open || !player->active) return;
    const float bx = 170.0f;
    const float by = 148.0f;
    const float bw = 300.0f;
    const float bh = 122.0f;

    GRRLIB_Rectangle(bx, by, bw, bh, 0x0E141CE8, true);
    GRRLIB_Rectangle(bx, by, bw, 2.0f, 0xFFD34EFF, true);
    draw_text("CRAFTING BENCH  [1/2 CYCLE  B BUILD]", bx + 12.0f, by + 10.0f, 1.0f, 0xFFD34EFF);

    const char *names[2] = { "SPEAR", "COMPASS" };
    const char *costs[2] = { "NEEDS: 3 WOOD", "NEEDS: 2 SCRAP" };
    const bool have[2] = {
        player->survival.wood >= 3 && !player->survival.has_spear,
        player->survival.scrap >= 2 && !player->survival.has_compass
    };

    for (int r = 0; r < 2; ++r) {
        const float ry = by + 34.0f + (float)r * 38.0f;
        const bool sel = (bench_recipe_idx == r);
        GRRLIB_Rectangle(bx + 12.0f, ry, bw - 24.0f, 30.0f, sel ? 0x263248FF : 0x171E2BFF, true);
        draw_text(names[r], bx + 20.0f, ry + 5.0f, 1.0f, sel ? 0xFFFFFFFF : 0xA8B2C2FF);
        draw_text(costs[r], bx + 20.0f, ry + 18.0f, 0.8f, have[r] ? 0x7CFF9EFF : 0xFF7A66FF);
    }
}

static void __attribute__((unused)) interact(int player_idx, uint32_t player_color,
                     float px, float py, float pz, Entity *trees, int tree_count,
                     Entity *rabbits, int rabbit_count, Entity *wolf, Entity *big_wolf,
                     DroppedItem *drops_out, Survival *survival, float *communal_fire_fuel, AudioEngineState *audio, unsigned int frame) {
    const float reach = survival->has_spear ? 76.0f : 50.0f;
    const int dmg = survival->has_spear ? 3 : ((survival->selected == 2) ? 2 : 1);
    char msg[64];
    snprintf(msg, sizeof(msg), "%s swings.", player_name(player_idx));
    push_event_log(player_color, msg);

    if (fabsf(pz - terrain_surface_z_at(FIRE_X + 34.0f, FIRE_Y)) <= 2.2f
        && distance_between(px, py, FIRE_X + 34.0f, FIRE_Y) < 52.0f) {
        if (!survival->has_spear && survival->wood >= 3) {
            survival->wood -= 3;
            survival->has_spear = true;
            survival->spear_durability = 6;
            audio_trigger_sfx_varied(audio, AUDIO_SFX_CRAFT, frame ^ 0xC0A1u, true);
            char craft_msg[64];
            snprintf(craft_msg, sizeof(craft_msg), "%s crafts spear!", player_name(player_idx));
            push_event_log(0xC0C6CEFF, craft_msg);
            return;
        }
        if (!survival->has_compass && survival->scrap >= 2) {
            survival->scrap -= 2;
            survival->has_compass = true;
            audio_trigger_sfx_varied(audio, AUDIO_SFX_CRAFT, frame ^ 0xC0A2u, true);
            char craft_msg[64];
            snprintf(craft_msg, sizeof(craft_msg), "%s crafts compass!", player_name(player_idx));
            push_event_log(0xFFD34EFF, craft_msg);
            return;
        }
    }

    for (int i = 0; i < tree_count; ++i) {
        if (trees[i].active && fabsf(pz - trees[i].z) <= 2.2f
            && distance_between(px, py, trees[i].x, trees[i].y) < reach) {
            if (trees[i].hp <= 0) trees[i].hp = roll_die(6, frame ^ (uint32_t)(i * 911u) ^ 0x11A1u);
            trees[i].hp -= dmg;
            audio_trigger_sfx(audio, AUDIO_SFX_SLASH);
            if (trees[i].hp <= 0) {
                trees[i].hp = 0;
                trees[i].flee_timer = 30;
                const int logs = roll_die(6, frame ^ (uint32_t)(i * 919u) ^ 0x22B2u);
                spawn_dropped_burst(drops_out, trees[i].x, trees[i].y, 0, logs, frame ^ (uint32_t)(i * 1301u));
            }
            roll_spear_durability(survival, frame ^ 0xD11u, player_idx);
            return;
        }
    }
    for (int i = 0; i < rabbit_count; ++i) {
        if (rabbits[i].active && fabsf(pz - rabbits[i].z) <= 2.0f
            && distance_between(px, py, rabbits[i].x, rabbits[i].y) < 45.0f) {
            if (rabbits[i].hp <= 0) rabbits[i].hp = roll_die(3, frame ^ (uint32_t)(i * 331u));
            rabbits[i].hp -= dmg;
            rabbits[i].flee_timer = 180;
            audio_trigger_sfx(audio, AUDIO_SFX_BIRD1);
            if (rabbits[i].hp <= 0) {
                rabbits[i].hp = 0;
                rabbits[i].active = false;
                survival->meat += 1;
            }
            return;
        }
    }
    if (wolf->active && fabsf(pz - wolf->z) <= 2.0f
        && distance_between(px, py, wolf->x, wolf->y) < 48.0f) {
        if (wolf->hp <= 0) wolf->hp = roll_die(6, frame ^ 0x44D4u);
        wolf->hp -= dmg;
        audio_trigger_sfx(audio, AUDIO_SFX_SNARL);
        if (wolf->hp <= 0) {
            wolf->hp = 0;
            wolf->active = false;
            const int drops = roll_die(3, frame ^ 0x55E5u);
            spawn_dropped_burst(drops_out, wolf->x, wolf->y, 1, drops, frame ^ 0x55E5u);
        }
        return;
    }
    if (big_wolf->active && fabsf(pz - big_wolf->z) <= 2.2f
        && distance_between(px, py, big_wolf->x, big_wolf->y) < 52.0f) {
        if (big_wolf->hp <= 0) big_wolf->hp = roll_die(6, frame ^ 0x66F6u) + roll_die(6, frame ^ 0x7707u);
        big_wolf->hp -= dmg;
        audio_trigger_sfx(audio, AUDIO_SFX_HOWL);
        if (big_wolf->hp <= 0) {
            big_wolf->hp = 0;
            big_wolf->active = false;
            const int drops = roll_die(6, frame ^ 0x8818u);
            spawn_dropped_burst(drops_out, big_wolf->x, big_wolf->y, 1, drops, frame ^ 0x8818u);
        }
        return;
    }
    if (fabsf(pz - terrain_surface_z_at(FIRE_X, FIRE_Y)) <= 2.2f
        && distance_between(px, py, FIRE_X, FIRE_Y) < 75.0f) {
        if (survival->selected == 0 && survival->wood > 0) {
            --survival->wood;
            const float fuel_gain = roll_range_f(24.0f, 42.0f, frame ^ (uint32_t)(px * 13.0f) ^ 0x51A7u);
            if (communal_fire_fuel) {
                *communal_fire_fuel = clampf(*communal_fire_fuel + fuel_gain, 0.0f, MAX_STAT_CAP);
                survival->fire_fuel = *communal_fire_fuel;
            } else {
                survival->fire_fuel = clampf(survival->fire_fuel + fuel_gain, 0.0f, MAX_STAT_CAP);
            }
            audio_trigger_sfx(audio, AUDIO_SFX_KNOCK);
            char feed_msg[64];
            snprintf(feed_msg, sizeof(feed_msg), "%s feeds the fire.", player_name(player_idx));
            push_event_log(0xFF9A3CFF, feed_msg);
            return;
        }
        const float active_fuel = communal_fire_fuel ? *communal_fire_fuel : survival->fire_fuel;
        if (survival->selected == 3 && active_fuel > 0.0f) {
            survival->torch_lit = true;
            survival->torch_fuel = TORCH_MAX_FUEL;
            audio_trigger_sfx(audio, AUDIO_SFX_KNOCK);
            char torch_msg[64];
            snprintf(torch_msg, sizeof(torch_msg), "%s lights a torch.", player_name(player_idx));
            push_event_log(0xFFD34EFF, torch_msg);
            return;
        }
    }

    const int center_x = (int)floorf(px / CHUNK_SIZE);
    const int center_y = (int)floorf(py / CHUNK_SIZE);
    for (int cy = center_y - 1; cy <= center_y + 1; ++cy) {
        for (int cx = center_x - 1; cx <= center_x + 1; ++cx) {
            const float origin_x = (float)cx * CHUNK_SIZE;
            const float origin_y = (float)cy * CHUNK_SIZE;
            const float base_z = chunk_base_z(cx, cy);
            if (fabsf(pz - base_z) > 2.2f) continue;
            ChunkOverride *ov = find_chunk_override(cx, cy, false);
            for (uint32_t slot = 0; slot < 3; ++slot) {
                if (ov && (ov->tree_mask & (1u << slot))) continue;
                const float tx = origin_x + 24.0f + hash_unit(cx, cy, slot * 2u) * (CHUNK_SIZE - 48.0f);
                const float ty = origin_y + 24.0f + hash_unit(cx, cy, slot * 2u + 1u) * (CHUNK_SIZE - 48.0f);
                if (!point_clear_of_pools(tx, ty)) continue;
                if (distance_between(px, py, tx, ty) < 50.0f) {
                    ChunkOverride *write_ov = find_chunk_override(cx, cy, true);
                    int hp = write_ov->tree_hp[slot] ? (int)write_ov->tree_hp[slot] : roll_die(6, chunk_hash(cx, cy, 501u + slot));
                    hp -= dmg;
                    audio_trigger_sfx(audio, AUDIO_SFX_SLASH);
                    if (hp <= 0) {
                        write_ov->tree_hp[slot] = 0;
                        write_ov->tree_mask |= (unsigned char)(1u << slot);
                        const int logs = roll_die(6, frame ^ chunk_hash(cx, cy, 700u + slot));
                        spawn_dropped_burst(drops_out, tx, ty, 0, logs, frame ^ chunk_hash(cx, cy, 701u + slot));
                    } else {
                        write_ov->tree_hp[slot] = (unsigned char)hp;
                    }
                    return;
                }
            }
            if ((chunk_hash(cx, cy, 20u) & 1u) == 0u && !(ov && ov->rabbit_dead)) {
                const float rx = origin_x + 30.0f + hash_unit(cx, cy, 21u) * (CHUNK_SIZE - 60.0f)
                    + sinf((float)frame * 0.025f + (float)cx) * 12.0f;
                const float ry = origin_y + 30.0f + hash_unit(cx, cy, 22u) * (CHUNK_SIZE - 60.0f);
                if (distance_between(px, py, rx, ry) < 45.0f) {
                    ChunkOverride *write_ov = find_chunk_override(cx, cy, true);
                    int hp = write_ov->rabbit_hp ? (int)write_ov->rabbit_hp : roll_die(3, chunk_hash(cx, cy, 504u));
                    hp -= dmg;
                    audio_trigger_sfx(audio, AUDIO_SFX_BIRD1);
                    if (hp <= 0) {
                        write_ov->rabbit_hp = 0;
                        write_ov->rabbit_dead = true;
                        survival->meat += 1;
                    } else {
                        write_ov->rabbit_hp = (unsigned char)hp;
                    }
                    return;
                }
            }
            if ((chunk_hash(cx, cy, 30u) % 7u) == 0u && !(ov && ov->wolf_dead)) {
                const float wx = origin_x + 36.0f + hash_unit(cx, cy, 31u) * (CHUNK_SIZE - 72.0f);
                const float wy = origin_y + 36.0f + hash_unit(cx, cy, 32u) * (CHUNK_SIZE - 72.0f);
                if (distance_between(px, py, wx, wy) < 48.0f) {
                    ChunkOverride *write_ov = find_chunk_override(cx, cy, true);
                    int hp = write_ov->wolf_hp ? (int)write_ov->wolf_hp : roll_die(6, chunk_hash(cx, cy, 505u));
                    hp -= dmg;
                    audio_trigger_sfx(audio, AUDIO_SFX_SNARL);
                    if (hp <= 0) {
                        write_ov->wolf_hp = 0;
                        write_ov->wolf_dead = true;
                        const int drops = roll_die(3, frame ^ chunk_hash(cx, cy, 800u));
                        spawn_dropped_burst(drops_out, wx, wy, 1, drops, frame ^ chunk_hash(cx, cy, 801u));
                    } else {
                        write_ov->wolf_hp = (unsigned char)hp;
                    }
                    return;
                }
            }
            ChunkPoolSpec pool = make_chunk_pool(cx, cy);
            if (pool.has_pool) {
                for (int fi = 0; fi < pool.fish_count; ++fi) {
                    if (ov && (ov->fish_mask & (1u << fi))) continue;
                    const float swim = sinf((float)frame * 0.05f + (float)fi * 1.7f) * 14.0f;
                    const float fx = pool.fish_x[fi] + cosf(pool.fish_angle[fi]) * swim;
                    const float fy = pool.fish_y[fi] + sinf(pool.fish_angle[fi]) * swim;
                    if (distance_between(px, py, fx, fy) < 36.0f) {
                        ChunkOverride *write_ov = find_chunk_override(cx, cy, true);
                        write_ov->fish_mask |= (unsigned char)(1u << fi);
                        survival->meat += 1;
                        audio_trigger_sfx(audio, AUDIO_SFX_SLASH);
                        return;
                    }
                }
            }
            if ((chunk_hash(cx, cy, 411u) % 5u) == 0u && !(ov && (ov->scrap_mask & 1u))) {
                const float sx = origin_x + 44.0f + hash_unit(cx, cy, 412u) * (CHUNK_SIZE - 88.0f);
                const float sy = origin_y + 44.0f + hash_unit(cx, cy, 413u) * (CHUNK_SIZE - 88.0f);
                if (point_clear_of_pools(sx, sy) && distance_between(px, py, sx, sy) < reach) {
                    ChunkOverride *write_ov = find_chunk_override(cx, cy, true);
                    write_ov->scrap_mask |= 1u;
                    survival->scrap += 1;
                    audio_trigger_sfx(audio, AUDIO_SFX_DOOR);
                    char sc_msg[64];
                    snprintf(sc_msg, sizeof(sc_msg), "%s finds metal scrap.", player_name(player_idx));
                    push_event_log(0x8F9AA8FF, sc_msg);
                    return;
                }
            }
        }
    }
}

static bool entity_blocked(float x, float y, float z, float half_height,
                           float facing_x, float facing_y,
                           float half_len, float radius,
                           Entity *trees, int tree_count,
                           Entity *rabbits, int rabbit_count,
                           Entity *wolf, Entity *big_wolf,
                           unsigned int frame) {
    if (x < 15.0f || x > SCREEN_W - 15.0f || y < GROUND_TOP + 15.0f || y > SCREEN_H - 15.0f) {
        return true;
    }
    const CapsuleCollider col = make_capsule(x, y, facing_x, facing_y, half_len, radius,
                                           z + half_height, half_height);
    return fixed_collision(&col, trees, tree_count, rabbits, rabbit_count, wolf, big_wolf)
        || procedural_collision(&col, x, y, frame);
}

static bool steer_step(Entity *ent, float goal_x, float goal_y, float speed,
                       float half_len, float radius,
                       bool repel_from_fire, float fire_fuel,
                       const PlayerSlot players[MAX_PLAYERS],
                       Entity *trees, int tree_count,
                       Entity *rabbits, int rabbit_count,
                       Entity *wolf, Entity *big_wolf,
                       unsigned int frame) {
    const float repulsion_r = (fire_fuel > 50.0f) ? FIRE_STOP_RADIUS : (FIRE_SAFE_RADIUS * 0.86f);
    const float speed_mult = (repel_from_fire && fire_fuel > 0.0f)
        ? (fire_fuel > 50.0f ? 0.72f : 0.88f)
        : 1.0f;
    const float effective_speed = speed * speed_mult;

    float dx = goal_x - ent->x;
    float dy = goal_y - ent->y;
    const float dist = sqrtf(dx * dx + dy * dy);
    if (dist <= 0.001f) return false;
    dx /= dist;
    dy /= dist;

    static const float angles[7] = {
        0.0f, 0.55f, -0.55f, 1.15f, -1.15f, 1.85f, -1.85f
    };
    const float base_angle = atan2f(dy, dx);
    const int flip = (ent->stuck_frames / 18) & 1;

    for (int k = 0; k < 7; ++k) {
        const float off = (k == 0) ? 0.0f : (flip ? -angles[k] : angles[k]);
        const float a = base_angle + off;
        const float dir_x = cosf(a);
        const float dir_y = sinf(a);
        float nx = clampf(ent->x + dir_x * effective_speed, 15.0f, SCREEN_W - 15.0f);
        float ny = clampf(ent->y + dir_y * effective_speed, GROUND_TOP + 15.0f, SCREEN_H - 15.0f);

        if (repel_from_fire && fire_fuel > 0.0f) {
            const float fdx = nx - FIRE_X;
            const float fdy = ny - FIRE_Y;
            const float fdist = sqrtf(fdx * fdx + fdy * fdy);
            if (fdist < repulsion_r) {
                const float push = (fire_fuel > 50.0f) ? repulsion_r : (fdist + 2.2f);
                if (fdist > 0.001f) {
                    nx = clampf(FIRE_X + (fdx / fdist) * push, 15.0f, SCREEN_W - 15.0f);
                    ny = clampf(FIRE_Y + (fdy / fdist) * push, GROUND_TOP + 15.0f, SCREEN_H - 15.0f);
                } else {
                    nx = FIRE_X + repulsion_r;
                }
            }
        }

        if (repel_from_fire && players != NULL) {
            for (int p = 0; p < MAX_PLAYERS; ++p) {
                if (!players[p].active || !players[p].survival.torch_lit || players[p].survival.torch_fuel <= 0.0f) {
                    continue;
                }
                const float tdx = nx - players[p].x;
                const float tdy = ny - players[p].y;
                const float tdist = sqrtf(tdx * tdx + tdy * tdy);
                if (tdist < TORCH_STOP_RADIUS) {
                    if (tdist > 0.001f) {
                        nx = clampf(players[p].x + (tdx / tdist) * TORCH_STOP_RADIUS, 15.0f, SCREEN_W - 15.0f);
                        ny = clampf(players[p].y + (tdy / tdist) * TORCH_STOP_RADIUS, GROUND_TOP + 15.0f, SCREEN_H - 15.0f);
                    } else {
                        nx = players[p].x + TORCH_STOP_RADIUS;
                    }
                }
            }
        }

        const float target_ground_z = terrain_surface_z_at(nx, ny);
        const float delta_z = target_ground_z - ent->z;
        if (delta_z > MAX_AUTO_JUMP_DELTA_Z && ent->grounded) {
            continue;
        }
        if (delta_z > STEP_TOLERANCE_Z && ent->grounded) {
            ent->vz = JUMP_VELOCITY_Z;
            ent->grounded = false;
        }

        if (!entity_blocked(nx, ny, ent->z, ent->half_height, dir_x, dir_y, half_len, radius,
                            trees, tree_count, rabbits, rabbit_count, wolf, big_wolf, frame)) {
            ent->vx = nx - ent->x;
            ent->vy = ny - ent->y;
            ent->x = nx;
            ent->y = ny;
            ent->stuck_frames = 0;
            return true;
        }
    }

    ent->stuck_frames++;
    return false;
}

static void step_entity_vertical(float *z, float *vz, bool *grounded,
                                 float ground_z, float dt) {
    if (!(*grounded) || *z > ground_z + 0.01f) {
        *vz -= GRAVITY_Z * dt;
        *z += *vz * dt;
        if (*z <= ground_z) {
            *z = ground_z;
            *vz = 0.0f;
            *grounded = true;
        } else {
            *grounded = false;
        }
    } else {
        *z = ground_z;
        *vz = 0.0f;
        *grounded = true;
    }
}

static void update_rabbits(Entity *rabbits, int rabbit_count,
                           const PlayerSlot players[MAX_PLAYERS],
                           Entity *trees, int tree_count,
                           Entity *wolf, Entity *big_wolf,
                           unsigned int frame, float dt) {
    for (int i = 0; i < rabbit_count; ++i) {
        Entity *r = &rabbits[i];
        if (!r->active) continue;
        if (r->home_x == 0.0f && r->home_y == 0.0f) {
            r->home_x = r->x;
            r->home_y = r->y;
        }
        if (r->flee_timer > 0) {
            r->flee_timer--;
            int nearest = 0;
            float best = 1e9f;
            for (int p = 0; p < MAX_PLAYERS; ++p) {
                if (!players[p].active) continue;
                const float d = distance_between(r->x, r->y, players[p].x, players[p].y);
                if (d < best) { best = d; nearest = p; }
            }
            const float away_x = r->x + (r->x - players[nearest].x);
            const float away_y = r->y + (r->y - players[nearest].y);
            steer_step(r, away_x, away_y, 1.35f, 9.0f, 7.0f,
                       false, 0.0f, players, trees, tree_count, rabbits, rabbit_count, wolf, big_wolf, frame);
        } else {
            r->patrol_angle += (i == 0 ? 0.014f : -0.011f);
            const float gx = r->home_x + cosf(r->patrol_angle) * 58.0f;
            const float gy = r->home_y + sinf(r->patrol_angle) * 26.0f;
            steer_step(r, gx, gy, 0.42f, 9.0f, 7.0f,
                       false, 0.0f, players, trees, tree_count, rabbits, rabbit_count, wolf, big_wolf, frame);
        }
        step_entity_vertical(&r->z, &r->vz, &r->grounded, terrain_surface_z_at(r->x, r->y), dt);
    }
}

static void update_wolf_ai(Entity *w, bool is_big,
                           PlayerSlot players[MAX_PLAYERS],
                           float fire_fuel,
                           Entity *trees, int tree_count,
                           Entity *rabbits, int rabbit_count,
                           Entity *wolf, Entity *big_wolf,
                           unsigned int frame, float dt) {
    if (!w->active) return;
    if (w->home_x == 0.0f && w->home_y == 0.0f) {
        w->home_x = w->x;
        w->home_y = w->y;
    }

    int target = -1;
    float best_score = 1e9f;
    for (int i = 0; i < MAX_PLAYERS; ++i) {
        if (!players[i].active) continue;
        float d = distance_between(w->x, w->y, players[i].x, players[i].y);
        if (i == w->target_player) d *= 0.85f;
        if (d < best_score) {
            best_score = d;
            target = i;
        }
    }
    if (target < 0) return;
    w->target_player = target;

    const float aggro_radius = is_big ? 9999.0f : 195.0f;
    const float speed = is_big ? 0.72f : 0.48f;
    const float half_len = is_big ? 22.0f : 15.0f;
    const float radius = is_big ? 13.0f : 9.0f;

    float goal_x = w->home_x;
    float goal_y = w->home_y;
    if (best_score <= aggro_radius) {
        goal_x = players[target].x;
        goal_y = players[target].y;
    } else {
        w->patrol_angle += 0.012f;
        goal_x = w->home_x + cosf(w->patrol_angle) * 65.0f;
        goal_y = w->home_y + sinf(w->patrol_angle) * 35.0f;
    }

    steer_step(w, goal_x, goal_y, speed, half_len, radius,
               true, fire_fuel, players, trees, tree_count, rabbits, rabbit_count, wolf, big_wolf, frame);
    step_entity_vertical(&w->z, &w->vz, &w->grounded, terrain_surface_z_at(w->x, w->y), dt);

    const bool target_torch_shielded = players[target].survival.torch_lit
        && players[target].survival.torch_fuel > 0.0f
        && distance_between(w->x, w->y, players[target].x, players[target].y) < TORCH_SAFE_RADIUS;

    if (!target_torch_shielded
        && distance_between(w->x, w->y, players[target].x, players[target].y) < 27.0f
        && fabsf(w->z - players[target].z) <= 2.0f
        && frame % 30 == 0) {
        const float dmg = is_big
            ? roll_range_f(6.0f, 12.0f, frame ^ 0xB5297A4Du)
            : roll_range_f(3.0f, 9.0f, frame ^ 0x68E31DA4u);
        players[target].survival.health = clampf(players[target].survival.health - dmg, 0.0f, MAX_STAT_CAP);
    }
}

/* Minimum time between swings/chops per player (45 frames = 0.75 s at 60 fps). */
#define SWING_COOLDOWN_FRAMES 45u
static uint32_t s_swing_ready_frame[MAX_PLAYERS];

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;

    if (GRRLIB_Init() < 0) return EXIT_FAILURE;

    WPAD_Init();
    WPAD_SetDataFormat(WPAD_CHAN_0, WPAD_FMT_BTNS_ACC_IR);
    WPAD_SetVRes(WPAD_CHAN_0, 640, 480);
    SYS_SetPowerCallback(console_power_callback);
    WPAD_SetPowerButtonCallback(wpad_power_callback);

    AudioEngineState audio;
    audio_init(&audio);
    audio_trigger_voice_cue(&audio, "ENDLESS NIGHTS");

    unsigned int frame = 0;
    int day_count = 1;
    float communal_fire_fuel = 20.0f;
    FireAnimState fire_anim = {0.4f, 16.0f, 0.8f, 0.8f, 0.35f, 1};
    Survival survival = {MAX_STAT_CAP, MAX_STAT_CAP, 20.0f, 0, 0, 0, 0, 2, false, 0.0f, true, 6, false, false, 0};
    Entity trees[3] = {
        {105,330,0,0,1.5f,true,true,105,330,0,0,0,0,0,0,roll_die(6, 11u)},
        {515,315,0,0,1.5f,true,true,515,315,0,0,0,0,0,0,roll_die(6, 22u)},
        {185,420,0,0,1.5f,true,true,185,420,0,0,0,0,0,0,roll_die(6, 33u)}
    };
    Entity rabbits[2] = {
        {455,410,0,0,0.35f,true,true,455,410,0,0,0,0,0,0,roll_die(3, 101u)},
        {245,350,0,0,0.35f,true,true,245,350,0,0,0,0,0,0,roll_die(3, 202u)}
    };
    Entity wolf = {585,400,0,0,0.55f,true,true,585,400,0,0,0,0,0,0,roll_die(6, 303u)};
    Entity big_wolf = {45,260,0,0,0.75f,true,false,45,260,0,0,0,0,0,0,roll_die(6, 404u) + roll_die(6, 405u)};
    DroppedItem dropped_items[DROP_ITEM_CAPACITY] = {{0}};
    int last_phase = -1;
    WeatherState weather = WEATHER_CLEAR;

    PlayerSlot players[MAX_PLAYERS] = {
        {WPAD_CHAN_0, true, false, 0, true, 320.0f, 390.0f, 0.0f, 0.0f, 0.85f, true, 320.0f, 390.0f, 1.0f, 0.0f, 320.0f, 240.0f, false, 0, false, 0.0f, 0.0f, 0x00FFFFFF, survival},
        {WPAD_CHAN_1, false, false, 0, false, 360.0f, 390.0f, 0.0f, 0.0f, 0.85f, true, 360.0f, 390.0f, 1.0f, 0.0f, 320.0f, 240.0f, false, 0, false, 0.0f, 0.0f, 0xFFE638FF, {MAX_STAT_CAP, MAX_STAT_CAP, 20.0f, 0, 0, 0, 0, 0, false, 0.0f, false, 0, false, false, false, 0}},
        {WPAD_CHAN_2, false, false, 0, false, 300.0f, 410.0f, 0.0f, 0.0f, 0.85f, true, 300.0f, 410.0f, 1.0f, 0.0f, 320.0f, 240.0f, false, 0, false, 0.0f, 0.0f, 0xFF4CE0FF, {MAX_STAT_CAP, MAX_STAT_CAP, 20.0f, 0, 0, 0, 0, 0, false, 0.0f, false, 0, false, false, false, 0}},
        {WPAD_CHAN_3, false, false, 0, false, 340.0f, 410.0f, 0.0f, 0.0f, 0.85f, true, 340.0f, 410.0f, 1.0f, 0.0f, 320.0f, 240.0f, false, 0, false, 0.0f, 0.0f, 0x3A3F47FF, {MAX_STAT_CAP, MAX_STAT_CAP, 20.0f, 0, 0, 0, 0, 0, false, 0.0f, false, 0, false, false, false, 0}},
    };
    MultiplayerCameraState mp_cam = {1, false, 0.0f, 0, -1, 0, -1, SCREEN_W, 320.0f, 390.0f, 0.0f};
    TelemetryState telemetry = {0};

    bool bench_open = false;
    int bench_recipe_idx = 0;
    uint64_t last_ticks = gettime();
    float smoothed_frame_ms = 16.67f;
    double cycle_clock_sec = (double)(time(NULL) > 0 ? (time(NULL) % 270) : 0);
    bool was_dead[MAX_PLAYERS] = {false};
    bool was_exhausted[MAX_PLAYERS] = {false};
    unsigned int last_rest_log_frame[MAX_PLAYERS] = {0};

    while (SYS_MainLoop() && !g_power_exit_requested) {
        const uint64_t now_ticks = gettime();
        const float frame_ms = clampf((float)ticks_to_millisecs(now_ticks - last_ticks), 1.0f, 200.0f);
        last_ticks = now_ticks;
        smoothed_frame_ms = lerpf(smoothed_frame_ms, frame_ms, 0.15f);
        if (frame > 0u && frame_ms > telemetry.worst_frame_ms) {
            telemetry.worst_frame_ms = frame_ms;
        }
        if (frame > 0u && frame_ms > 16.67f) telemetry.over_16ms_frames++;
        if (frame > 0u && frame_ms > 33.33f) telemetry.over_33ms_frames++;
        telemetry.drawn_chunks = 0;
        telemetry.drawn_prims = 0;
        telemetry.drawn_draws = 0;
        telemetry.ir_valid_mask = 0u;
        telemetry.mp_active_mask = 0u;
        const float fps = 1000.0f / smoothed_frame_ms;

        WPAD_ScanPads();
        unsigned int buttons_down = WPAD_ButtonsDown(WPAD_CHAN_0);
        if (buttons_down & WPAD_BUTTON_HOME) break;

#if !SMOKE_TEST
        for (int i = 0; i < MAX_PLAYERS; ++i) {
            uint32_t pad_type = 0;
            const s32 probe = WPAD_Probe(players[i].chan, &pad_type);
            if (probe == WPAD_ERR_NO_CONTROLLER) {
                if (players[i].active) {
                    players[i].reconnecting = true;
                    players[i].reconnect_frames++;
                    players[i].pointer_valid = false;
                    players[i].motion_plus_active = false;
                    if (players[i].reconnect_frames >= RECONNECT_GRACE_FRAMES) {
                        players[i].active = false;
                        players[i].reconnecting = false;
                        players[i].wpad_configured = false;
                    }
                }
            } else {
                if (!players[i].wpad_configured || players[i].reconnecting) {
                    WPAD_SetDataFormat(players[i].chan, WPAD_FMT_BTNS_ACC_IR);
                    WPAD_SetVRes(players[i].chan, 640, 480);
                    players[i].wpad_configured = true;
                    players[i].gyro_yaw_offset_px = 0.0f;
                    players[i].gyro_pitch_offset_px = 0.0f;
                }
                players[i].active = true;
                players[i].reconnecting = false;
                players[i].reconnect_frames = 0;
            }
        }
#endif

        const unsigned int phase_frames = SMOKE_TEST ? 180 : 900;
        int phase = (int)((frame / phase_frames) % 4u);
#if !SMOKE_TEST
        {
            static const double phase_durations_sec[4] = { 30.0, 135.0, 15.0, 90.0 };
            const double cycle_sec = 30.0 + 135.0 + 15.0 + 90.0;
            const double real_dt_sec = (double)ticks_to_millisecs(now_ticks - last_ticks) / 1000.0;
            const double clamped_dt = real_dt_sec > 0.0 && real_dt_sec < 5.0 ? real_dt_sec : (1.0 / 60.0);
            cycle_clock_sec += clamped_dt * (double)DAY_CYCLE_RATE_MULTIPLIER;
            while (cycle_clock_sec >= cycle_sec) cycle_clock_sec -= cycle_sec;
            while (cycle_clock_sec < 0.0) cycle_clock_sec += cycle_sec;
            if (cycle_clock_sec < phase_durations_sec[0]) phase = 0;
            else if (cycle_clock_sec < phase_durations_sec[0] + phase_durations_sec[1]) phase = 1;
            else if (cycle_clock_sec < phase_durations_sec[0] + phase_durations_sec[1] + phase_durations_sec[2]) phase = 2;
            else phase = 3;
        }
#endif
        if (phase != 3) {
            big_wolf.active = false;
        } else if (!big_wolf.active && players[0].survival.health > 0.0f) {
            int farthest = 0;
            float best_dist = -1.0f;
            for (int i = 0; i < MAX_PLAYERS; ++i) {
                if (!players[i].active) continue;
                const float d = distance_between(players[i].x, players[i].y, FIRE_X, FIRE_Y);
                if (d > best_dist) { best_dist = d; farthest = i; }
            }
            if (best_dist > 130.0f) {
                const float angle = (float)(frame & 31) * 0.2f;
                big_wolf.x = clampf(players[farthest].x + cosf(angle) * 48.0f, 15.0f, SCREEN_W - 15.0f);
                big_wolf.y = clampf(players[farthest].y + sinf(angle) * 48.0f, GROUND_TOP + 15.0f, SCREEN_H - 15.0f);
                big_wolf.z = terrain_surface_z_at(big_wolf.x, big_wolf.y);
                big_wolf.target_player = farthest;
                big_wolf.hp = roll_die(6, frame ^ 0x9E3779B9u);
                big_wolf.active = true;
                char bw_msg[64];
                snprintf(bw_msg, sizeof(bw_msg), "Big Wolf stalks %s!", player_name(farthest));
                push_event_log(0xFF4B4BFF, bw_msg);
            }
        }
        if (phase != last_phase) {
            if (last_phase == 3 && phase == 0) ++day_count;
            last_phase = phase;
            if (phase == 0) audio_trigger_sfx(&audio, AUDIO_SFX_ROOSTER);
            else if (phase == 1) audio_trigger_sfx(&audio, AUDIO_SFX_BIRD2);
            else if (phase == 2) audio_trigger_sfx(&audio, AUDIO_SFX_CRICKET);
            else if (phase == 3) audio_trigger_sfx(&audio, AUDIO_SFX_HOWL);

            uint32_t w_seed = frame ^ (uint32_t)(day_count * 7919u + phase * 3571u);
            WeatherState next_weather = weather;
            if (weather != WEATHER_CLEAR) {
                /* 1-in-3 chance to persist once active */
                if ((roll_die(3, w_seed ^ 0x11u) != 1)) {
                    next_weather = WEATHER_CLEAR;
                }
            } else {
                /* 1-in-6 chance to spawn per phase */
                if (roll_die(6, w_seed ^ 0x22u) == 1) {
                    const int pick = roll_die(3, w_seed ^ 0x33u);
                    next_weather = (pick == 1) ? WEATHER_RAIN : ((pick == 2) ? WEATHER_SNOW : WEATHER_HEAVY_WIND);
                }
            }
            if (next_weather != weather) {
                weather = next_weather;
                if (weather == WEATHER_RAIN) push_event_log(0x5DA9FFFF, "It starts to rain.");
                else if (weather == WEATHER_SNOW) push_event_log(0xDCEBFFFF, "Snow begins to fall.");
                else if (weather == WEATHER_HEAVY_WIND) push_event_log(0xC6D2DCFF, "Heavy wind blows.");
                else push_event_log(0xA8E6B8FF, "Weather clears.");
            }
        }

#if SMOKE_TEST
        players[1].active = true;
        players[1].x = FIRE_X + 48.0f;
        players[1].y = FIRE_Y + 48.0f;
        players[1].z = terrain_surface_z_at(players[1].x, players[1].y);
        players[0].pointer_valid = true;
        players[0].pointer_x = 530.0f;
        players[0].pointer_y = 300.0f;
        if (frame == 0) {
            players[0].survival.has_spear = true;
            players[0].survival.spear_durability = 6;
            players[0].survival.selected = 2;
            players[0].survival.aiming_throw = true;
            players[0].survival.throw_charge_frames = 12;
            players[0].target_x = rabbits[0].x;
            players[0].target_y = rabbits[0].y;
            /* Deliberately leave the shared camera to exercise late split. */
            players[1].target_x = players[1].x + 700.0f;
            players[1].target_y = players[1].y;
        }
        if (frame < 55u) {
            const float fdx = rabbits[0].x - players[0].x;
            const float fdy = rabbits[0].y - players[0].y;
            const float flen = sqrtf(fdx * fdx + fdy * fdy);
            if (flen > 1.0f) {
                players[0].facing_x = fdx / flen;
                players[0].facing_y = fdy / flen;
            }
            const float clamped_dist = clampf(flen, 32.0f, 185.0f);
            players[0].target_x = players[0].x + players[0].facing_x * clamped_dist;
            players[0].target_y = players[0].y + players[0].facing_y * clamped_dist;
        } else if (frame == 55u && players[0].survival.aiming_throw) {
            const float aim_dist = clampf(
                distance_between(players[0].x, players[0].y, players[0].target_x, players[0].target_y),
                48.0f, 185.0f);
            const float tx = clampf(players[0].x + players[0].facing_x * aim_dist, 15.0f, SCREEN_W - 15.0f);
            const float ty = clampf(players[0].y + players[0].facing_y * aim_dist, GROUND_TOP + 15.0f, SCREEN_H - 15.0f);
            int dur = players[0].survival.spear_durability;
            if (roll_die(6, frame ^ 0xE22u) != 1) dur -= 1;
            spawn_dropped_item_dur(dropped_items, tx, ty, 3, dur, frame);
            players[0].survival.has_spear = false;
            players[0].survival.spear_durability = 0;
            players[0].survival.aiming_throw = false;
            players[0].survival.throw_charge_frames = 0;
            players[0].target_x = trees[0].x;
            players[0].target_y = trees[0].y;
            audio_trigger_sfx_varied(&audio, AUDIO_SFX_SLASH, frame ^ 0x777u, true);
            push_event_log(players[0].color, "Player one throws spear.");
        }
        if (frame >= 40u && frame < 120u && (frame % 22u) == 0u) {
            interact(1, players[1].color, players[1].x, players[1].y, players[1].z, trees, 3, rabbits, 2,
                     &wolf, &big_wolf, dropped_items, &players[1].survival, &communal_fire_fuel, &audio, frame);
        }
        if (frame == 120u) {
            players[0].target_x = trees[0].x;
            players[0].target_y = trees[0].y;
        }
        if (frame == 300u) {
            players[1].target_x = trees[1].x;
            players[1].target_y = trees[1].y;
        }
        if (frame >= 165u && frame < 320u && (frame % 18u) == 0u) {
            interact(0, players[0].color, players[0].x, players[0].y, players[0].z, trees, 3, rabbits, 2,
                     &wolf, &big_wolf, dropped_items, &players[0].survival, &communal_fire_fuel, &audio, frame);
            interact(1, players[1].color, players[1].x, players[1].y, players[1].z, trees, 3, rabbits, 2,
                     &wolf, &big_wolf, dropped_items, &players[1].survival, &communal_fire_fuel, &audio, frame);
        }
        if (frame == 320u) {
            dropped_items[0] = (DroppedItem){
                players[0].x + 12.0f, players[0].y,
                terrain_surface_z_at(players[0].x + 12.0f, players[0].y),
                0, 0, true
            };
            players[0].target_x = dropped_items[0].x;
            players[0].target_y = dropped_items[0].y;
            dropped_items[1] = (DroppedItem){
                players[1].x + 12.0f, players[1].y,
                terrain_surface_z_at(players[1].x + 12.0f, players[1].y),
                0, 0, true
            };
            players[1].target_x = dropped_items[1].x;
            players[1].target_y = dropped_items[1].y;
        }
        if (frame >= 335u && frame < 370u && dropped_items[0].active) {
            ++players[0].survival.wood;
            dropped_items[0].active = false;
            audio_trigger_sfx(&audio, AUDIO_SFX_DOOR);
        }
        if (frame >= 335u && frame < 370u && dropped_items[1].active) {
            ++players[1].survival.wood;
            dropped_items[1].active = false;
            audio_trigger_sfx(&audio, AUDIO_SFX_DOOR);
        }
        const int smoke_yaw_step = (int)((frame / 105u) % 8u);
        for (int i = 0; i < MAX_PLAYERS; ++i) {
            player_camera_yaw_step[i] = smoke_yaw_step;
            player_camera_target_yaw_rad[i] = (float)smoke_yaw_step * CAMERA_YAW_STEP_RAD;
        }
#else
        for (int i = 0; i < MAX_PLAYERS; ++i) {
            if (!players[i].active) continue;
            const int view_driver = telemetry.split_2x2_enabled
                ? i
                : camera_driver_for_player(players, &mp_cam, i);
            const float secondary_view_blend =
                (mp_cam.split_active && view_driver == mp_cam.right_owner)
                    ? mp_cam.split_blend : 0.0f;
            const float input_camera_x =
                camera_game_x + (players[view_driver].x - camera_game_x) * secondary_view_blend;
            const float input_camera_y =
                camera_game_y + (players[view_driver].y - camera_game_y) * secondary_view_blend;
            const float input_camera_yaw = player_camera_yaw_rad[view_driver];
            float input_view_center_x = SCREEN_W * 0.5f;
            if (mp_cam.split_active && mp_cam.secondary_idx >= 0) {
                const float divider = clampf(mp_cam.divider_x, 160.0f, 480.0f);
                if (view_driver == mp_cam.left_owner) {
                    input_view_center_x = divider * 0.5f;
                } else if (view_driver == mp_cam.right_owner) {
                    input_view_center_x = divider + (SCREEN_W - divider) * 0.5f;
                }
            }
            update_motion_plus_targeting(&players[i], 1.0f / 60.0f);
            unsigned int p_down = WPAD_ButtonsDown(players[i].chan);
            unsigned int p_held = WPAD_ButtonsHeld(players[i].chan);
            unsigned int p_up = WPAD_ButtonsUp(players[i].chan);
            ir_t p_ir;
            WPAD_IR(players[i].chan, &p_ir);
            players[i].pointer_valid = p_ir.valid;
            if (p_ir.valid) {
                const float smooth_x = p_ir.x + (players[i].motion_plus_active ? players[i].gyro_yaw_offset_px * 0.35f : 0.0f);
                const float smooth_y = p_ir.y + (players[i].motion_plus_active ? players[i].gyro_pitch_offset_px * 0.35f : 0.0f);
                players[i].pointer_x = clampf(smooth_x, 0.0f, SCREEN_W);
                players[i].pointer_y = clampf(smooth_y, 0.0f, SCREEN_H);
                if (p_down & WPAD_BUTTON_A) {
                    const float dx = (p_ir.x - input_view_center_x) + (players[i].motion_plus_active ? players[i].gyro_yaw_offset_px : 0.0f);
                    const float dy = (p_ir.y - 300.0f) + (players[i].motion_plus_active ? players[i].gyro_pitch_offset_px : 0.0f);
                    const float pointer_distance = sqrtf(dx * dx + dy * dy);
                    if (pointer_distance <= IR_MOVE_DEADZONE_PX) {
                        players[i].target_x = players[i].x;
                        players[i].target_y = players[i].y;
                    } else {
                        const float yaw = input_camera_yaw;
                        players[i].target_x = input_camera_x + dx * cosf(yaw) + dy * sinf(yaw);
                        players[i].target_y = input_camera_y - dx * sinf(yaw) + dy * cosf(yaw);
                    }
                }
            }
            if (players[i].survival.aiming_throw && players[i].pointer_valid) {
                const float aim_dx = (players[i].pointer_x - input_view_center_x);
                const float aim_dy = (players[i].pointer_y - 300.0f);
                const float yaw = camera_yaw_rad;
                const float world_aim_x = input_camera_x + aim_dx * cosf(yaw) + aim_dy * sinf(yaw);
                const float world_aim_y = input_camera_y - aim_dx * sinf(yaw) + aim_dy * cosf(yaw);
                const float fdx = world_aim_x - players[i].x;
                const float fdy = world_aim_y - players[i].y;
                const float flen = sqrtf(fdx * fdx + fdy * fdy);
                if (flen > 1.0f) {
                    players[i].facing_x = fdx / flen;
                    players[i].facing_y = fdy / flen;
                }
                const float clamped_dist = clampf(flen, 32.0f, 185.0f);
                players[i].target_x = players[i].x + players[i].facing_x * clamped_dist;
                players[i].target_y = players[i].y + players[i].facing_y * clamped_dist;
            }
            if (i == view_driver) {
                if (p_down & WPAD_BUTTON_PLUS) {
                    player_camera_yaw_step[view_driver] =
                        (player_camera_yaw_step[view_driver] + 1) & 7;
                    player_camera_target_yaw_rad[view_driver] =
                        (float)player_camera_yaw_step[view_driver] * CAMERA_YAW_STEP_RAD;
                }
                if (p_down & WPAD_BUTTON_MINUS) {
                    player_camera_yaw_step[view_driver] =
                        (player_camera_yaw_step[view_driver] + 7) & 7;
                    player_camera_target_yaw_rad[view_driver] =
                        (float)player_camera_yaw_step[view_driver] * CAMERA_YAW_STEP_RAD;
                }
            }
            if (i == 0) {
                if ((WPAD_ButtonsHeld(WPAD_CHAN_0) & WPAD_BUTTON_B) && (p_down & WPAD_BUTTON_1)) {
                    telemetry.split_2x2_enabled = !telemetry.split_2x2_enabled;
                    if (telemetry.split_2x2_enabled) {
                        static const float camp_offsets_x[MAX_PLAYERS] = { -38.0f, 38.0f, -38.0f, 38.0f };
                        static const float camp_offsets_y[MAX_PLAYERS] = { -28.0f, -28.0f, 28.0f, 28.0f };
                        static const float camp_facing_x[MAX_PLAYERS] = { 0.707f, -0.707f, 0.707f, -0.707f };
                        static const float camp_facing_y[MAX_PLAYERS] = { 0.707f, 0.707f, -0.707f, -0.707f };
                        for (int p = 0; p < MAX_PLAYERS; ++p) {
                            players[p].active = true;
                            players[p].x = FIRE_X + camp_offsets_x[p];
                            players[p].y = FIRE_Y + camp_offsets_y[p];
                            players[p].z = terrain_surface_z_at(players[p].x, players[p].y);
                            players[p].target_x = players[p].x;
                            players[p].target_y = players[p].y;
                            players[p].facing_x = camp_facing_x[p];
                            players[p].facing_y = camp_facing_y[p];
                        }
                    }
                }
            }
            const bool near_bench =
                fabsf(players[i].z - terrain_surface_z_at(FIRE_X + 34.0f, FIRE_Y)) <= 2.2f
                && distance_between(players[i].x, players[i].y, FIRE_X + 34.0f, FIRE_Y) < 52.0f;
            if (i == 0 && bench_open) {
                if (p_down & WPAD_BUTTON_1) bench_recipe_idx = (bench_recipe_idx + 1) % 2;
                if (p_down & WPAD_BUTTON_2) bench_recipe_idx = (bench_recipe_idx + 1) % 2;
                if (p_down & WPAD_BUTTON_B) {
                    if (bench_recipe_idx == 0 && !players[i].survival.has_spear && players[i].survival.wood >= 3) {
                        players[i].survival.wood -= 3;
                        players[i].survival.has_spear = true;
                        players[i].survival.spear_durability = 6;
                        audio_trigger_sfx_varied(&audio, AUDIO_SFX_CRAFT, frame ^ 0xC0A1u, true);
                        push_event_log(0xC0C6CEFF, "Player one crafts spear!");
                    } else if (bench_recipe_idx == 1 && !players[i].survival.has_compass && players[i].survival.scrap >= 2) {
                        players[i].survival.scrap -= 2;
                        players[i].survival.has_compass = true;
                        audio_trigger_sfx_varied(&audio, AUDIO_SFX_CRAFT, frame ^ 0xC0A2u, true);
                        push_event_log(0xFFD34EFF, "Player one crafts compass!");
                    }
                    bench_open = false;
                }
                continue;
            }
            if (p_down & WPAD_BUTTON_1) {
                players[i].survival.selected = (players[i].survival.selected + 1) % INV_SLOT_COUNT;
            }
            if (p_down & WPAD_BUTTON_2) {
                players[i].survival.selected = (players[i].survival.selected + INV_SLOT_COUNT - 1) % INV_SLOT_COUNT;
            }
            if (detect_melee_swing(&players[i], frame, &audio)) {
                Survival slot_view = players[i].survival;
                slot_view.fire_fuel = communal_fire_fuel;
                interact(i, players[i].color, players[i].x, players[i].y, players[i].z, trees, 3, rabbits, 2,
                         &wolf, &big_wolf, dropped_items, &slot_view, &communal_fire_fuel, &audio, frame);
                players[i].survival.wood = slot_view.wood;
                players[i].survival.meat = slot_view.meat;
                players[i].survival.scrap = slot_view.scrap;
                players[i].survival.has_spear = slot_view.has_spear;
                players[i].survival.spear_durability = slot_view.spear_durability;
                players[i].survival.has_compass = slot_view.has_compass;
                players[i].survival.torch_lit = slot_view.torch_lit;
                players[i].survival.torch_fuel = slot_view.torch_fuel;
                players[i].survival.fire_fuel = communal_fire_fuel;
            }
            if (p_held & WPAD_BUTTON_B) {
                players[i].survival.throw_charge_frames++;
                if (players[i].survival.throw_charge_frames >= 10 && players[i].survival.selected == 2) {
                    players[i].survival.aiming_throw = true;
                }
            }
            if (p_up & WPAD_BUTTON_B) {
                if (players[i].survival.aiming_throw) {
                    const float aim_dist = clampf(
                        distance_between(players[i].x, players[i].y, players[i].target_x, players[i].target_y),
                        48.0f, 185.0f);
                    const float tx = clampf(players[i].x + players[i].facing_x * aim_dist, 15.0f, SCREEN_W - 15.0f);
                    const float ty = clampf(players[i].y + players[i].facing_y * aim_dist, GROUND_TOP + 15.0f, SCREEN_H - 15.0f);
                    int dur = players[i].survival.spear_durability;
                    if (roll_die(6, frame ^ 0xE22u) != 1) dur -= 1;
                    spawn_dropped_item_dur(dropped_items, tx, ty, 3, dur, frame ^ (uint32_t)(i * 997u));
                    players[i].survival.has_spear = false;
                    players[i].survival.spear_durability = 0;
                    players[i].target_x = players[i].x;
                    players[i].target_y = players[i].y;
                    audio_trigger_sfx_varied(&audio, AUDIO_SFX_SLASH, frame ^ 0x777u, true);
                    audio_trigger_remote_slice_sfx(players[i].chan, frame);
                    players[i].survival.aiming_throw = false;
                    players[i].survival.throw_charge_frames = 0;
                    continue;
                }
                players[i].survival.throw_charge_frames = 0;
            }
            if (p_down & WPAD_BUTTON_B) {
                if (i == 0 && near_bench && !bench_open) {
                    bench_open = true;
                    continue;
                }
                CapsuleCollider pickup_capsule = make_capsule(
                    players[i].x, players[i].y, players[i].facing_x, players[i].facing_y, 12, 12,
                    players[i].z + players[i].half_height, players[i].half_height);
                bool picked_up = false;
                for (int d = 0; d < DROP_ITEM_CAPACITY; ++d) {
                    if (!dropped_items[d].active) continue;
                    AabbCollider item_box = {
                        dropped_items[d].x - 8, dropped_items[d].y - 8,
                        dropped_items[d].x + 8, dropped_items[d].y + 8,
                        dropped_items[d].z - 0.6f, dropped_items[d].z + 0.6f
                    };
                    if (capsule_aabb_overlap(&pickup_capsule, &item_box)) {
                        if (dropped_items[d].type == 0) ++players[i].survival.wood;
                        else if (dropped_items[d].type == 1) ++players[i].survival.meat;
                        else ++players[i].survival.scrap;
                        dropped_items[d].active = false;
                        picked_up = true;
                        audio_trigger_sfx(&audio, AUDIO_SFX_DOOR);
                        break;
                    }
                }
                if (!picked_up && frame >= s_swing_ready_frame[i]) {
                    s_swing_ready_frame[i] = frame + SWING_COOLDOWN_FRAMES;
                    Survival slot_view = players[i].survival;
                    slot_view.fire_fuel = communal_fire_fuel;
                    interact(i, players[i].color, players[i].x, players[i].y, players[i].z, trees, 3, rabbits, 2,
                             &wolf, &big_wolf, dropped_items, &slot_view, &communal_fire_fuel, &audio, frame);
                    players[i].survival.wood = slot_view.wood;
                    players[i].survival.meat = slot_view.meat;
                    players[i].survival.scrap = slot_view.scrap;
                    players[i].survival.has_spear = slot_view.has_spear;
                    players[i].survival.spear_durability = slot_view.spear_durability;
                    players[i].survival.has_compass = slot_view.has_compass;
                    players[i].survival.torch_lit = slot_view.torch_lit;
                    players[i].survival.torch_fuel = slot_view.torch_fuel;
                    players[i].survival.fire_fuel = communal_fire_fuel;
                }
            }
            if ((p_down & WPAD_BUTTON_UP) && players[i].survival.selected == 1 && players[i].survival.meat > 0) {
                --players[i].survival.meat;
                players[i].survival.stamina = clampf(players[i].survival.stamina + roll_range_f(18.0f, 36.0f, frame ^ 0x27D4EB2Du), 0.0f, MAX_STAT_CAP);
                audio_trigger_sfx(&audio, AUDIO_SFX_BIRD3);
                char eat_msg[64];
                snprintf(eat_msg, sizeof(eat_msg), "%s eats meat.", player_name(i));
                push_event_log(0xE88A9AFF, eat_msg);
            }
            if (p_down & WPAD_BUTTON_DOWN) {
                const bool can_drop = (players[i].survival.selected == 0 && players[i].survival.wood > 0)
                    || (players[i].survival.selected == 1 && players[i].survival.meat > 0);
                if (can_drop) {
                    for (int d = 0; d < DROP_ITEM_CAPACITY; ++d) {
                        if (!dropped_items[d].active) {
                            const float dx = players[i].x + players[i].facing_x * 24.0f;
                            const float dy = players[i].y + players[i].facing_y * 24.0f;
                            dropped_items[d] = (DroppedItem) {
                                dx, dy, terrain_surface_z_at(dx, dy),
                                players[i].survival.selected, 0, true
                            };
                            if (players[i].survival.selected == 0) --players[i].survival.wood;
                            else --players[i].survival.meat;
                            audio_trigger_sfx(&audio, AUDIO_SFX_KNOCK);
                            break;
                        }
                    }
                }
            }
        }
#endif

        audio_tick(&audio, AUDIO_SAMPLE_RATE / 60u);
        audio_set_ambient(&audio, weather, communal_fire_fuel,
                          distance_between(players[0].x, players[0].y, FIRE_X, FIRE_Y));
        audio_update_music(&audio, phase == 3);

        const float dt = 1.0f / 60.0f;
        bool any_torch_lit = false;
        for (int i = 0; i < MAX_PLAYERS; ++i) {
            if (!players[i].active) continue;
            if (players[i].survival.health <= 0.0f) {
                players[i].survival.aiming_throw = false;
                players[i].survival.throw_charge_frames = 0;
                players[i].target_x = players[i].x;
                players[i].target_y = players[i].y;
                step_entity_vertical(&players[i].z, &players[i].vz, &players[i].grounded,
                                     terrain_surface_z_at(players[i].x, players[i].y), dt);
                continue;
            }
            const float old_px = players[i].x;
            const float old_py = players[i].y;
            const float facing_dx = players[i].target_x - players[i].x;
            const float facing_dy = players[i].target_y - players[i].y;
            const float facing_length = sqrtf(facing_dx * facing_dx + facing_dy * facing_dy);
            if (facing_length > 0.01f) {
                players[i].facing_x = facing_dx / facing_length;
                players[i].facing_y = facing_dy / facing_length;
            }
            const bool p_moving = players[i].survival.aiming_throw
                ? false
                : move_toward(&players[i].x, &players[i].y,
                              players[i].target_x, players[i].target_y,
                              players[i].survival.stamina > 0.0f ? 2.5f : 1.0f);

            const float next_ground_z = terrain_surface_z_at(players[i].x, players[i].y);
            const float delta_z = next_ground_z - players[i].z;
            if (delta_z > MAX_AUTO_JUMP_DELTA_Z && players[i].grounded) {
                players[i].x = old_px;
                players[i].y = old_py;
            } else {
                if (delta_z > STEP_TOLERANCE_Z && players[i].grounded) {
                    players[i].vz = JUMP_VELOCITY_Z;
                    players[i].grounded = false;
                }
#if !SMOKE_TEST
                const CapsuleCollider p_col = make_capsule(
                    players[i].x, players[i].y, players[i].facing_x, players[i].facing_y, 7, 9,
                    players[i].z + players[i].half_height, players[i].half_height);
                if (fixed_collision(&p_col, trees, 3, rabbits, 2, &wolf, &big_wolf)
                    || procedural_collision(&p_col, players[i].x, players[i].y, frame)) {
                    players[i].x = old_px;
                    players[i].y = old_py;
                }
#endif
            }

            step_entity_vertical(&players[i].z, &players[i].vz, &players[i].grounded,
                                 terrain_surface_z_at(players[i].x, players[i].y), dt);

            for (int d = 0; d < DROP_ITEM_CAPACITY; ++d) {
                if (!dropped_items[d].active) continue;
                if (fabsf(players[i].z - (dropped_items[d].z - 0.35f)) <= 2.2f
                    && distance_between(players[i].x, players[i].y, dropped_items[d].x, dropped_items[d].y) < 18.0f) {
                    if (dropped_items[d].type == 0) ++players[i].survival.wood;
                    else if (dropped_items[d].type == 1) ++players[i].survival.meat;
                    else if (dropped_items[d].type == 2) ++players[i].survival.scrap;
                    else {
                        if (dropped_items[d].durability >= 2 && !players[i].survival.has_spear) {
                            players[i].survival.has_spear = true;
                            players[i].survival.spear_durability = dropped_items[d].durability;
                        } else {
                            ++players[i].survival.wood;
                        }
                    }
                    dropped_items[d].active = false;
                    audio_trigger_sfx(&audio, AUDIO_SFX_DOOR);
                }
            }

            if (players[i].survival.torch_lit && players[i].survival.torch_fuel > 0.0f) {
                players[i].survival.torch_fuel = clampf(
                    players[i].survival.torch_fuel - roll_range_f(0.012f, 0.022f, frame ^ (uint32_t)(i * 733u)),
                    0.0f, TORCH_MAX_FUEL);
                if (players[i].survival.torch_fuel <= 0.0f) {
                    players[i].survival.torch_lit = false;
                } else {
                    any_torch_lit = true;
                }
            }

            const bool inside_fire = (communal_fire_fuel > 0.0f)
                && (distance_between(players[i].x, players[i].y, FIRE_X, FIRE_Y) < FIRE_SAFE_RADIUS);
            const bool stationary_torch = !p_moving
                && players[i].survival.torch_lit
                && players[i].survival.torch_fuel > 0.0f;
            const float stam_step = players[i].survival.aiming_throw
                ? 0.0f
                : (p_moving
                    ? -roll_range_f(0.018f, 0.036f, frame ^ (uint32_t)(i * 313u))
                    : roll_range_f(0.009f, 0.018f, frame ^ (uint32_t)(i * 977u))
                        + (inside_fire ? 0.012f : 0.0f)
                        + (stationary_torch ? 0.008f : 0.0f));
            players[i].survival.stamina = clampf(players[i].survival.stamina + stam_step, 0.0f, MAX_STAT_CAP);

            if (inside_fire) {
                const float warmth = roll_range_f(0.015f, 0.036f, frame ^ (uint32_t)(i * 613u));
                players[i].survival.health = clampf(players[i].survival.health + warmth, 0.0f, MAX_STAT_CAP);
                if (!p_moving && (frame - last_rest_log_frame[i]) >= 480u) {
                    last_rest_log_frame[i] = frame;
                    char rest_msg[64];
                    snprintf(rest_msg, sizeof(rest_msg), "%s rests by fire.", player_name(i));
                    push_event_log(0xFF9A3CFF, rest_msg);
                }
            } else if (stationary_torch) {
                const float torch_warmth = roll_range_f(0.009f, 0.020f, frame ^ (uint32_t)(i * 619u));
                players[i].survival.health = clampf(players[i].survival.health + torch_warmth, 0.0f, MAX_STAT_CAP);
            }

            if (players[i].survival.stamina <= 0.0f && !was_exhausted[i]) {
                was_exhausted[i] = true;
                char ex_msg[64];
                snprintf(ex_msg, sizeof(ex_msg), "%s is exhausted.", player_name(i));
                push_event_log(0xE6CC38FF, ex_msg);
            } else if (players[i].survival.stamina > 5.0f) {
                was_exhausted[i] = false;
            }

            if (players[i].survival.health <= 0.0f && !was_dead[i]) {
                was_dead[i] = true;
                char dead_msg[64];
                snprintf(dead_msg, sizeof(dead_msg), "%s perished.", player_name(i));
                push_event_log(0xE43B44FF, dead_msg);
            } else if (players[i].survival.health > 0.0f) {
                was_dead[i] = false;
            }
        }

        update_multiplayer_camera(players, &mp_cam);
        const int shared_view_owner =
            (mp_cam.left_owner >= 0) ? mp_cam.left_owner : mp_cam.primary_idx;
        camera_game_x = mp_cam.mid_x +
            (players[shared_view_owner].x - mp_cam.mid_x) * mp_cam.split_blend;
        camera_game_y = mp_cam.mid_y +
            (players[shared_view_owner].y - mp_cam.mid_y) * mp_cam.split_blend;

        communal_fire_fuel = clampf(communal_fire_fuel - roll_range_f(0.003f, 0.006f, frame ^ 0xA24BAED1u), 0.0f, MAX_STAT_CAP);
        update_fire_animation(&fire_anim, communal_fire_fuel, phase, frame, dt);

        update_rabbits(rabbits, 2, players, trees, 3, &wolf, &big_wolf, frame, dt);
        update_wolf_ai(&wolf, false, players, communal_fire_fuel,
                       trees, 3, rabbits, 2, &wolf, &big_wolf, frame, dt);
        update_wolf_ai(&big_wolf, true, players, communal_fire_fuel,
                       trees, 3, rabbits, 2, &wolf, &big_wolf, frame, dt);

        static const unsigned int skies[4] = {0xA85D3AFF,0x4C8EC4FF,0x7C4263FF,0x07101FFF};
        static const unsigned int grounds[4] = {0x425A35FF,0x386B3CFF,0x4F4932FF,0x16251DFF};
        const unsigned int sky = skies[phase];
        GRRLIB_SetBackgroundColour((sky >> 24) & 255, (sky >> 16) & 255,
                                   (sky >> 8) & 255, 255);

        const float alpha = 1.0f - expf(-CAMERA_YAW_SMOOTH_RATE * dt);
        for (int i = 0; i < MAX_PLAYERS; ++i) {
            const float yaw_delta = wrap_angle_rad(
                player_camera_target_yaw_rad[i] - player_camera_yaw_rad[i]);
            player_camera_yaw_rad[i] = wrap_angle_rad(
                player_camera_yaw_rad[i] + yaw_delta * alpha);
        }
        camera_yaw_rad = player_camera_yaw_rad[mp_cam.primary_idx];
        GRRLIB_Camera3dSettings(cosf(camera_yaw_rad) * 17.0f, 11.5f,
                                sinf(camera_yaw_rad) * 17.0f,
                                0, 1, 0, 0, 0.5f, 0);
        GRRLIB_3dMode(0.1f, 100.0f, 42.0f, false, true);
        apply_time_of_day_gx_fog(phase, sky);
        static const unsigned int ambient[4] = {
            0x70483AFF, 0x555B55FF, 0x593848FF, 0x15192AFF
        };
        GRRLIB_SetLightAmbient(blend_ambient_with_camp_tint(
            ambient[phase], communal_fire_fuel, any_torch_lit, &fire_anim));
        GRRLIB_SetLightDiff(0, (guVector){-5.0f, 10.0f, 7.0f},
                            30.0f, 1.0f, phase == 3 ? 0x7890C0FF : 0xFFF2D0FF);
        GRRLIB_SetLightDiff(1,
                            (guVector){world_x(FIRE_X), terrain_surface_z_at(FIRE_X, FIRE_Y) + 1.6f, world_z(FIRE_Y)},
                            fire_anim.radius,
                            fire_anim.intensity,
                            fire_anim.tier == 2 ? 0xFF8C32FF : 0xFF621CFF);

        for (int i = 0; i < MAX_PLAYERS; ++i) {
            if (!players[i].active) continue;
            if (players[i].pointer_valid) telemetry.ir_valid_mask |= (1u << i);
            if (players[i].motion_plus_active) telemetry.mp_active_mask |= (1u << i);
        }

        const float saved_cam_x = camera_game_x;
        const float saved_cam_y = camera_game_y;
        const float saved_yaw = camera_yaw_rad;
        const bool use_lr_split = !telemetry.split_2x2_enabled && mp_cam.split_active && mp_cam.secondary_idx >= 0;
        const int view_passes = telemetry.split_2x2_enabled ? MAX_PLAYERS : (use_lr_split ? 2 : 1);

        for (int vp = 0; vp < view_passes; ++vp) {
            int owner_idx = mp_cam.primary_idx;
            int viewport_x = 0;
            int viewport_y = 0;
            int viewport_w = 640;
            int viewport_h = 480;
            if (telemetry.split_2x2_enabled) {
                const int vx = (vp % 2) * 320;
                const int vy = (vp / 2) * 240;
                viewport_x = vx;
                viewport_y = vy;
                viewport_w = 320;
                viewport_h = 240;
                owner_idx = vp;
                camera_game_x = players[owner_idx].x;
                camera_game_y = players[owner_idx].y;
                camera_yaw_rad = player_camera_yaw_rad[owner_idx];
            } else if (use_lr_split) {
                const int div_x = (int)clampf(mp_cam.divider_x, 160.0f, 480.0f);
                if (vp == 0) {
                    viewport_x = 0;
                    viewport_w = div_x;
                    owner_idx = (mp_cam.left_owner >= 0) ? mp_cam.left_owner : mp_cam.primary_idx;
                } else {
                    viewport_x = div_x;
                    viewport_w = 640 - div_x;
                    owner_idx = (mp_cam.right_owner >= 0) ? mp_cam.right_owner : mp_cam.secondary_idx;
                }
                if (players[owner_idx].survival.health <= 0.0f) {
                    owner_idx = mp_cam.primary_idx;
                }
                camera_game_x = players[owner_idx].x;
                camera_game_y = players[owner_idx].y;
                camera_yaw_rad = player_camera_yaw_rad[owner_idx];
            } else {
                camera_yaw_rad = player_camera_yaw_rad[mp_cam.primary_idx];
            }

            GRRLIB_Camera3dSettings(cosf(camera_yaw_rad) * 17.0f, 11.5f,
                                    sinf(camera_yaw_rad) * 17.0f,
                                    0, 1, 0, 0, 0.5f, 0);
            GRRLIB_3dMode(0.1f, 100.0f, 42.0f, false, true);
            /* GRRLIB_3dMode resets GX viewport state, so apply each player's
               viewport and scissor afterwards to center that player in its frame. */
            GX_SetViewport((float)viewport_x, (float)viewport_y,
                           (float)viewport_w, (float)viewport_h, 0.0f, 1.0f);
            GX_SetScissor(viewport_x, viewport_y, viewport_w, viewport_h);
            apply_time_of_day_gx_fog(phase, sky);
            static const unsigned int ambient[4] = {
                0x70483AFF, 0x555B55FF, 0x593848FF, 0x15192AFF
            };
            GRRLIB_SetLightAmbient(blend_ambient_with_camp_tint(
                ambient[phase], communal_fire_fuel, any_torch_lit, &fire_anim));
            GRRLIB_SetLightDiff(0, (guVector){-5.0f, 10.0f, 7.0f},
                                30.0f, 1.0f, phase == 3 ? 0x7890C0FF : 0xFFF2D0FF);
            GRRLIB_SetLightDiff(1,
                                (guVector){world_x(FIRE_X), terrain_surface_z_at(FIRE_X, FIRE_Y) + 1.6f, world_z(FIRE_Y)},
                                fire_anim.radius,
                                fire_anim.intensity,
                                fire_anim.tier == 2 ? 0xFF8C32FF : 0xFF621CFF);

            draw_procedural_chunks(players[owner_idx].x, players[owner_idx].y,
                                   frame, grounds[phase], sky, &telemetry);

            draw_protection_ring(FIRE_X, FIRE_Y, communal_fire_fuel, &fire_anim, frame, &telemetry);
            for (int i = 0; i < MAX_PLAYERS; ++i) {
                draw_torch_ring(&players[i], frame, &telemetry);
            }
            draw_target(players[0].target_x, players[0].target_y);
            telemetry.drawn_draws++;
            telemetry.drawn_prims += 12;
            for (int i = 0; i < 3; ++i) {
                if (trees[i].active && trees[i].flee_timer > 0) {
                    if (--trees[i].flee_timer <= 0) trees[i].active = false;
                }
                draw_tree(&trees[i], frame, &telemetry);
            }
            for (int i = 0; i < 2; ++i) draw_rabbit(&rabbits[i], &telemetry);
            draw_wolf(&wolf, false, &telemetry);
            draw_wolf(&big_wolf, true, &telemetry);
            draw_fire(FIRE_X, FIRE_Y, terrain_surface_z_at(FIRE_X, FIRE_Y), communal_fire_fuel, &fire_anim, &telemetry);
            draw_box_counted(FIRE_X + 34.0f, FIRE_Y, terrain_surface_z_at(FIRE_X + 34.0f, FIRE_Y) + 0.35f,
                             0.78f, 0.45f, 0.42f, 0x8F6338FF, &telemetry, 12);
            for (int d = 0; d < DROP_ITEM_CAPACITY; ++d) {
                if (!dropped_items[d].active) continue;
                const float ground_z = terrain_surface_z_at(dropped_items[d].x, dropped_items[d].y);
                if (dropped_items[d].z > ground_z + 0.14f) {
                    dropped_items[d].z = fmaxf(ground_z + 0.14f, dropped_items[d].z - 0.08f);
                }
                const unsigned int drop_color = (dropped_items[d].type == 0)
                    ? 0xA66534FF
                    : (dropped_items[d].type == 1 ? 0xE88A9AFF
                        : (dropped_items[d].type == 2 ? 0x8F9AA8FF : 0xD6DCE4FF));
                draw_box_counted(dropped_items[d].x, dropped_items[d].y, dropped_items[d].z,
                                 dropped_items[d].type == 0 ? 0.66f : (dropped_items[d].type == 3 ? 0.85f : 0.42f),
                                 0.24f,
                                 dropped_items[d].type == 0 ? 0.24f : (dropped_items[d].type == 3 ? 0.16f : 0.42f),
                                 drop_color,
                                 &telemetry, 12);
            }
            for (int i = 0; i < MAX_PLAYERS; ++i) {
                if (players[i].active) {
                    draw_capsule(&players[i], frame, &telemetry);
                }
            }
        }
        camera_game_x = saved_cam_x;
        camera_game_y = saved_cam_y;
        camera_yaw_rad = saved_yaw;

        GRRLIB_2dMode();
        /* The final 3D pass leaves GX mapped to its player's half-screen.
           Restore the full framebuffer before drawing global 2D overlays. */
        GX_SetViewport(0.0f, 0.0f, SCREEN_W, SCREEN_H, 0.0f, 1.0f);
        GX_SetScissor(0, 0, (u32)SCREEN_W, (u32)SCREEN_H);
        for (int i = 0; i < MAX_PLAYERS; ++i) {
            const int overlay_driver = telemetry.split_2x2_enabled
                ? i
                : camera_driver_for_player(players, &mp_cam, i);
            if (players[i].active) {
                draw_ballistic_arc(&players[i], player_camera_yaw_rad[overlay_driver]);
            }
            if (players[i].active && players[i].pointer_valid) {
                draw_pointer(players[i].pointer_x, players[i].pointer_y);
            }
        }
        draw_projected_player_prompts(players, &mp_cam, &telemetry,
                                      trees, 3, rabbits, 2, &wolf, &big_wolf,
                                      communal_fire_fuel, frame);
        draw_bench_overlay(&players[0], bench_open, bench_recipe_idx);
        // Global HUD spans all camera views.
        draw_event_log(6.0f, 6.0f);
        draw_text("ENDLESS NIGHTS", 240.0f, 8.0f, 1.0f, 0xFFFFFFFF);

        static const char *phase_names[4] = {"DAWN","DAY","DUSK","NIGHT"};
        char day_hdr[24];
        snprintf(day_hdr, sizeof(day_hdr), "%s %d", phase_names[phase], day_count);
        draw_text(day_hdr, 486.0f, 8.0f, 1.0f, 0xFFFFFFFF);
        for (int i = 0; i < 4; ++i) {
            GRRLIB_Rectangle(490.0f + i * 14.0f, 22.0f, 10.0f, 3.0f,
                             i == phase ? 0xFFD34EFF : 0x50545CFF, true);
        }
        draw_skyrim_compass(player_camera_yaw_rad[mp_cam.primary_idx],
                            players[mp_cam.primary_idx].survival.has_compass);

        float recon_y = 40.0f;
        for (int i = 0; i < MAX_PLAYERS; ++i) {
            if (players[i].active && players[i].reconnecting) {
                char r_label[28];
                snprintf(r_label, sizeof(r_label), "RECONNECTING P%d", i + 1);
                draw_text(r_label, 6.0f, recon_y, 0.5f, 0xFFD34EFF);
                recon_y += 7.0f;
            }
        }

#if SMOKE_TEST
        draw_debug_hud(frame, smoothed_frame_ms, fps, players, &mp_cam, &telemetry, communal_fire_fuel);
#endif

        // Four persistent player panels remain visible in shared and split views.
        const float panel_width = 154.0f;
        for (int i = 0; i < MAX_PLAYERS; ++i) {
            draw_player_hud_panel(&players[i], i,
                                  6.0f + (float)i * 158.0f, 408.0f,
                                  panel_width, communal_fire_fuel);
        }

        tick_event_log();

        GRRLIB_Render();
        ++frame;
    }

    audio_shutdown(&audio);
    GRRLIB_Exit();
    return EXIT_SUCCESS;
}
