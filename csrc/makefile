# libx3fsak: the X3F Swiss Army Knife C library.
#
#   make              Windows DLL (MinGW-w64)          -> ../x3fsak/libx3fsak.dll
#   make linux        Linux shared library (gcc)       -> ../x3fsak/libx3fsak.so
#   make DEBUG=1 ...  any target with X3FSAK_DEBUG: errors and warnings go to stderr.
#                     The release library prints nothing; the print_* functions print either way.
#   make camf_test    CAMF decoder/parser test:  x3_camf_test.exe FILE.X3F [DUMP.txt]
#   make test         raw decode test program:   x3fsak_test.exe FILE.X3F
#   make test_dbg     header / directory print:  x3fsak_test_dbg.exe FILE.X3F  (the FILE* functions)
#   make bench        decode speed of each thread layout, and a check that the split decode
#                     matches:                 x3fsak_bench.exe FILE.X3F [...]
#   make linux_test   the same test program on Linux: ./x3fsak_test FILE.X3F
#   make clean
#
# The library goes into the Python package folder (../x3fsak), where the x3fsak package loads it.

CC      = gcc
WIN_CC  = x86_64-w64-mingw32-gcc

CFLAGS      = -Wall -std=c99 -pedantic -O2 -pthread -fPIC
CFLAGS_WIN  = -Wall -std=c99 -pedantic -O2 -mno-ms-bitfields

ifeq ($(DEBUG),1)
CFLAGS     += -g -DX3FSAK_DEBUG
CFLAGS_WIN += -g -DX3FSAK_DEBUG
else
# Strip symbols and debug info from release builds
LDSTRIP     = -s
endif

PKG      = ../x3fsak
TESTS    = ../tests
SRCS     = x3fsak.c x3_camf.c x3_print.c
HEADERS  = x3fsak.h x3_defs.h x3_camf.h x3_print.h

WIN_DLL  = $(PKG)/libx3fsak.dll
LINUX_SO = $(PKG)/libx3fsak.so

default: win

win: $(WIN_DLL)

linux: $(LINUX_SO)

$(WIN_DLL): $(SRCS) $(HEADERS)
	$(WIN_CC) $(CFLAGS_WIN) -shared $(SRCS) -o $@ -static -pthread $(LDSTRIP)

$(LINUX_SO): $(SRCS) $(HEADERS)
	$(CC) $(CFLAGS) -shared $(SRCS) -o $@ $(LDSTRIP)

camf_test: x3_camf_test.exe

x3_camf_test.exe: $(TESTS)/x3_camf_test.c x3fsak.c x3_camf.c $(HEADERS)
	$(WIN_CC) $(CFLAGS_WIN) -I. $(TESTS)/x3_camf_test.c x3fsak.c x3_camf.c -o $@ -static -pthread

test: x3fsak_test.exe

x3fsak_test.exe: $(TESTS)/x3fsak_test.c $(SRCS) $(HEADERS)
	$(WIN_CC) $(CFLAGS_WIN) -I. $(TESTS)/x3fsak_test.c $(SRCS) -o $@ -static -pthread

test_dbg: x3fsak_test_dbg.exe

x3fsak_test_dbg.exe: $(TESTS)/x3fsak_test_dbg.c $(SRCS) $(HEADERS)
	$(WIN_CC) $(CFLAGS_WIN) -I. $(TESTS)/x3fsak_test_dbg.c $(SRCS) -o $@ -static -pthread

bench: x3fsak_bench.exe

x3fsak_bench.exe: $(TESTS)/x3fsak_bench.c $(SRCS) $(HEADERS)
	$(WIN_CC) $(CFLAGS_WIN) -I. $(TESTS)/x3fsak_bench.c $(SRCS) -o $@ -static -pthread

linux_test: x3fsak_test

x3fsak_test: $(TESTS)/x3fsak_test.c $(SRCS) $(HEADERS)
	$(CC) $(CFLAGS) -I. $(TESTS)/x3fsak_test.c $(SRCS) -o $@

clean:
	$(RM) $(WIN_DLL) $(LINUX_SO) x3_camf_test.exe x3fsak_test.exe x3fsak_test_dbg.exe x3fsak_bench.exe x3fsak_test *.o

.PHONY: default win linux camf_test test test_dbg bench linux_test clean
