# TCC for Xeno OS — x86_64 ELF64

CC     = gcc

CFLAGS = -m64 -ffreestanding -fno-builtin -fno-pic -fno-pie \
         -nostdinc -isystem ../../../USERLAND/LIBC/include \
         -U__linux__ -U__gnu_linux__ -U__unix__ -Uunix \
         -fno-stack-protector -mno-red-zone -mno-mmx \
         -fno-asynchronous-unwind-tables -fno-unwind-tables \
         -O2 -Wall -Wextra -Wno-unused-result \
         -Wno-unused-parameter -Wno-unused-variable \
         -DTCC_TARGET_X86_64 \
         -isystem src \
         

TCC_SRCS = tcc.c xeno_tcc_stubs.c

TCC_OBJS = $(TCC_SRCS:%.c=build/%.o)
TCC_ELF  = build/TCC.ELF

LIBC     = ../../../USERLAND/LIBC/build/libc.a
CRT1     = ../../../USERLAND/LIBC/build/crt1.o

all: $(TCC_ELF)

build:
	@mkdir -p build

# Every src/*.c is a prerequisite: tcc.c pulls the rest of the compiler
# in with #include, so a change to libtcc.c or tccgen.c has to rebuild
# tcc.o even though the rule compiles tcc.c alone.
TCC_ALL_SRCS = $(wildcard src/*.c)
TCC_ALL_HDRS = $(wildcard src/*.h)

build/%.o: src/%.c $(TCC_ALL_SRCS) $(TCC_ALL_HDRS) | build
	$(CC) $(CFLAGS) -c $< -o $@

$(TCC_ELF): $(TCC_OBJS) $(LIBC) $(CRT1)
	$(CC) -m64 -nostdlib -static -no-pie \
	    -Wl,-Ttext=0x400000 -Wl,-e,_start -Wl,--build-id=none \
	    $(CRT1) \
	    $(TCC_OBJS) \
	    $(LIBC) \
	    -o $@
	@ls -la $@

clean:
	rm -rf build
