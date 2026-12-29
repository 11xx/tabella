CFLAGS ?= -O3 -g -march=x86-64-v3
WARN = -std=gnu11 -Wall -Wextra -Wshadow -Wconversion -Wmissing-prototypes
SRC = $(wildcard src/*.c)
try: $(SRC) $(wildcard src/*.h) Makefile
	$(CC) $(CFLAGS) $(WARN) $(SRC) -o $@ -lwebp -lm
