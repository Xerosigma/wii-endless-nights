#include <grrlib.h>

#include <stdlib.h>
#include <string.h>
#include <wiiuse/wpad.h>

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

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;

    if (GRRLIB_Init() < 0) {
        return EXIT_FAILURE;
    }

    WPAD_Init();
    GRRLIB_SetBackgroundColour(7, 11, 24, 255);

    while (SYS_MainLoop()) {
        WPAD_ScanPads();
        if (WPAD_ButtonsDown(0) & WPAD_BUTTON_HOME) {
            break;
        }

        GRRLIB_Rectangle(0, 330, 640, 150, 0x17251BFF, true);
        GRRLIB_Rectangle(276, 282, 88, 48, 0x6B3519FF, true);
        GRRLIB_Rectangle(296, 235, 48, 74, 0xFF5A16FF, true);
        GRRLIB_Rectangle(307, 217, 26, 69, 0xFFD34EFF, true);

        draw_text("HELLO", 230, 82, 6, 0xFFFFFFFF);
        draw_text("ENDLESS NIGHTS", 115, 145, 5, 0x5FF5FFFF);

        GRRLIB_Render();
    }

    GRRLIB_Exit();
    return EXIT_SUCCESS;
}
