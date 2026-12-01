CC ?= cc
CFLAGS ?= -O2 -Wall -Wextra

all: mini tests/hello.elf

mini: mini.c
	$(CC) $(CFLAGS) -o $@ $<

tests/hello.elf: tests/hello.S
	$(CC) -nostdlib -static -no-pie -o $@ $<

run: mini tests/hello.elf
	./mini tests/hello.elf

clean:
	rm -f mini tests/hello.elf

.PHONY: all run clean
