CC ?= cc
CFLAGS ?= -O2 -Wall -Wextra
MUSL_CC ?= musl-gcc

all: mini tests/hello.elf tests/argv.elf tests/argv_str.elf tests/hostcall.elf tests/alu.elf

mini: mini.c mini.h ../kernel/mk/kernel.c ../kernel/host/host.c ../kernel/host/host.h
	$(CC) $(CFLAGS) -o $@ mini.c ../kernel/mk/kernel.c ../kernel/host/host.c -lm

a64mini: a64mini.c ../kernel/host/host.c ../kernel/host/host.h
	$(CC) $(CFLAGS) -o $@ a64mini.c ../kernel/host/host.c

a64mk: a64mini.c mini.c mini.h ../kernel/mk/kernel.c ../kernel/host/host.c ../kernel/host/host.h
	$(CC) $(CFLAGS) -DMOTOKO_ENGINE_ONLY -DMOTOKO_MK_BRIDGE -o $@ a64mini.c mini.c ../kernel/mk/kernel.c ../kernel/host/host.c -lm

# Optional: static AArch64 musl toolchain used only for build-host tests.
A64_MUSL_CC ?= /tmp/musl-a64/bin/musl-gcc
A64_ASM_CC ?= aarch64-linux-gnu-gcc

tests/hello.elf: tests/hello.S
	$(CC) -nostdlib -static -no-pie -o $@ $<

tests/argv.elf: tests/argv.S
	$(CC) -nostdlib -static -no-pie -o $@ $<

tests/argv_str.elf: tests/argv_str.S
	$(CC) -nostdlib -static -no-pie -o $@ $<

tests/hostcall.elf: tests/hostcall.S
	$(CC) -nostdlib -static -no-pie -o $@ $<

tests/alu.elf: tests/alu.S
	$(CC) -nostdlib -static -no-pie -o $@ $<

alu: mini tests/alu.elf
	./mini tests/alu.elf

busybox-smoke: mini
	sh tests/busybox-smoke.sh

# Optional: needs an x86_64 musl-gcc on PATH.
tests/readpath.elf: tests/readpath.c
	$(MUSL_CC) -static -O2 -o $@ $<

run: mini tests/hello.elf
	./mini tests/hello.elf

# Optional: needs an x86_64 musl-gcc on PATH.
tests/hello_musl.elf: tests/hello_musl.c
	$(MUSL_CC) -static -O2 -o $@ $<

musl: tests/hello_musl.elf
	./mini tests/hello_musl.elf

readpath: tests/readpath.elf
	MOTOKO_GUEST_ROOT=$${MOTOKO_GUEST_ROOT:-/tmp/motoko-guest-root} ./mini tests/readpath.elf /hello.txt

tests/ls.elf: tests/ls.c
	$(MUSL_CC) -static -O2 -o $@ $<

tests/relopen.elf: tests/relopen.c
	$(MUSL_CC) -static -O2 -o $@ $<

tests/symlink.elf: tests/symlink.c
	$(MUSL_CC) -static -O2 -o $@ $<

tests/cwdread.elf: tests/cwdread.c
	$(MUSL_CC) -static -O2 -o $@ $<

tests/cat.elf: tests/cat.c
	$(MUSL_CC) -static -O2 -o $@ $<

tests/echo.elf: tests/echo.c
	$(MUSL_CC) -static -O2 -o $@ $<

tests/openat2.elf: tests/openat2.c
	$(MUSL_CC) -static -O2 -o $@ $<

tests/misc.elf: tests/misc.c
	$(MUSL_CC) -static -O2 -o $@ $<

tests/mmapfile.elf: tests/mmapfile.c
	$(MUSL_CC) -static -O2 -o $@ $<

tests/statx.elf: tests/statx.c
	$(MUSL_CC) -static -O2 -o $@ $<

tests/pipe.elf: tests/pipe.c
	$(MUSL_CC) -static -O2 -o $@ $<

tests/fsops.elf: tests/fsops.c
	$(MUSL_CC) -static -O2 -o $@ $<

tests/linkops.elf: tests/linkops.c
	$(MUSL_CC) -static -O2 -o $@ $<

ls: tests/ls.elf
	MOTOKO_GUEST_ROOT=$${MOTOKO_GUEST_ROOT:-/tmp/motoko-guest-root} ./mini tests/ls.elf /

relopen: tests/relopen.elf
	MOTOKO_GUEST_ROOT=$${MOTOKO_GUEST_ROOT:-/tmp/motoko-guest-root} ./mini tests/relopen.elf

symlink: tests/symlink.elf
	ln -sfn /etc $${MOTOKO_GUEST_ROOT:-/tmp/motoko-guest-root}/outside
	ln -sfn hello.txt $${MOTOKO_GUEST_ROOT:-/tmp/motoko-guest-root}/alias
	MOTOKO_GUEST_ROOT=$${MOTOKO_GUEST_ROOT:-/tmp/motoko-guest-root} ./mini tests/symlink.elf

cwdread: tests/cwdread.elf
	MOTOKO_GUEST_ROOT=$${MOTOKO_GUEST_ROOT:-/tmp/motoko-guest-root} ./mini tests/cwdread.elf

cat: tests/cat.elf
	MOTOKO_GUEST_ROOT=$${MOTOKO_GUEST_ROOT:-/tmp/motoko-guest-root} ./mini tests/cat.elf /hello.txt
	MOTOKO_GUEST_ROOT=$${MOTOKO_GUEST_ROOT:-/tmp/motoko-guest-root} ./mini tests/cat.elf /alias

echo: tests/echo.elf
	MOTOKO_GUEST_ROOT=$${MOTOKO_GUEST_ROOT:-/tmp/motoko-guest-root} ./mini tests/echo.elf motoko native echo

openat2: tests/openat2.elf
	MOTOKO_GUEST_ROOT=$${MOTOKO_GUEST_ROOT:-/tmp/motoko-guest-root} ./mini tests/openat2.elf

misc: tests/misc.elf
	MOTOKO_GUEST_ROOT=$${MOTOKO_GUEST_ROOT:-/tmp/motoko-guest-root} ./mini tests/misc.elf

tests/statfs.elf: tests/statfs.c
	$(MUSL_CC) -static -O2 -o $@ $<

tests/sharedmap.elf: tests/sharedmap.c
	$(MUSL_CC) -static -O2 -o $@ $<

tests/mremap.elf: tests/mremap.c
	$(MUSL_CC) -static -O2 -o $@ $<

mmapfile: tests/mmapfile.elf
	MOTOKO_GUEST_ROOT=$${MOTOKO_GUEST_ROOT:-/tmp/motoko-guest-root} ./mini tests/mmapfile.elf

statfs: tests/statfs.elf
	MOTOKO_GUEST_ROOT=$${MOTOKO_GUEST_ROOT:-/tmp/motoko-guest-root} ./mini tests/statfs.elf

sharedmap: tests/sharedmap.elf
	MOTOKO_GUEST_ROOT=$${MOTOKO_GUEST_ROOT:-/tmp/motoko-guest-root} ./mini tests/sharedmap.elf

mremap: tests/mremap.elf
	MOTOKO_GUEST_ROOT=$${MOTOKO_GUEST_ROOT:-/tmp/motoko-guest-root} ./mini tests/mremap.elf

statx: tests/statx.elf
	MOTOKO_GUEST_ROOT=$${MOTOKO_GUEST_ROOT:-/tmp/motoko-guest-root} ./mini tests/statx.elf

pipe: tests/pipe.elf
	MOTOKO_GUEST_ROOT=$${MOTOKO_GUEST_ROOT:-/tmp/motoko-guest-root} ./mini tests/pipe.elf

fsops: tests/fsops.elf
	MOTOKO_GUEST_ROOT=$${MOTOKO_GUEST_ROOT:-/tmp/motoko-guest-root} ./mini tests/fsops.elf

linkops: tests/linkops.elf
	MOTOKO_GUEST_ROOT=$${MOTOKO_GUEST_ROOT:-/tmp/motoko-guest-root} ./mini tests/linkops.elf

hostcall: tests/hostcall.elf
	MOTOKO_GUEST_ROOT=$${MOTOKO_GUEST_ROOT:-/tmp/motoko-guest-root} ./mini tests/hostcall.elf

tests/a64_hello.elf: tests/a64_hello.S
	aarch64-linux-gnu-gcc -nostdlib -static -no-pie -o $@ $<

tests/a64_cat.elf: tests/a64_cat.S
	aarch64-linux-gnu-gcc -nostdlib -static -no-pie -o $@ $<

a64hello: a64mini tests/a64_hello.elf
	./a64mini tests/a64_hello.elf

a64cat: a64mini tests/a64_cat.elf
	MOTOKO_GUEST_ROOT=$${MOTOKO_GUEST_ROOT:-/tmp/motoko-guest-root} ./a64mini tests/a64_cat.elf

tests/a64_hello_musl.elf: tests/a64_hello_musl.c
	$(A64_MUSL_CC) -static -O2 -o $@ $<

tests/a64_musl_cat.elf: tests/a64_musl_cat.c
	$(A64_MUSL_CC) -static -O2 -o $@ $<

a64musl: a64mini tests/a64_hello_musl.elf
	./a64mini tests/a64_hello_musl.elf

a64muslcat: a64mini tests/a64_musl_cat.elf
	MOTOKO_GUEST_ROOT=$${MOTOKO_GUEST_ROOT:-/tmp/motoko-guest-root} ./a64mini tests/a64_musl_cat.elf

tests/a64_ops.elf: tests/a64_ops.S
	$(A64_ASM_CC) -nostdlib -static -no-pie -o $@ $<

tests/a64_cwd.elf: tests/a64_cwd.S
	$(A64_ASM_CC) -nostdlib -static -Wl,-e,_start -o $@ $<

tests/a64_stat.elf: tests/a64_stat.S
	$(A64_ASM_CC) -nostdlib -static -Wl,-e,_start -o $@ $<

tests/a64_getdents.elf: tests/a64_getdents.S
	$(A64_ASM_CC) -nostdlib -static -Wl,-e,_start -o $@ $<

tests/a64_hostcall.elf: tests/a64_hostcall.S
	$(A64_ASM_CC) -nostdlib -static -Wl,-e,_start -o $@ $<

a64ops: a64mini tests/a64_ops.elf
	./a64mini tests/a64_ops.elf

a64hostcall: a64mini tests/a64_hostcall.elf
	MOTOKO_GUEST_ROOT=$${MOTOKO_GUEST_ROOT:-/tmp/motoko-guest-root} ./a64mini tests/a64_hostcall.elf

a64cwd: a64mk tests/a64_cwd.elf
	MOTOKO_GUEST_ROOT=$${MOTOKO_GUEST_ROOT:-/tmp/motoko-guest-root} ./a64mk tests/a64_cwd.elf

a64stat: a64mk tests/a64_stat.elf
	MOTOKO_GUEST_ROOT=$${MOTOKO_GUEST_ROOT:-/tmp/motoko-guest-root} ./a64mk tests/a64_stat.elf

a64getdents: a64mk tests/a64_getdents.elf
	MOTOKO_GUEST_ROOT=$${MOTOKO_GUEST_ROOT:-/tmp/motoko-guest-root} ./a64mk tests/a64_getdents.elf

tests/a64_deny.elf: tests/a64_deny.S
	aarch64-linux-gnu-gcc -nostdlib -static -no-pie -o $@ $<

a64deny: a64mini tests/a64_deny.elf
	MOTOKO_GUEST_ROOT=$${MOTOKO_GUEST_ROOT:-/tmp/motoko-guest-root} ./a64mini tests/a64_deny.elf

clean:
	rm -f mini a64mini tests/*.elf

.PHONY: all run musl readpath ls relopen symlink cwdread cat echo openat2 misc mmapfile statfs sharedmap mremap statx pipe fsops linkops a64hello a64cat a64ops a64deny a64musl a64muslcat a64hostcall a64cwd a64stat a64getdents a64mk clean
