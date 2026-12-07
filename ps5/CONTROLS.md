# Brogue on PS5: controls

Every control in the PS5 port, with a DualSense. Everything here comes from
the controls table in `ps5/ps5main.c` (`bindings[]`, `item_wheel`,
`rest_wheel`) and from the PS5 changes to the game's screens. If you change a
control there, change it here too.

Brogue shows a **hint bar** along the bottom of the screen: it lists the
buttons that work on the current screen. **R3** opens the full controls page
at almost any time. A new game reminds you of this with the message
*"Press R3 for the controls at any time."*

## Title screen

The title screen is a menu, and its hint bar reads:

> **D-pad** Choose · **✕** Select · **○** Back

| Button | Does |
| --- | --- |
| D-pad up / down, or the left stick | move between the buttons. The stick moves in four directions only in menus. |
| D-pad left / right | move within the row of buttons |
| ✕ Cross | press the highlighted button. **New Game** is highlighted when the screen opens, so Cross starts a game at once. |
| ○ Circle | close an open side menu |

The menu, top to bottom:

- **New Game**
- **Play ▸** opens a side menu: *New Seeded Game*, *Load Game*, *Change Variant*, *Change Mode*
- **View ▸** opens a side menu: *View Recording*, *High Scores*, *Game Stats*
- **Quit**

If you need to type something (a seed, or a name for an item), the PS5's
own on-screen keyboard opens. Its hint bar reads **✕** Done · **○** Cancel.

## In the dungeon

Hint bar:

> **✕** Look · **□** Explore · **△** Search · **L2** Inventory · **R2** Rest ·
> **L1 R1** Stairs · **L3** Run: off · **Options** Menu · **R3** Help

The **L3** hint shows run mode: **Run: off**, or **Run: on** in amber.

| Button | Tap | Hold |
| --- | --- | --- |
| Left stick | move or attack in any of 8 directions (run mode: run) | keep walking |
| D-pad | move or attack (up, down, left, right) (run mode: run) | keep walking |
| ✕ Cross | look at a place; press again to travel there | |
| □ Square | explore until something comes up | explore without animating (fast forward) |
| △ Triangle | search for secrets | keep searching |
| ○ Circle | stop; clear a message | |
| L2 | open your inventory | open the **item wheel** (below) |
| R2 | rest one turn | open the **rest wheel** (below) |
| L1 | travel to the stairs up | limit the left stick to diagonals (below) |
| R1 | travel to the stairs down | |
| Options | open the game menu (below) | |
| Touchpad (press) | show the messages so far | |
| R3 (press) | open the controls page | |
| Right stick | does nothing on its own; it chooses on the wheels | |
| L3 (press) | run mode on/off (below) | |
| Create | not used | |

### Moving with the left stick

- **Eight directions:** push the stick toward a corner to move diagonally.
  A new direction waits 50 ms to settle before it is sent, so pushing to a
  corner never sends a straight step first.
- **No flicker:** once the stick points in a direction, it keeps that
  direction until you push it about 8° past the slice's edge, or let it go
  back near the middle.
- **Holding to walk:** holding the stick or the D-pad repeats the move after
  350 ms, then every 110 ms.
- **L1 + left stick, diagonals only:** hold L1, then push the stick. It now
  goes only to the four diagonals, so a straight step can't happen by
  accident. Let go of L1 for normal movement.
- **L1 tap vs hold:** tap L1 without moving the stick and you travel to the
  stairs up when you let go. If you moved the stick while holding L1, letting
  go does nothing more.

### Run mode (L3)

Press the left stick in (L3) to turn run mode on, and again to turn it off.
The hint bar shows which: **Run: off**, or **Run: on** in amber. Run mode is
off each time Brogue starts.

- **Run mode on:** a push of the stick or a press of the D-pad runs that way
  until something comes up, as shift with a direction does on a keyboard.
  One push is one run: let the stick come back to the middle before the next.
  Holding L1 still limits the stick to diagonals.
- **Run mode off:** the stick and the D-pad take one step, as before.
- Run mode only applies in the dungeon. Menus, looking and aiming move as usual.

## The wheels (L2 and R2)

Each trigger has a radial menu, a **wheel**:

1. **Open it:** hold the trigger for a quarter of a second (250 ms), or push
   either stick while you hold it.
2. **Choose a slice:** point the **right stick** (or the left stick) at it.
   The **D-pad** also steps through the slices: up and left go
   counter-clockwise, down and right go clockwise, and the first press goes
   to the top slice. Your choice stays when the stick springs back to the
   middle.
3. **Use it:** let go of the trigger.

While a wheel is open, the hint bar reads:

> **Stick/D-pad** Choose · **Release** Use · **○** Cancel

- **Nothing chosen:** if you let go without choosing a slice, the trigger
  does its tap action instead (L2 opens your inventory, R2 rests one turn).
- **○ Circle:** closes the wheel and does nothing.
- **R3:** closes the wheel and opens the controls page.

### L2: the item wheel

Eight slices, one for each way a stick points. Apply, Throw, Drop, Remove and
Equip then ask which item to use.

| Stick points | Slice | Does |
| --- | --- | --- |
| ↑ up | **Inventory** | open your pack |
| ↗ up-right | **Apply** | use an item: drink, read, zap, eat |
| → right | **Throw** | throw an item |
| ↘ down-right | **Re-throw** | throw the last item at the last monster again |
| ↓ down | **Drop** | drop an item |
| ↙ down-left | **Swap gear** | undo your last equipment change: put back what it replaced |
| ← left | **Remove** | take off an item you wear or wield |
| ↖ up-left | **Equip** | wear or wield an item |

### R2: the rest wheel

| Stick points | Slice | Does |
| --- | --- | --- |
| ↑ up | **Rest a turn** | wait one turn |
| → right | **Search x5** | search for five turns |
| ↓ down | **Rest until better** | rest up to 100 turns, or until something happens |
| ← left | **Autopilot** | let the game play by itself (Brogue's autopilot) |

## Looking at the map (after ✕ Look)

Hint bar:

> **R3** Help · **D-pad** Move cursor · **✕** Go here · **△** Next thing · **○** Cancel

| Button | Does |
| --- | --- |
| D-pad or left stick | move the cursor; the stick moves it in 8 directions |
| ✕ Cross | travel to the cursor |
| △ Triangle | jump to the next interesting thing |
| ○ Circle | stop looking |
| L1 / R1 | Brogue's stairs keys (`<` / `>`). Holding L1 limits the stick to diagonals, as on the map. |
| R3 | open the controls page |

## Aiming (throwing, zapping)

Hint bar:

> **D-pad** Aim · **✕** Confirm · **△** Next target · **○** Cancel

| Button | Does |
| --- | --- |
| D-pad or left stick | move the aim; the stick moves it in 8 directions |
| ✕ Cross | fire or throw at the target |
| △ Triangle | jump to the next target |
| ○ Circle | cancel |
| L1 / R1 | Brogue's stairs keys (`<` / `>`). Holding L1 limits the stick to diagonals. |

## Menus and dialogs

This covers the inventory, item details, the game menu, and yes/no
questions. Hint bar:

> **D-pad** Choose · **✕** Select · **○** Back

| Button | Does |
| --- | --- |
| D-pad, or the left stick (four directions only) | move the highlight. The first choice is highlighted when a menu opens. |
| ✕ Cross | select it |
| ○ Circle | go back or close |

Holding the D-pad in a menu repeats after 200 ms, then every 75 ms.

- **Inventory:** select an item to open its details.
- **Item details:** the D-pad moves between that item's actions (Equip,
  Drop, Throw, and so on). It does not jump to the next item in your pack.

### The game menu (Options)

What's listed depends on the game: *Next Level*, *Rest until better*,
*Autopilot*, *Re-throw at last monster*, *Easy mode*, *Hide color effects*,
*Show stealth range*, *Enable graphics*, **Text size**, *Feats*, *Discovered items*,
*View dungeon seed*, **Controls** (the same page as R3), *Save and exit*,
and *Quit and abandon game*.

**Text size** makes everything larger or smaller, a little at a time: with
it highlighted, press **D-pad right** for +1, +2 ... up to +5, or **D-pad
left** for -1 ... -5 (each step is 4%; 0 is the normal size). **Cross** puts
it back to 0. The menu stays open on it while you change it, and Brogue
remembers it.

With larger text, the sidebar, the messages and the line under the map keep
their places at the edges of the screen, and the map shows the part around
you (or around the cursor while you look or aim), scrolling as you move.
With smaller text, the map sits in the middle of its space. A flavor line
too long for the narrower space wraps onto the line below it. Menus are
drawn at the text size over the map, inside the screen, while the sidebar
and messages stay where they are; the title screen and full-screen pages
(help, feats, discoveries, high scores, the message log) stay at the normal
size.

## Messages

When a message waits for you, the hint bar reads **✕** Continue.

## The death screen ("You die...")

Hint bar:

> **△** Inventory · **✕** Continue

| Button | Does |
| --- | --- |
| △ Triangle | look through your pack one last time |
| ✕ Cross | go on to the score screen |

## The controls page (R3)

What the controls page says, line by line:

```
Controller

      Left stick  move or attack, diagonals too
 L1 + left stick  diagonals only: hold L1, then push toward a corner
           D-pad  move or attack
           Cross  look at a place; again to travel there
          Square  explore until something comes up; hold: fast
        Triangle  search for secrets (hold: keep on)
              L2  the item wheel; let go: your inventory
              R2  rest a turn; hold: the rest wheel
              L1  stairs up; hold: lock the stick to diagonals
              R1  travel to the stairs down
              L3  run mode on/off: the stick and D-pad run
         Options  the game: save, quit, settings, feats
        Touchpad  the messages so far
              R3  these controls
          Circle  stop; clear a message

        L2 wheel  Inventory, Apply, Throw, Re-throw
                  Drop, Swap gear, Remove, Equip
        R2 wheel  Rest a turn, Search x5
                  Rest until better, Autopilot
                  hold, choose with a stick or D-pad, release to use
                  nothing chosen: L2 inventory, R2 rest; Circle cancels

 Looking, aiming  Cross goes there, Triangle the next thing
           Menus  D-pad chooses, Cross selects, Circle goes back

            Cross or Circle to close
```

## Leaving

After you save and exit, or quit, the screen shows *"Until next time."*
(or *"Brogue has stopped."* if it ended unexpectedly) for a moment, and then
Brogue closes itself and the home screen comes back.
