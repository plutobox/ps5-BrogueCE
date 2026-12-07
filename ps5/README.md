# Brogue CE on the PS5 (PPSA92043)

Native title port. For the pinned repository-local toolchain and GitHub Actions
release controls, see [builds and releases](releases.md).

With the toolchain environment loaded, build in WSL:

    cd ps5 && make -f Makefile.native -j8 && bash package-native.sh --build

Output: `build-ps5/app/dist/PPSA92043{,.zip}`.

- Display: `ps5main.c` opens EGL itself at 1440p (ps5-opengl's `eglSetDisplayModePS5`; its SDL driver offers only 1080p) and runs SDL without its video subsystem. Text size (Options menu, -5 to +5 in 4% steps, kept in `/download0/brogue/ps5-text.txt`): `tiles.c` lays Brogue's 100x34 grid out at that size (PS5 layout: the sidebar, messages and flavor line keep to the screen's edges, the map scrolls to follow the player or is centred; menus pan into view), Brogue wraps its messages and ends its sidebar where the screen does (`ps5MessageColumns`, `ps5SidebarRows`), and the hint bar, wheels and messages drawn by `ps5main.c` scale with it (`S()`).
- Tiles: Brogue's own `tiles.c` runs unchanged; `ps5main.c` binds (`--wrap`) its SDL window/renderer calls to a software renderer drawing into an off-screen surface. Changed rows are copied into a persistently mapped OpenGL buffer that the presenting shader reads directly (OpenGL 4.6; a texture upload is the fallback). ps5-opengl uploads textures on the CPU at about 13 ns a pixel, 27 ms for an animated 1080p frame; the buffer copy takes under 1 ms.
- Files: `ps5_io.h` (forced include) sends relative paths to `/download0/brogue`; assets are read from `/app0/assets`. Log: `/data/brogue-ps5.log`.
- Controller (`BROGUE_PS5` in core, bindings in `ps5_pad_controls.h`, driven by `ps5main.c`): left stick or d-pad move (menus: move the focus); Cross look/travel, select; Circle stop, back; Square explore (hold: without animating); Triangle search (next target when aiming); L2 the item wheel (Inventory at the top; let go with nothing chosen for the inventory); R2 rest, hold for the rest wheel (let go with nothing chosen: rest a turn); Circle cancels a wheel; on the death screen Triangle shows the inventory; L1/R1 stairs; Options the game menu; Touchpad messages; R3 the controls page; hold L1 to lock the stick to diagonals; L3 turns run mode on and off (the stick and d-pad run; the hint bar shows `Run: on`/`Run: off`). Every control, wheel slice and hint bar: [CONTROLS.md](CONTROLS.md). Text entry uses the system keyboard. The pad is read every 4 ms while Brogue waits (`ps5PumpInput`), so a short press is never missed.
- Debug build (`make -f Makefile.native EXTRA=-DPS5_SCREENSHOT`): the screen goes to `/data/brogue-screen.bmp` (every 3 s while drawing, and once the screen goes quiet); keys are read from `/data/brogue-input.txt` (`^X`-style escapes press real pad buttons, see `remote_keys`); frame times and press-to-screen latency go to the log as `perf:` lines. Release builds log no timing: one line on `/data` costs about 70 ms.
- `python3 test/ps5_blend.py` (host): the tile blend gives the same bytes as the plain per-pixel version.
- `make -C ps5/test` (host): every key a button or wheel slice sends in the dungeon is one Brogue acts on (the case labels of `executeKeystroke`, read from `IO.c` preprocessed with the title's defines, `ps5/defs.mk`, by `test/known_keys.sh`). `verdict=PASS|FAIL`, one `FAIL` line per binding that does not.
