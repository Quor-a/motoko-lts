CC ?= cc
CFLAGS ?= -O2 -Wall -Wextra

mkernel: mkernel.c
	$(CC) $(CFLAGS) -o $@ $<

test: mkernel
	sh tests/smoke.sh

clean:
	rm -f mkernel tests/*.elf tests/static_cat
