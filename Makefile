CC      ?= gcc
CFLAGS  ?= -O3 -march=native -mbmi2 -Wall -Wextra
LDLIBS  ?=

xp_zcomp: xp_zcomp.c
	$(CC) $(CFLAGS) $< -o $@ $(LDLIBS)

.PHONY: run clean

run: xp_zcomp
	./xp_zcomp

clean:
	rm -f xp_zcomp xp_zcomp.exe
