# Host checks of the PS5 controls against Brogue's own sources.
#
#   make -C ps5/test     -> FAIL lines, then verdict=PASS|FAIL cases=<n>
#
# known_keys.inc is generated from src/brogue/IO.c, preprocessed with the
# title's defines (../defs.mk), so the keys checked
# are the keys the title has.
TESTDIR := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
PS5DIR  := $(abspath $(TESTDIR)/..)
BROGUE  := $(abspath $(PS5DIR)/..)
CC      ?= cc

include $(PS5DIR)/defs.mk  # the title's defines: one list for both
SDL_CFLAGS := $(shell sdl2-config --cflags)

.PHONY: test clean
test: pad_keys_test
	./pad_keys_test

known_keys.inc: known_keys.sh $(BROGUE)/src/brogue/IO.c $(BROGUE)/src/brogue/Rogue.h $(PS5DIR)/defs.mk
	sh known_keys.sh $(BROGUE)/src/brogue/IO.c $(PS5_TARGET_DEFS) $(BROGUEDEFS) $(BROGUEINC) > $@.tmp
	mv $@.tmp $@

pad_keys_test: pad_keys_test.c known_keys.inc $(PS5DIR)/ps5_pad_controls.h $(BROGUE)/src/brogue/Rogue.h
	$(CC) -std=gnu99 -Wall -Wextra -Wno-missing-field-initializers -Werror $(PS5_TARGET_DEFS) $(BROGUEDEFS) -I$(TESTDIR) -I$(PS5DIR) \
	    $(BROGUEINC) $(SDL_CFLAGS) -o $@ pad_keys_test.c

clean:
	rm -f pad_keys_test known_keys.inc known_keys.inc.tmp
