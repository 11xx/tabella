CFLAGS ?= -O3 -g -march=x86-64-v3
WARN = -Iinclude -std=gnu11 -Wall -Wextra -Wshadow -Wconversion -Wmissing-prototypes
SRC = $(wildcard src/*.c)
try: $(SRC) $(wildcard src/*.h) Makefile
	$(CC) $(CFLAGS) $(WARN) $(SRC) -o $@ -lwebp -lm
LIB = $(filter-out src/try.c,$(SRC))
random: tests/random.c $(LIB) $(wildcard src/*.h)
	$(CC) -O1 -g -march=x86-64-v3 -fsanitize=address,undefined -fno-sanitize-recover=all $(WARN) tests/random.c $(LIB) -o $@ -lwebp -lm
TITELLUS ?= $(HOME)/code/titellus
TITELLUS_LIB ?= $(HOME)/.cache/webp-trial/titellus/libtitellus.a
race: tests/race.c $(LIB) $(wildcard src/*.h)
	$(CC) $(CFLAGS) $(WARN) -I$(TITELLUS)/include tests/race.c $(LIB) $(TITELLUS_LIB) -o $@ -lwebp -lm -pthread
time_read: tests/time_read.c $(LIB) $(wildcard src/*.h)
	$(CC) $(CFLAGS) $(WARN) tests/time_read.c $(LIB) -o $@ -lwebp -lm
