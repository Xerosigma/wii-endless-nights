#include <grrlib.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <wiiuse/wpad.h>

#ifndef SMOKE_TEST
#define SMOKE_TEST 0
#endif

static const unsigned char *glyph_rows(char c) {
    static const unsigned char A[7] = {14,17,17,31,17,17,17};
    static const unsigned char D[7] = {30,17,17,17,17,17,30};
    static const unsigned char E[7] = {31,16,16,30,16,16,31};
    static const unsigned char G[7] = {14,17,16,23,17,17,14};
    static const unsigned char H[7] = {17,17,17,31,17,17,17};
    static const unsigned char I[7] = {31,4,4,4,4,4,31};
    static const unsigned char L[7] = {16,16,16,16,16,16,31};
    static const unsigned char N[7] = {17,25,21,19,17,17,17};
    static const unsigned char O[7] = {14,17,17,17,17,17,14};
    static const unsigned char S[7] = {15,16,16,14,1,1,30};
    static const unsigned char T[7] = {31,4,4,4,4,4,4};
    static const unsigned char blank[7] = {0,0,0,0,0,0,0};

    switch (c) {
        case 'A': return A;
        case 'D': return D;
        case 'E': return E;
        case 'G': return G;
        case 'H': return H;
        case 'I': return I;
        case 'L': return L;
        case 'N': return N;
        case 'O': return O;
        case 'S': return S;
        case 'T': return T;
        default: return blank;
    }
}

static void draw_text(const char *text, float x, float y, float scale, unsigned int color) {
    for (size_t i = 0; text[i] != '\0'; ++i) {
        const unsigned char *rows = glyph_rows(text[i]);
        for (int row = 0; row < 7; ++row) {
            for (int col = 0; col < 5; ++col) {
                if (rows[row] & (1u << (4 - col))) {
                    GRRLIB_Rectangle(
                        x + ((float)i * 6.0f + (float)col) * scale,
                        y + (float)row * scale,
                        scale,
                        scale,
                        color,
                        true
                    );
                }
            }
        }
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

static void move_toward(float *x, float *y, float target_x, float target_y) {
    const float speed = 3.0f;
    const float dx = target_x - *x;
    const float dy = target_y - *y;
    const float distance = sqrtf(dx * dx + dy * dy);

    if (distance <= speed) {
        *x = target_x;
        *y = target_y;
    } else if (distance > 0.0f) {
        *x += dx / distance * speed;
        *y += dy / distance * speed;
    }
}

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;

    if (GRRLIB_Init() < 0) {
        return EXIT_FAILURE;
    }

    WPAD_Init();
    WPAD_SetDataFormat(WPAD_CHAN_0, WPAD_FMT_BTNS_ACC_IR);
    WPAD_SetVRes(WPAD_CHAN_0, 640, 480);
    GRRLIB_SetBackgroundColour(7, 11, 24, 255);

    float player_x = 320.0f;
    float player_y = 370.0f;
    float target_x = player_x;
    float target_y = player_y;
    float pointer_x = 320.0f;
    float pointer_y = 240.0f;
    bool pointer_valid = false;
    unsigned int frame = 0;

    while (SYS_MainLoop()) {
        WPAD_ScanPads();
        const unsigned int buttons_down = WPAD_ButtonsDown(WPAD_CHAN_0);
        if (buttons_down & WPAD_BUTTON_HOME) {
            break;
        }

#if SMOKE_TEST
        pointer_valid = true;
        if (frame % 180 == 0) {
            const bool right = ((frame / 180) % 2) == 0;
            pointer_x = right ? 500.0f : 140.0f;
            pointer_y = right ? 380.0f : 350.0f;
            target_x = pointer_x;
            target_y = pointer_y;
        }
#else
        ir_t ir;
        WPAD_IR(WPAD_CHAN_0, &ir);
        pointer_valid = ir.valid;
        if (pointer_valid) {
            pointer_x = ir.x;
            pointer_y = ir.y;
            if (buttons_down & WPAD_BUTTON_A) {
                target_x = pointer_x;
                target_y = pointer_y;
            }
        }
#endif

        move_toward(&player_x, &player_y, target_x, target_y);

        GRRLIB_Rectangle(0, 330, 640, 150, 0x17251BFF, true);
        GRRLIB_Rectangle(276, 282, 88, 48, 0x6B3519FF, true);
        GRRLIB_Rectangle(296, 235, 48, 74, 0xFF5A16FF, true);
        GRRLIB_Rectangle(307, 217, 26, 69, 0xFFD34EFF, true);

        draw_text("HELLO", 230, 82, 6, 0xFFFFFFFF);
        draw_text("ENDLESS NIGHTS", 115, 145, 5, 0x5FF5FFFF);
        draw_target(target_x, target_y);
        draw_capsule(player_x, player_y, 0x00FFFFFF);
        if (pointer_valid) {
            draw_pointer(pointer_x, pointer_y);
        }

        GRRLIB_Render();
        ++frame;
    }

    GRRLIB_Exit();
    return EXIT_SUCCESS;
}
