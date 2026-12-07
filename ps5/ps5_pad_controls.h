/* ps5_pad_controls.h - what each DualSense button sends to Brogue, as data:
 * the contexts Brogue asks in, the buttons, the two wheels and the bindings
 * table.  ps5main.c draws and drives them; test/pad_keys_test.c checks them
 * on the host against Brogue's own key handling (test/Makefile).  Static
 * data: include it once per program.
 *
 * A binding names what the player wants by Brogue's own name for its key
 * (Rogue.h: EXPLORE_KEY, SEARCH_KEY, ...), never a bare letter, so it follows
 * Brogue if a key ever moves; the SDL keys (SDLK_RETURN, the arrows) are
 * what the SDL platform turns into RETURN_KEY and the rest
 * (eventFromKey, src/platform/sdl2-platform.c). */
#ifndef PS5_PAD_CONTROLS_H
#define PS5_PAD_CONTROLS_H

#include <SDL_keycode.h>

#include "Rogue.h" /* the keys, PAD_*_KEY and enum padContexts */

/* What Brogue is asking for (enum padContexts, from ps5HintContext()). */
enum {
    CONTEXT_MAP = PAD_CONTEXT_MAP, CONTEXT_CURSOR = PAD_CONTEXT_CURSOR,
    CONTEXT_AIM = PAD_CONTEXT_AIM, CONTEXT_BUTTONS = PAD_CONTEXT_BUTTONS,
    CONTEXT_ACKNOWLEDGE = PAD_CONTEXT_ACKNOWLEDGE,
    CONTEXT_TEXT = PAD_CONTEXT_TEXT, CONTEXT_DEATH = PAD_CONTEXT_DEATH,
    CONTEXT_COUNT = PAD_CONTEXT_COUNT
};

/* ---- The controls: one table ----------------------------------------------- */

/* DualSense button indices from SDL's PS5 joystick driver (btn_map in
 * src/joystick/ps5/SDL_ps5joystick.c); its axes are the two sticks, then
 * the triggers. */
enum {
    B_CROSS = 0, B_CIRCLE, B_SQUARE, B_TRIANGLE, B_TOUCHPAD, B_SHARE,
    B_OPTIONS, B_L3, B_R3, B_L1, B_R1, B_UP, B_DOWN, B_LEFT, B_RIGHT,
    B_L2, B_R2, B_COUNT
};
enum { AXIS_LX, AXIS_LY, AXIS_RX, AXIS_RY };

static const char *const button_names[B_COUNT] = {
    "Cross", "Circle", "Square", "Triangle", "Touchpad", "Create", "Options",
    "L3", "R3", "L1", "R1", "Up", "Down", "Left", "Right", "L2", "R2",
};

/* A wheel: held on its button, a slice is pointed at with a stick and done
 * when the button is let go.  Slices go clockwise from the top. */
struct slice { const char *name; SDL_Keycode key; };
struct wheel { const char *title; int count; struct slice slices[8]; };

/* What can be done with an item; each then asks which one.  The inventory
 * is at the top (naming an item is in its details there); pairs sit side by
 * side: throw and re-throw, remove and equip.  Eight slices, one for each
 * way a stick points. */
static const struct wheel item_wheel = { "Items", 8, {
    { "Inventory", INVENTORY_KEY }, { "Apply", APPLY_KEY },
    { "Throw", THROW_KEY }, { "Re-throw", RETHROW_KEY }, { "Drop", DROP_KEY },
    { "Swap gear", SWAP_KEY }, { "Remove", UNEQUIP_KEY },
    { "Equip", EQUIP_KEY },
} };
/* Letting time pass.  A side slice has room for about eleven characters
 * between the hub and the rim; longer names reach into the hub. */
static const struct wheel rest_wheel = { "Rest", 4, {
    { "Rest a turn", REST_KEY }, { "Search x5", PAD_CONTROL_KEY(SEARCH_KEY) },
    { "Rest until better", AUTO_REST_KEY }, { "Autopilot", AUTOPLAY_KEY },
} };

#define IN(context) (1u << (context))
#define C_MAP IN(CONTEXT_MAP)
#define C_CURSOR IN(CONTEXT_CURSOR)
#define C_AIM IN(CONTEXT_AIM)
#define C_POINT (C_CURSOR | C_AIM)
#define C_BUTTONS IN(CONTEXT_BUTTONS)
#define C_ACK IN(CONTEXT_ACKNOWLEDGE)
#define C_TEXT IN(CONTEXT_TEXT)
#define C_DEATH IN(CONTEXT_DEATH)
#define C_ANY (~0u)

/* Run mode (L3 turns it on and off; ps5main.c): the stick and the d-pad run
 * instead of taking a step, as shift or control with a direction does.  By
 * direction, 0 up and clockwise, as ps5main.c's direction_keys.  Brogue's
 * letters, since control with an arrow is no key it knows. */
static const SDL_Keycode run_keys[8] = {
    PAD_CONTROL_KEY(UP_KEY), PAD_CONTROL_KEY(UPRIGHT_KEY),
    PAD_CONTROL_KEY(RIGHT_KEY), PAD_CONTROL_KEY(DOWNRIGHT_KEY),
    PAD_CONTROL_KEY(DOWN_KEY), PAD_CONTROL_KEY(DOWNLEFT_KEY),
    PAD_CONTROL_KEY(LEFT_KEY), PAD_CONTROL_KEY(UPLEFT_KEY),
};

/* What a button does, for what Brogue is asking.  The first row with the
 * button and the context is the one: the button sends `key` (on a tap, if
 * the row has a wheel), the hint bar shows `hint` (under `badge`, or the
 * button's name), and the controls page (R3) shows `help` for the dungeon's
 * rows.  The bar lists a context's hints in the order of this table.  A row
 * with a `hold_key` sends it instead once the button has been held for
 * WHEEL_HOLD_MS, and `key` only if it is let go sooner.  A `key` of 0 is a
 * button ps5main.c handles itself (L3, run mode). */
struct binding {
    int button;
    unsigned contexts;
    SDL_Keycode key;
    const char *hint;
    const char *help;
    const struct wheel *wheel;
    const char *badge;
    SDL_Keycode hold_key;
};

static const struct binding bindings[] = {
    /* The dungeon.  Face buttons act on the world around you; L2 is your
     * items, R2 time passing, L1 and R1 the stairs, Options the game. */
    { B_CROSS,    C_MAP, SDLK_RETURN, "Look",
      "look at a place; again to travel there" },
    { B_SQUARE,   C_MAP, EXPLORE_KEY, "Explore",
      "explore until something comes up; hold: fast",
      NULL, NULL, PAD_CONTROL_KEY(EXPLORE_KEY) },
    { B_TRIANGLE, C_MAP, SEARCH_KEY, "Search", "search for secrets (hold: keep on)" },
    { B_L2,       C_MAP, INVENTORY_KEY, "Inventory", "the item wheel; let go: your inventory",
      &item_wheel },
    { B_R2,       C_MAP, REST_KEY, "Rest", "rest a turn; hold: the rest wheel",
      &rest_wheel },
    { B_L1,       C_MAP, ASCEND_KEY, "Stairs", "stairs up; hold: lock the stick to diagonals",
      NULL, "L1 R1" },
    { B_R1,       C_MAP, DESCEND_KEY, NULL, "travel to the stairs down" },
    /* The hint is the mode, "Run: on" or "Run: off" (ps5main.c). */
    { B_L3,       C_MAP, 0, "Run: off",
      "run mode on/off: the stick and D-pad run" },
    { B_OPTIONS,  C_MAP, PAD_MENU_KEY, "Menu",
      "the game: save, quit, settings, feats" },
    { B_TOUCHPAD, C_MAP, MESSAGE_ARCHIVE_KEY, NULL, "the messages so far" },
    { B_R3,       C_MAP | C_CURSOR, PAD_HELP_KEY, "Help", "these controls" },
    { B_CIRCLE,   C_MAP, SDLK_ESCAPE, NULL, "stop; clear a message" },
    /* Looking and aiming: the stick or the d-pad moves the cursor. */
    { B_UP,       C_CURSOR, SDLK_UP, "Move cursor", NULL, NULL, "D-pad" },
    { B_UP,       C_AIM, SDLK_UP, "Aim", NULL, NULL, "D-pad" },
    { B_CROSS,    C_CURSOR, SDLK_RETURN, "Go here" },
    { B_CROSS,    C_AIM, SDLK_RETURN, "Confirm" },
    { B_TRIANGLE, C_CURSOR, SDLK_TAB, "Next thing" },
    { B_TRIANGLE, C_AIM, SDLK_TAB, "Next target" },
    { B_CIRCLE,   C_POINT, SDLK_ESCAPE, "Cancel" },
    { B_L1,       C_POINT, ASCEND_KEY },
    { B_R1,       C_POINT, DESCEND_KEY },
    /* Menus and dialogs. */
    { B_UP,       C_BUTTONS, SDLK_UP, "Choose", NULL, NULL, "D-pad" },
    { B_CROSS,    C_BUTTONS, SDLK_RETURN, "Select" },
    { B_CIRCLE,   C_BUTTONS, SDLK_ESCAPE, "Back" },
    /* A message to dismiss; a line of text typed without the keyboard. */
    { B_CROSS,    C_ACK, SDLK_RETURN, "Continue" },
    { B_CROSS,    C_TEXT, SDLK_RETURN, "Done" },
    /* "You die...": the pack once more, then on. */
    { B_TRIANGLE, C_DEATH, INVENTORY_KEY, "Inventory" },
    { B_CROSS,    C_DEATH, ACKNOWLEDGE_KEY, "Continue" },
    { B_CIRCLE,   C_TEXT, SDLK_ESCAPE, "Cancel" },
    /* The d-pad moves whatever there is to move; Cross and Circle are
     * Return and Escape everywhere else. */
    { B_UP,       C_MAP | C_POINT | C_BUTTONS, SDLK_UP },
    { B_DOWN,     C_MAP | C_POINT | C_BUTTONS, SDLK_DOWN },
    { B_LEFT,     C_MAP | C_POINT | C_BUTTONS, SDLK_LEFT },
    { B_RIGHT,    C_MAP | C_POINT | C_BUTTONS, SDLK_RIGHT },
    { B_CROSS,    C_ANY, SDLK_RETURN },
    { B_CIRCLE,   C_ANY, SDLK_ESCAPE },
};

#endif
