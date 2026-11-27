#define SDL_MAIN_HANDLED
#include <stdio.h>
#include "sdl2-audio.h"

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    SDL_SetMainReady();
    SDL_setenv("SDL_AUDIODRIVER", "dummy", 1);
    for (int attempt = 0; attempt < 2; ++attempt) {
        if (!startDesktopAudio(argv[1])) {
            fprintf(stderr, "Desktop audio failed: %s\n", SDL_GetError());
            return 1;
        }
        playPickupSound();
        SDL_Delay(100);
        stopDesktopAudio();
    }
    return 0;
}
