CC      ?= gcc
CFLAGS  ?= -O3 -march=native -mbmi2 -Wall -Wextra
LDLIBS  ?=
KDIR    ?= /lib/modules/$(shell uname -r)/build

xp_zcomp: xp_zcomp.c
	$(CC) $(CFLAGS) $< -o $@ $(LDLIBS)

# Kernel-side scomp backend (needs a kernel build tree, see README).
module:
	$(MAKE) -C $(KDIR) M=$(CURDIR) modules

module-clean:
	$(MAKE) -C $(KDIR) M=$(CURDIR) clean

.PHONY: run clean module module-clean

run: xp_zcomp
	./xp_zcomp

clean:
	rm -f xp_zcomp xp_zcomp.exe
