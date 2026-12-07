/* Host check of the DualSense controls (ps5_pad_controls.h) against Brogue.
 *
 *   make -C ps5/test     -> one line per failure, then verdict=PASS|FAIL cases=<n>
 *
 * Every key a button, a held button, a wheel slice or run mode sends in the
 * dungeon must be one Brogue acts on there.  The bindings name keys by Rogue.h's names, so this catches
 * a name Brogue no longer acts on in the dungeon, or an SDL key it never
 * receives.  A key goes through the SDL platform's eventFromKey()
 * (src/platform/sdl2-platform.c), mirrored in brogue_key() below, and then
 * reaches executeKeystroke() (src/brogue/IO.c), whose case labels
 * known_keys.sh lists in known_keys.inc.  Keys the dungeon's input loop
 * takes before executeKeystroke() are in handled_before[], with where. */
#include <stdio.h>
#include <string.h>

#include <SDL_keycode.h>

#include "ps5_pad_controls.h" /* and Rogue.h */

static const long known_keys[] = {
#include "known_keys.inc"
};

/* Taken by the dungeon's input loop (mainInputLoop/moveCursor, IO.c) before
 * executeKeystroke() sees a key. */
static const struct {
    long key;
    const char *where;
} handled_before[] = {
    { ESCAPE_KEY, "moveCursor: clears the message or the cursor" },
    { PAD_MENU_KEY, "mainInputLoop: opens actionMenu" },
};

static int cases, failures;

static void check(int ok, const char *what, const char *detail)
{
    cases++;
    if (!ok) {
        failures++;
        printf("FAIL %s: %s\n", what, detail);
    }
}

/* What eventFromKey() (sdl2-platform.c, BROGUE_PS5) gives Brogue for an SDL
 * key from the pad: the key, and whether control is held.  Characters pass
 * through as typed text. */
static long brogue_key(SDL_Keycode key, int *control)
{
    *control = 0;
    if (key == PAD_HELP_KEY)
        return BROGUE_HELP_KEY;
    if (key == PAD_MENU_KEY)
        return PAD_MENU_KEY;
    if (key >= PAD_CONTROL_KEY(0) && key < PAD_CONTROL_KEY(128)) {
        *control = 1;
        return key - PAD_CONTROL_KEY(0);
    }
    switch (key) {
    case SDLK_ESCAPE:    return ESCAPE_KEY;
    case SDLK_UP:        return UP_ARROW;
    case SDLK_DOWN:      return DOWN_ARROW;
    case SDLK_RIGHT:     return RIGHT_ARROW;
    case SDLK_LEFT:      return LEFT_ARROW;
    case SDLK_RETURN:    return RETURN_KEY;
    case SDLK_BACKSPACE: return DELETE_KEY;
    case SDLK_TAB:       return TAB_KEY;
    default:             return key;
    }
}

static void check_dungeon_key(SDL_Keycode sdl_key, const char *what)
{
    int control;
    long key = brogue_key(sdl_key, &control);
    char detail[96];
    size_t i;
    int ok = 0;

    for (i = 0; i < SDL_arraysize(known_keys); i++)
        if (known_keys[i] == key)
            ok = 1;
    for (i = 0; i < SDL_arraysize(handled_before); i++)
        if (handled_before[i].key == key)
            ok = 1;
    snprintf(detail, sizeof detail,
             "sends key %ld%s, which Brogue does not act on in the dungeon",
             key, control ? " with control" : "");
    check(ok, what, detail);
}

int main(void)
{
    static const struct wheel *const wheels[] = { &item_wheel, &rest_wheel };
    size_t i;
    int s;

    for (i = 0; i < SDL_arraysize(bindings); i++) {
        char what[64];

        if (!(bindings[i].contexts & C_MAP))
            continue;
        if (bindings[i].key) { /* 0: ps5main.c's own (L3, run mode) */
            snprintf(what, sizeof what, "%s in the dungeon",
                     button_names[bindings[i].button]);
            check_dungeon_key(bindings[i].key, what);
        }
        if (bindings[i].hold_key) {
            snprintf(what, sizeof what, "%s held in the dungeon",
                     button_names[bindings[i].button]);
            check_dungeon_key(bindings[i].hold_key, what);
        }
    }
    for (s = 0; s < (int) SDL_arraysize(run_keys); s++) {
        char what[64];

        snprintf(what, sizeof what, "run mode: direction %d", s);
        check_dungeon_key(run_keys[s], what);
    }
    for (i = 0; i < SDL_arraysize(wheels); i++)
        for (s = 0; s < wheels[i]->count; s++) {
            char what[64];

            snprintf(what, sizeof what, "%s wheel: %s", wheels[i]->title,
                     wheels[i]->slices[s].name);
            check_dungeon_key(wheels[i]->slices[s].key, what);
        }

    printf("verdict=%s cases=%d failures=%d\n", failures ? "FAIL" : "PASS",
           cases, failures);
    return failures != 0;
}
