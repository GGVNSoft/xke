# Userspace libc для Xeno (TCC + его программ)

CC     = gcc
AR     = ar
FASM   = fasm

CFLAGS = -m64 -ffreestanding -fno-builtin -fno-pic -fno-pie \
         -fno-stack-protector -mno-red-zone -mno-mmx \
         -fno-asynchronous-unwind-tables -fno-unwind-tables \
         -O2 -Wall -Wextra -Iinclude
# SSE enabled: userspace runs in ring0, kernel ISRs don't touch XMM,
# syscalls preserve XMM across int 0x80. TCC needs double support.

SRCS = src/syscall.c src/string.c src/stdlib.c src/stdio.c \
       src/setjmp.c src/assert.c src/vsnprintf.c src/ctype_stubs.c src/stubs.c
OBJS = $(SRCS:src/%.c=build/%.o)
CRT1 = build/crt1.o
LIB  = build/libc.a

all: $(LIB) $(CRT1)

build:
	@mkdir -p build

build/%.o: src/%.c | build
	$(CC) $(CFLAGS) -c $< -o $@

$(CRT1): src/crt1.asm | build
	$(FASM) $< $@

$(LIB): $(OBJS)
	$(AR) rcs $@ $(OBJS)

clean:
	rm -rf build
