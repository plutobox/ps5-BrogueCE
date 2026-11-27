bin/brogue bin/brogue.exe: $(objects) vars/cflags vars/LDFLAGS vars/libs vars/objects make/brogue.mk
	$(CC) $(cflags) $(LDFLAGS) -o $@ $(objects) $(libs)

src/platform/sdl2-platform.o src/platform/sdl2-audio.o: src/platform/sdl2-audio.h

bin/brogue-audio-test$(.exe): test/desktop-audio.c src/platform/sdl2-audio.o vars/cflags vars/libs make/brogue.mk
	$(CC) $(cflags) $(LDFLAGS) -o $@ test/desktop-audio.c src/platform/sdl2-audio.o $(libs)
