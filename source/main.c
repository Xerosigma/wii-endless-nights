#include <grrlib.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wiiuse/wpad.h>

#ifndef SMOKE_TEST
#define SMOKE_TEST 0
#endif

#define SCREEN_W 640.0f
#define SCREEN_H 480.0f
#define GROUND_TOP 220.0f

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

static void draw_capsule(float x, float y, unsigned int color) {
    GRRLIB_Rectangle(x - 12, y - 18, 24, 36, color, true);
    GRRLIB_Rectangle(x - 9, y - 22, 18, 4, color, true);
    GRRLIB_Rectangle(x - 9, y + 18, 18, 4, color, true);
}

static void draw_target(float x, float y) {
    const unsigned int color = 0xFFD34EFF;
    GRRLIB_Rectangle(x - 12, y - 12, 8, 2, color, true);
    GRRLIB_Rectangle(x - 12, y - 12, 2, 8, color, true);
    GRRLIB_Rectangle(x + 4, y - 12, 8, 2, color, true);
    GRRLIB_Rectangle(x + 10, y - 12, 2, 8, color, true);
    GRRLIB_Rectangle(x - 12, y + 10, 8, 2, color, true);
    GRRLIB_Rectangle(x - 12, y + 4, 2, 8, color, true);
    GRRLIB_Rectangle(x + 4, y + 10, 8, 2, color, true);
    GRRLIB_Rectangle(x + 10, y + 4, 2, 8, color, true);
}

static void draw_pointer(float x, float y) {
    GRRLIB_Rectangle(x - 8, y - 1, 17, 3, 0xFFFFFFFF, true);
    GRRLIB_Rectangle(x - 1, y - 8, 3, 17, 0xFFFFFFFF, true);
}

static void draw_tree(const Entity *tree) {
    if (!tree->active) {
        GRRLIB_Rectangle(tree->x - 9, tree->y + 9, 18, 8, 0x75401FFF, true);
        return;
    }
    GRRLIB_Rectangle(tree->x - 8, tree->y - 7, 16, 32, 0x75401FFF, true);
    GRRLIB_Rectangle(tree->x - 24, tree->y - 35, 48, 30, 0x28733CFF, true);
    GRRLIB_Rectangle(tree->x - 18, tree->y - 45, 36, 12, 0x318C49FF, true);
}

static void draw_rabbit(const Entity *rabbit) {
    if (!rabbit->active) return;
    GRRLIB_Rectangle(rabbit->x - 7, rabbit->y - 6, 14, 12, 0x8B5A2BFF, true);
    GRRLIB_Rectangle(rabbit->x - 5, rabbit->y - 13, 3, 8, 0x8B5A2BFF, true);
    GRRLIB_Rectangle(rabbit->x + 2, rabbit->y - 13, 3, 8, 0x8B5A2BFF, true);
}

static void draw_wolf(const Entity *wolf, bool big) {
    if (!wolf->active) return;
    const float width = big ? 40.0f : 28.0f;
    const float height = big ? 22.0f : 16.0f;
    GRRLIB_Rectangle(wolf->x - width * 0.5f, wolf->y - height * 0.5f,
                     width, height, big ? 0x30343BFF : 0x777D85FF, true);
}

static void draw_fire(float x, float y, float fuel) {
    const float glow = 35.0f + fuel * 0.6f;
    const unsigned int alpha = (unsigned int)(35.0f + fuel * 0.8f);
    GRRLIB_Rectangle(x - glow, y - glow, glow * 2.0f, glow * 2.0f,
                     0xFF8A0000 | (alpha > 115 ? 115 : alpha), true);
    GRRLIB_Rectangle(x - 22, y + 13, 44, 7, 0x6B3519FF, true);
    if (fuel > 0.0f) {
        GRRLIB_Rectangle(x - 13, y - 18, 26, 34, 0xFF5A16FF, true);
        GRRLIB_Rectangle(x - 7, y - 29, 14, 31, 0xFFD34EFF, true);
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
        if (frame % 120 == 0) {
            const bool right = ((frame / 120) % 2) == 0;
            pointer_x = right ? 500.0f : 140.0f;
            pointer_y = right ? 400.0f : 350.0f;
            target_x = pointer_x;
            target_y = pointer_y;
        }
        if (frame == 30) {
            player_x = trees[0].x; player_y = trees[0].y;
            interact(player_x, player_y, trees, 3, rabbits, 2, &wolf, &big_wolf, &survival);
        }
        if (frame == 60) {
            player_x = 320.0f; player_y = 330.0f;
            interact(player_x, player_y, trees, 3, rabbits, 2, &wolf, &big_wolf, &survival);
        }
        if (frame == 90) {
            player_x = rabbits[0].x; player_y = rabbits[0].y;
            interact(player_x, player_y, trees, 3, rabbits, 2, &wolf, &big_wolf, &survival);
            survival.selected = 1;
        }
        if (frame == 110 && survival.meat > 0) {
            --survival.meat;
            survival.stamina = clampf(survival.stamina + 35.0f, 0.0f, 100.0f);
        }
#else
        ir_t ir;
        WPAD_IR(WPAD_CHAN_0, &ir);
        pointer_valid = ir.valid;
        if (pointer_valid) {
            pointer_x = ir.x;
            pointer_y = ir.y;
            if (buttons_down & WPAD_BUTTON_A) {
                target_x = clampf(pointer_x, 15.0f, SCREEN_W - 15.0f);
                target_y = clampf(pointer_y, GROUND_TOP + 15.0f, SCREEN_H - 15.0f);
            }
        }
        if (buttons_down & (WPAD_BUTTON_LEFT | WPAD_BUTTON_RIGHT)) {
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
        GRRLIB_Rectangle(0, GROUND_TOP, SCREEN_W, SCREEN_H - GROUND_TOP, grounds[phase], true);

        for (int i = 0; i < 3; ++i) draw_tree(&trees[i]);
        for (int i = 0; i < 2; ++i) draw_rabbit(&rabbits[i]);
        draw_wolf(&wolf, false);
        draw_wolf(&big_wolf, true);
        draw_fire(320.0f, 305.0f, survival.fire_fuel);
        draw_target(target_x, target_y);
        draw_capsule(player_x, player_y, 0x00FFFFFF);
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
