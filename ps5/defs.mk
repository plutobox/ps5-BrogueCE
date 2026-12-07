# ps5: the defines and include folders Brogue's own sources are compiled
# with in the native title.  Makefile.native builds with them; test/Makefile
# preprocesses src/brogue/IO.c with them, so the host check of the
# controller's keys sees the keys the title has.  Needs BROGUE (the
# repository root) set first.

PS5_TARGET_DEFS := -D__PROSPERO__ -DPS5_NATIVE
# The title root, /app0, holds assets/ (DATADIR); everything the game writes
# goes under /download0/brogue (ps5_io.h, ps5main.c).
BROGUEDEFS := -DBROGUE_SDL -DBROGUE_PS5 -DDATADIR=/app0 \
              -DBROGUE_EXTRA_VERSION='"-ps5"'
BROGUEINC := -I$(BROGUE)/src/brogue -I$(BROGUE)/src/platform \
             -I$(BROGUE)/src/variants -I$(BROGUE)/external/cJSON
