# MSYS2/MinGW-w64:   make
# Linux cross build: make CC=x86_64-w64-mingw32-gcc
# Core tests:        make test      (any OS, native compiler)
CC = gcc
HOSTCC = cc
CFLAGS = -O2 -Wall -Wextra
# kitty's packed bitfields need the GNU layout, not the MSVC one
ALL = -std=gnu11 -mno-ms-bitfields -Wno-psabi
CORE = term.c graphics.c kitty/key_encoding.c kitty/char-props.c
HDRS = term.h $(wildcard kitty/*.h)

cerminality.exe: win.c $(CORE) $(HDRS)
	$(CC) $(ALL) $(CFLAGS) -municode -mwindows -static -o $@ win.c $(CORE) -lopengl32 -lgdi32 -ldwmapi -limm32 -lshell32

test: test.c $(CORE) $(HDRS)
	$(HOSTCC) -std=gnu11 -Wno-psabi -g -o coretest test.c $(CORE) && ./coretest

clean:
	rm -f cerminality.exe coretest coretest.exe

.PHONY: test clean
