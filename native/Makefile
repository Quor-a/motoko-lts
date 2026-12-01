CC ?= cc
CFLAGS ?= -O2 -Wall -Wextra

all: mini tests/hello.elf tests/argv.elf tests/argv_str.elf

mini: mini.c
	$(CC) $(CFLAGS) -o $@ $<

tests/hello.elf: tests/hello.S
	$(CC) -nostdlib -static -no-pie -o $@ $<

tests/argv.elf: tests/argv.S
	$(CC) -nostdlib -static -no-pie -o $@ $<

tests/argv_str.elf: tests/argv_str.S
	$(CC) -nostdlib -static -no-pie -o $@ $<

run: mini tests/hello.elf
	./mini tests/hello.elf

# Optional: needs an x86_64 musl-gcc on PATH.
tests/hello_musl.elf: tests/hello_musl.c
	musl-gcc -static -O2 -o $@ $<

musl: tests/hello_musl.elf
	./mini tests/hello_musl.elf

clean:
	rm -f mini tests/*.elf

.PHONY: all run musl clean
