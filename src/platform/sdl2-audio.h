#ifndef BROGUE_SDL2_AUDIO_H
#define BROGUE_SDL2_AUDIO_H

#include <SDL.h>

SDL_bool startDesktopAudio(const char *dataDirectory);
void stopDesktopAudio(void);
void setDesktopAudioEnabled(SDL_bool enableMusic, SDL_bool enableSoundEffects);
void playPickupSound(void);

#endif
