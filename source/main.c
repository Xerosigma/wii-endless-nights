#include <grrlib.h>

#include <math.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wiiuse/wpad.h>

#ifndef SMOKE_TEST
#define SMOKE_TEST 0
#endif

#define SCREEN_W 640.0f
#define SCREEN_H 480.0f
#define GROUND_TOP 220.0f
#define CHUNK_SIZE 224.0f
#define CHUNK_RADIUS 2

static float camera_game_x = 320.0f;
static float camera_game_y = 350.0f;
static int camera_yaw_step = 1;

typedef struct {
    float x;
    float y;
    bool active;
} Entity;

typedef struct {
    float health;
    float stamina;
    float fire_fuel;
    int wood;
    int meat;
    int selected;
} Survival;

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
        const unsigned char *rows = glyph_rows(text[i]);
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

static void move_away(float *x, float *y, float danger_x, float danger_y, float speed) {
    const float dx = *x - danger_x;
    const float dy = *y - danger_y;
    const float distance = sqrtf(dx * dx + dy * dy);
    if (distance > 0.0f) {
        *x += dx / distance * speed;
        *y += dy / distance * speed;
    }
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

static void draw_capsule(float x, float y, unsigned int color) {
    const float wx = world_x(x);
    const float wz = world_z(y);
    GRRLIB_ObjectView(wx, 0.65f, wz, 0, 0, 0, 1, 1, 1);
    GRRLIB_DrawCylinder(0.28f, 0.8f, 12, true, color);
    GRRLIB_ObjectView(wx, 1.45f, wz, 0, 0, 0, 1, 1, 1);
    GRRLIB_DrawSphere(0.28f, 8, 8, true, color);
}

static void draw_target(float x, float y) {
    draw_box(x, y, 0.035f, 0.7f, 0.05f, 0.7f, 0xFFD34EFF);
}

static void draw_pointer(float x, float y) {
    GRRLIB_Rectangle(x - 8, y - 1, 17, 3, 0xFFFFFFFF, true);
    GRRLIB_Rectangle(x - 1, y - 8, 3, 17, 0xFFFFFFFF, true);
}

static void draw_tree(const Entity *tree) {
    const float wx = world_x(tree->x);
    const float wz = world_z(tree->y);
    if (!tree->active) {
        GRRLIB_ObjectView(wx, 0.16f, wz, 0, 0, 0, 1, 1, 1);
        GRRLIB_DrawCylinder(0.26f, 0.3f, 10, true, 0x75401FFF);
        return;
    }
    GRRLIB_ObjectView(wx, 1.5f, wz, 0, 0, 0, 1, 1, 1);
    GRRLIB_DrawCylinder(0.30f, 3.0f, 10, true, 0x75401FFF);
    GRRLIB_ObjectView(wx, 3.6f, wz, 0, 0, 0, 1.25f, 1.05f, 1.25f);
    GRRLIB_DrawSphere(1.15f, 8, 8, true, 0x318C49FF);
}

static void draw_rabbit(const Entity *rabbit) {
    if (!rabbit->active) return;
    draw_box(rabbit->x, rabbit->y, 0.24f, 0.42f, 0.38f, 0.55f, 0x8B5A2BFF);
    draw_box(rabbit->x - 4, rabbit->y - 2, 0.62f, 0.10f, 0.42f, 0.10f, 0x8B5A2BFF);
    draw_box(rabbit->x + 4, rabbit->y - 2, 0.62f, 0.10f, 0.42f, 0.10f, 0x8B5A2BFF);
}

static void draw_wolf(const Entity *wolf, bool big) {
    if (!wolf->active) return;
    const float scale = big ? 1.45f : 1.0f;
    draw_box(wolf->x, wolf->y, 0.38f * scale,
             0.95f * scale, 0.58f * scale, 1.35f * scale,
             big ? 0x30343BFF : 0x777D85FF);
    draw_box(wolf->x, wolf->y - 18, 0.48f * scale,
             0.62f * scale, 0.55f * scale, 0.55f * scale,
             big ? 0x30343BFF : 0x777D85FF);
}

static void draw_fire(float x, float y, float fuel) {
    draw_box(x, y, 0.10f, 1.2f, 0.18f, 0.28f, 0x6B3519FF);
    draw_box(x, y, 0.10f, 0.28f, 0.18f, 1.2f, 0x6B3519FF);
    if (fuel > 0.0f) {
        GRRLIB_ObjectView(world_x(x), 0.62f, world_z(y), 0, 0, 0, 1, 1, 1);
        GRRLIB_DrawCone(0.42f, 1.15f, 12, true, 0xFF5A16FF);
        GRRLIB_ObjectView(world_x(x), 0.70f, world_z(y), 0, 0, 0, 1, 1, 1);
        GRRLIB_DrawCone(0.22f, 0.78f, 10, true, 0xFFD34EFF);
    }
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

static void draw_procedural_chunks(float player_x, float player_y,
                                   unsigned int frame, unsigned int ground_color) {
    const int center_x = (int)floorf(player_x / CHUNK_SIZE);
    const int center_y = (int)floorf(player_y / CHUNK_SIZE);

    for (int cy = center_y - CHUNK_RADIUS; cy <= center_y + CHUNK_RADIUS; ++cy) {
        for (int cx = center_x - CHUNK_RADIUS; cx <= center_x + CHUNK_RADIUS; ++cx) {
            const float origin_x = (float)cx * CHUNK_SIZE;
            const float origin_y = (float)cy * CHUNK_SIZE;
            draw_box(origin_x + CHUNK_SIZE * 0.5f, origin_y + CHUNK_SIZE * 0.5f,
                     -0.35f, 8.02f, 0.5f, 8.02f, ground_color);

            for (uint32_t slot = 0; slot < 3; ++slot) {
                Entity tree = {
                    origin_x + 24.0f + hash_unit(cx, cy, slot * 2u) * (CHUNK_SIZE - 48.0f),
                    origin_y + 24.0f + hash_unit(cx, cy, slot * 2u + 1u) * (CHUNK_SIZE - 48.0f),
                    true
                };
                draw_tree(&tree);
            }

            if ((chunk_hash(cx, cy, 20u) & 1u) == 0u) {
                Entity rabbit = {
                    origin_x + 30.0f + hash_unit(cx, cy, 21u) * (CHUNK_SIZE - 60.0f)
                        + sinf((float)frame * 0.025f + (float)cx) * 12.0f,
                    origin_y + 30.0f + hash_unit(cx, cy, 22u) * (CHUNK_SIZE - 60.0f),
                    true
                };
                draw_rabbit(&rabbit);
            }

            if ((chunk_hash(cx, cy, 30u) % 7u) == 0u) {
                Entity roaming_wolf = {
                    origin_x + 36.0f + hash_unit(cx, cy, 31u) * (CHUNK_SIZE - 72.0f),
                    origin_y + 36.0f + hash_unit(cx, cy, 32u) * (CHUNK_SIZE - 72.0f),
                    true
                };
                draw_wolf(&roaming_wolf, false);
            }
        }
    }
}

static void draw_bar(float x, float y, float width, float value, unsigned int color) {
    GRRLIB_Rectangle(x, y, width, 8, 0x15181FFF, true);
    GRRLIB_Rectangle(x + 1, y + 1, (width - 2.0f) * clampf(value, 0.0f, 100.0f) / 100.0f,
                     6, color, true);
}

static void interact(float px, float py, Entity *trees, int tree_count,
                     Entity *rabbits, int rabbit_count, Entity *wolf, Entity *big_wolf,
                     Survival *survival) {
    for (int i = 0; i < tree_count; ++i) {
        if (trees[i].active && distance_between(px, py, trees[i].x, trees[i].y) < 50.0f) {
            trees[i].active = false;
            survival->wood += 2;
            return;
        }
    }
    for (int i = 0; i < rabbit_count; ++i) {
        if (rabbits[i].active && distance_between(px, py, rabbits[i].x, rabbits[i].y) < 45.0f) {
            rabbits[i].active = false;
            survival->meat += 1;
            return;
        }
    }
    if (wolf->active && distance_between(px, py, wolf->x, wolf->y) < 48.0f) {
        wolf->active = false;
        survival->meat += 2;
        return;
    }
    if (big_wolf->active && distance_between(px, py, big_wolf->x, big_wolf->y) < 52.0f) {
        big_wolf->active = false;
        survival->meat += 3;
        return;
    }
    if (distance_between(px, py, 320.0f, 305.0f) < 75.0f &&
        survival->selected == 0 && survival->wood > 0) {
        --survival->wood;
        survival->fire_fuel = clampf(survival->fire_fuel + 35.0f, 0.0f, 100.0f);
    }
}

static void update_wolf(Entity *wolf, float px, float py, float speed,
                        Survival *survival, unsigned int frame) {
    if (!wolf->active) return;
    const float fire_distance = distance_between(wolf->x, wolf->y, 320.0f, 305.0f);
    if (survival->fire_fuel > 0.0f && fire_distance < 125.0f) {
        move_away(&wolf->x, &wolf->y, 320.0f, 305.0f, speed);
    } else {
        move_toward(&wolf->x, &wolf->y, px, py, speed);
    }
    wolf->x = clampf(wolf->x, 15.0f, SCREEN_W - 15.0f);
    wolf->y = clampf(wolf->y, GROUND_TOP + 15.0f, SCREEN_H - 15.0f);
    if (distance_between(wolf->x, wolf->y, px, py) < 27.0f && frame % 30 == 0) {
        survival->health = clampf(survival->health - 5.0f, 0.0f, 100.0f);
    }
}

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;

    if (GRRLIB_Init() < 0) return EXIT_FAILURE;

    WPAD_Init();
    WPAD_SetDataFormat(WPAD_CHAN_0, WPAD_FMT_BTNS_ACC_IR);
    WPAD_SetVRes(WPAD_CHAN_0, 640, 480);

    float player_x = 320.0f;
    float player_y = 390.0f;
    float target_x = player_x;
    float target_y = player_y;
    float pointer_x = 320.0f;
    float pointer_y = 240.0f;
    bool pointer_valid = false;
    unsigned int frame = 0;
    Survival survival = {100.0f, 100.0f, 20.0f, 0, 0, 0};
    Entity trees[3] = {{105,330,true}, {515,315,true}, {185,420,true}};
    Entity rabbits[2] = {{455,410,true}, {245,350,true}};
    Entity wolf = {585,400,true};
    Entity big_wolf = {45,260,false};
    float rabbit_direction = 1.0f;

    while (SYS_MainLoop()) {
        WPAD_ScanPads();
        unsigned int buttons_down = WPAD_ButtonsDown(WPAD_CHAN_0);
        if (buttons_down & WPAD_BUTTON_HOME) break;

        const unsigned int phase_frames = SMOKE_TEST ? 180 : 900;
        const int phase = (frame / phase_frames) % 4;
        big_wolf.active = phase == 3 && survival.health > 0.0f;

#if SMOKE_TEST
        pointer_valid = true;
        pointer_x = 530.0f;
        pointer_y = 300.0f;
        if (frame == 0) {
            target_x = player_x + 10000.0f;
            target_y = player_y;
        }
        camera_yaw_step = (int)((frame / 105u) % 8u);
#else
        ir_t ir;
        WPAD_IR(WPAD_CHAN_0, &ir);
        pointer_valid = ir.valid;
        if (pointer_valid) {
            pointer_x = ir.x;
            pointer_y = ir.y;
            if (buttons_down & WPAD_BUTTON_A) {
                const float pointer_dx = pointer_x - SCREEN_W * 0.5f;
                const float pointer_dy = pointer_y - 300.0f;
                const float yaw = (float)camera_yaw_step * 45.0f * 0.0174532925f;
                target_x = camera_game_x + pointer_dx * cosf(yaw) + pointer_dy * sinf(yaw);
                target_y = camera_game_y - pointer_dx * sinf(yaw) + pointer_dy * cosf(yaw);
            }
        }
        if (buttons_down & WPAD_BUTTON_PLUS) {
            camera_yaw_step = (camera_yaw_step + 1) & 7;
        }
        if (buttons_down & WPAD_BUTTON_MINUS) {
            camera_yaw_step = (camera_yaw_step + 7) & 7;
        }
        if (buttons_down & (WPAD_BUTTON_1 | WPAD_BUTTON_2)) {
            survival.selected = 1 - survival.selected;
        }
        if (buttons_down & WPAD_BUTTON_B) {
            interact(player_x, player_y, trees, 3, rabbits, 2, &wolf, &big_wolf, &survival);
        }
        if ((buttons_down & WPAD_BUTTON_UP) && survival.selected == 1 && survival.meat > 0) {
            --survival.meat;
            survival.stamina = clampf(survival.stamina + 35.0f, 0.0f, 100.0f);
        }
        if (buttons_down & WPAD_BUTTON_DOWN) {
            if (survival.selected == 0 && survival.wood > 0) --survival.wood;
            if (survival.selected == 1 && survival.meat > 0) --survival.meat;
        }
#endif

        const bool moving = move_toward(&player_x, &player_y, target_x, target_y,
                                        survival.stamina > 0.0f ? 2.5f : 1.0f);
        if (moving) survival.stamina = clampf(survival.stamina - 0.025f, 0.0f, 100.0f);
        else survival.stamina = clampf(survival.stamina + 0.012f, 0.0f, 100.0f);
        camera_game_x = player_x;
        camera_game_y = player_y;

        survival.fire_fuel = clampf(survival.fire_fuel - 0.004f, 0.0f, 100.0f);
        if (survival.fire_fuel > 0.0f &&
            distance_between(player_x, player_y, 320.0f, 305.0f) < 90.0f) {
            survival.health = clampf(survival.health + 0.025f, 0.0f, 100.0f);
        }

        rabbits[0].x += rabbit_direction * 0.35f;
        rabbits[1].x -= rabbit_direction * 0.25f;
        if (rabbits[0].x > 525.0f || rabbits[0].x < 405.0f) rabbit_direction *= -1.0f;

        update_wolf(&wolf, player_x, player_y, 0.45f, &survival, frame);
        update_wolf(&big_wolf, player_x, player_y, 0.7f, &survival, frame);

        static const unsigned int skies[4] = {0xA85D3AFF,0x4C8EC4FF,0x7C4263FF,0x07101FFF};
        static const unsigned int grounds[4] = {0x425A35FF,0x386B3CFF,0x4F4932FF,0x16251DFF};
        const unsigned int sky = skies[phase];
        GRRLIB_SetBackgroundColour((sky >> 24) & 255, (sky >> 16) & 255,
                                   (sky >> 8) & 255, 255);

        const float camera_angle = (float)camera_yaw_step * 45.0f * 0.0174532925f;
        GRRLIB_Camera3dSettings(cosf(camera_angle) * 17.0f, 11.5f,
                                sinf(camera_angle) * 17.0f,
                                0, 1, 0, 0, 0.5f, 0);
        GRRLIB_3dMode(0.1f, 100.0f, 42.0f, false, true);
        static const unsigned int ambient[4] = {
            0x70483AFF, 0x555B55FF, 0x593848FF, 0x15192AFF
        };
        GRRLIB_SetLightAmbient(ambient[phase]);
        GRRLIB_SetLightDiff(0, (guVector){-5.0f, 10.0f, 7.0f},
                            30.0f, 1.0f, phase == 3 ? 0x7890C0FF : 0xFFF2D0FF);
        GRRLIB_SetLightDiff(1, (guVector){0.0f, 2.0f, world_z(305.0f)},
                            8.0f, survival.fire_fuel / 100.0f, 0xFF7A24FF);

        draw_procedural_chunks(player_x, player_y, frame, grounds[phase]);

        draw_target(target_x, target_y);
        for (int i = 0; i < 3; ++i) draw_tree(&trees[i]);
        for (int i = 0; i < 2; ++i) draw_rabbit(&rabbits[i]);
        draw_wolf(&wolf, false);
        draw_wolf(&big_wolf, true);
        draw_fire(320.0f, 305.0f, survival.fire_fuel);
        draw_capsule(player_x, player_y, 0x00FFFFFF);

        GRRLIB_2dMode();
        if (pointer_valid) draw_pointer(pointer_x, pointer_y);
        draw_text("ENDLESS NIGHTS", 12, 12, 2, 0xFFFFFFFF);
        draw_bar(12, 40, 120, survival.health, 0xE43B44FF);
        draw_bar(12, 53, 120, survival.stamina, 0xE6CC38FF);
        draw_bar(12, 66, 120, survival.fire_fuel, 0xFF7A1AFF);

        static const char *phase_names[4] = {"DAWN","DAY","DUSK","NIGHT"};
        draw_text(phase_names[phase], 270, 15, 3, 0xFFFFFFFF);
        for (int i = 0; i < 4; ++i) {
            GRRLIB_Rectangle(270 + i * 26, 43, 20, 5, i == phase ? 0xFFD34EFF : 0x50545CFF, true);
        }

        char inventory[24];
        snprintf(inventory, sizeof(inventory), "WOOD %d", survival.wood);
        draw_text(inventory, 470, 15, 2, survival.selected == 0 ? 0xFFD34EFF : 0xFFFFFFFF);
        snprintf(inventory, sizeof(inventory), "MEAT %d", survival.meat);
        draw_text(inventory, 470, 35, 2, survival.selected == 1 ? 0xFFD34EFF : 0xFFFFFFFF);

        GRRLIB_Render();
        ++frame;
    }

    GRRLIB_Exit();
    return EXIT_SUCCESS;
}
