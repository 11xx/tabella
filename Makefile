# The library, its tests and the installation.
CC ?= cc
CFLAGS ?= -O3 -g
OUT ?= build
PREFIX ?= $(HOME)/.local
LIBDIR ?= $(PREFIX)/lib
INCLUDEDIR ?= $(PREFIX)/include
PKGCONFIGDIR ?= $(LIBDIR)/pkgconfig
VERSION := $(shell cat VERSION)

STRICT = -std=c11 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wstrict-prototypes \
         -Wmissing-prototypes -Wvla -Wundef -Wcast-qual -Wwrite-strings -Wformat=2 -Wimplicit-fallthrough
# Compilers that join a product and a sum round once and not twice, and the files would depend on that.
FLAGS = $(STRICT) $(CFLAGS) $(WERROR) -ffp-contract=off -Iinclude -Isrc -fvisibility=hidden -pthread -MMD -MP
SANITIZERS = -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer
OBJECTS = $(patsubst src/%.c,$(OUT)/src/%.o,$(wildcard src/*.c))
LIBRARY = $(OUT)/libwebptrial.a

all: $(LIBRARY)

$(LIBRARY): $(OBJECTS)
	rm -f $@
	$(AR) rcs $@ $^

$(OUT)/src/%.o: src/%.c Makefile
	@mkdir -p $(@D)
	$(CC) $(FLAGS) -fPIC -c $< -o $@

# These compare with libwebp, which the library does not need.
$(OUT)/tests/%: tests/%.c $(LIBRARY) Makefile
	@mkdir -p $(@D)
	$(CC) $(FLAGS) $< $(LIBRARY) -o $@ -lwebp -lm

$(OUT)/tests/no_memory: tests/no_memory.c $(LIBRARY) Makefile
	@mkdir -p $(@D)
	$(CC) $(FLAGS) $< $(LIBRARY) -o $@ -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc -lm

try: $(OUT)/tests/try $(OUT)/tests/time_read

# Writes random pictures and reads them back, with the sanitizers on. Another FIRST gives other pictures.
FIRST ?= 0
COUNT ?= 1000
random:
	$(MAKE) --no-print-directory OUT=$(OUT)/sanitized CFLAGS='-O1 -g $(SANITIZERS)' $(OUT)/sanitized/tests/random
	$(OUT)/sanitized/tests/random $(FIRST) $(COUNT)

# Reads broken files, 24 from each of two writers' files of a picture.
damage:
	$(MAKE) --no-print-directory OUT=$(OUT)/sanitized CFLAGS='-O1 -g $(SANITIZERS)' $(OUT)/sanitized/tests/damage
	$(OUT)/sanitized/tests/damage $(FIRST) $(COUNT)

# Lets clang's libFuzzer look for files that reach new code, for this many seconds.
FUZZ_SECONDS ?= 600
fuzz:
	@mkdir -p $(OUT)/fuzz/corpus
	clang -std=c11 -D_POSIX_C_SOURCE=200809L -O1 -g -Iinclude -Isrc -pthread -fsanitize=fuzzer $(SANITIZERS) \
	    tests/fuzz_read.c $(wildcard src/*.c) -o $(OUT)/fuzz/fuzz_read
	$(OUT)/fuzz/fuzz_read -max_len=20000 -timeout=20 -max_total_time=$(FUZZ_SECONDS) \
	    -artifact_prefix=$(OUT)/fuzz/ $(OUT)/fuzz/corpus

TITELLUS ?= $(HOME)/code/titellus
TITELLUS_LIB ?= $(HOME)/.cache/webp-trial/titellus/libtitellus.a
race: $(OUT)/tests/race
$(OUT)/tests/race: tests/race.c $(LIBRARY) Makefile
	@mkdir -p $(@D)
	$(CC) $(FLAGS) -I$(TITELLUS)/include $< $(LIBRARY) $(TITELLUS_LIB) -o $@ -lwebp -lm

format:
	clang-format -i $(wildcard include/*.h src/*.[ch] tests/*.[ch])

clean:
	rm -rf $(OUT)

-include $(OBJECTS:.o=.d)

.PHONY: all try random damage fuzz race format clean
