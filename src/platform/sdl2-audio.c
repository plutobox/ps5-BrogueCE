#include <stdio.h>
#include "sdl2-audio.h"

typedef struct {
    Uint8 *data;
    Uint32 length;
    Uint32 position;
} Clip;

static const SDL_AudioSpec output = {
    .freq = 44100, .format = AUDIO_S16SYS, .channels = 2, .samples = 1024,
};
static SDL_AudioDeviceID device;
static Clip music, pickup;
static SDL_bool musicOn = SDL_TRUE, soundEffectsOn = SDL_TRUE;

static void loadClip(Clip *clip, const char *directory, const char *name) {
    char path[4096];
    int length = snprintf(path, sizeof(path), "%s/assets/audio/%s", directory, name);
    if (length < 0 || (size_t) length >= sizeof(path)) return;

    SDL_AudioSpec source;
    Uint8 *wav;
    Uint32 size;
    if (!SDL_LoadWAV(path, &source, &wav, &size)) return;

    SDL_AudioCVT convert;
    if (SDL_BuildAudioCVT(&convert, source.format, source.channels, source.freq,
                         output.format, output.channels, output.freq) >= 0
        && size > 0 && size <= SDL_MAX_SINT32 / (unsigned) convert.len_mult) {
        convert.len = (int) size;
        convert.buf = SDL_malloc((size_t) size * convert.len_mult);
        if (convert.buf) {
            SDL_memcpy(convert.buf, wav, size);
            if (SDL_ConvertAudio(&convert) == 0 && convert.len_cvt > 0) {
                clip->data = convert.buf;
                clip->length = convert.len_cvt;
                clip->position = clip->length;
            } else {
                SDL_free(convert.buf);
            }
        }
    }
    SDL_FreeWAV(wav);
}

static void mixAudio(void *userdata, Uint8 *stream, int length) {
    SDL_memset(stream, 0, length);
    if (musicOn && music.length) {
        for (int offset = 0; offset < length;) {
            Uint32 count = SDL_min((Uint32) (length - offset), music.length - music.position);
            SDL_MixAudioFormat(stream + offset, music.data + music.position,
                               output.format, count, SDL_MIX_MAXVOLUME / 3);
            offset += count;
            music.position = (music.position + count) % music.length;
        }
    }
    if (pickup.position < pickup.length) {
        Uint32 count = SDL_min((Uint32) length, pickup.length - pickup.position);
        SDL_MixAudioFormat(stream, pickup.data + pickup.position, output.format, count, SDL_MIX_MAXVOLUME / 2);
        pickup.position += count;
    }
}

SDL_bool startDesktopAudio(const char *dataDirectory) {
    loadClip(&music, dataDirectory, "bkg_intro.wav");
    loadClip(&pickup, dataDirectory, "act_pickup.wav");
    if (!music.length && !pickup.length) return SDL_FALSE;
    if (SDL_InitSubSystem(SDL_INIT_AUDIO) == 0) {
        SDL_AudioSpec spec = output;
        spec.callback = mixAudio;
        device = SDL_OpenAudioDevice(NULL, 0, &spec, NULL, 0);
        if (device) {
            music.position = 0;
            SDL_PauseAudioDevice(device, 0);
            return SDL_TRUE;
        }
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
    }
    stopDesktopAudio();
    return SDL_FALSE;
}

void stopDesktopAudio(void) {
    if (device) {
        SDL_CloseAudioDevice(device);
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        device = 0;
    }
    SDL_free(music.data);
    SDL_free(pickup.data);
    music = (Clip) {0};
    pickup = (Clip) {0};
}

void setDesktopAudioEnabled(SDL_bool enableMusic, SDL_bool enableSoundEffects) {
    if (device) SDL_LockAudioDevice(device);
    musicOn = enableMusic;
    soundEffectsOn = enableSoundEffects;
    if (!soundEffectsOn) pickup.position = pickup.length;
    if (device) SDL_UnlockAudioDevice(device);
}

void playPickupSound(void) {
    if (device) {
        SDL_LockAudioDevice(device);
        if (soundEffectsOn) pickup.position = 0;
        SDL_UnlockAudioDevice(device);
    }
}
