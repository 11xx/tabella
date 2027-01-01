# The library, its tests and the installation.
CC ?= cc
CFLAGS ?= -O3 -g
OUT ?= build
PREFIX ?= $(HOME)/.local
BINDIR ?= $(PREFIX)/bin
LIBDIR ?= $(PREFIX)/lib
INCLUDEDIR ?= $(PREFIX)/include
PKGCONFIGDIR ?= $(LIBDIR)/pkgconfig
VERSION := $(shell cat VERSION)

# macOS hides the number of processors from programs that ask for POSIX alone.
STRICT = -std=c11 -D_POSIX_C_SOURCE=200809L -D_DARWIN_C_SOURCE -Wall -Wextra -Wpedantic -Wshadow -Wconversion \
         -Wstrict-prototypes -Wmissing-prototypes -Wvla -Wundef -Wcast-qual -Wwrite-strings -Wformat=2 \
         -Wimplicit-fallthrough
# Compilers that join a product and a sum round once and not twice, and the files would depend on that.
SAME_SUMS := -ffp-contract=off
# The old arithmetic of 32-bit x86 processors rounds later than all others.
SAME_SUMS += $(shell echo __i386__ | $(CC) $(CFLAGS) -E -P - 2>/dev/null | grep -q 1 && echo -msse2 -mfpmath=sse)
FLAGS = $(STRICT) $(CFLAGS) $(WERROR) $(SAME_SUMS) -Iinclude -Isrc -fvisibility=hidden -pthread -MMD -MP
SANITIZERS = -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer
OBJECTS = $(patsubst src/%.c,$(OUT)/src/%.o,$(wildcard src/*.c))
LIBRARY = $(OUT)/libtabella.a

all: $(LIBRARY)

$(LIBRARY): $(OBJECTS)
	rm -f $@
	$(AR) rcs $@ $^

$(OUT)/src/%.o: src/%.c Makefile
	@mkdir -p $(@D)
	$(CC) $(FLAGS) -fPIC -c $< -o $@

# The same library for programs that find it when they start. Other names than the public ones stay inside, and the file
# is named after the first two numbers of the version, which say when programs have to be built again.
SHARED = libtabella.so.$(VERSION)
SONAME = libtabella.so.$(word 1,$(subst ., ,$(VERSION))).$(word 2,$(subst ., ,$(VERSION)))
shared: $(OUT)/$(SHARED)
$(OUT)/$(SHARED): $(patsubst src/%.c,$(OUT)/shared/%.o,$(wildcard src/*.c))
	$(CC) $(CFLAGS) -shared -pthread -Wl,-soname,$(SONAME) -Wl,-z,defs $(LDFLAGS) $^ -lm -o $@
$(OUT)/shared/%.o: src/%.c Makefile
	@mkdir -p $(@D)
	$(CC) $(FLAGS) -include src/shared.h -fPIC -c $< -o $@

# The command line tool needs pagella, which the library does not. PAGELLA is a folder in which it was built, such as
# ../pagella; without one, pkg-config has to find it.
PAGELLA_FLAGS = $(if $(PAGELLA),-I$(PAGELLA)/include,$(shell pkg-config --cflags pagella))
PAGELLA_LIBS = $(if $(PAGELLA),$(PAGELLA)/build/libpagella.a,$(shell pkg-config --static --libs pagella))
tool: $(OUT)/tabella
$(OUT)/tabella: $(wildcard tools/*.[ch]) $(LIBRARY) Makefile
	$(CC) $(filter-out -MMD -MP,$(FLAGS)) $(PAGELLA_FLAGS) $(filter %.c,$^) $(LIBRARY) $(PAGELLA_LIBS) -lm -o $@

# These compare with libwebp, which the library does not need.
$(OUT)/tests/%: tests/%.c $(LIBRARY) Makefile
	@mkdir -p $(@D)
	$(CC) $(FLAGS) $< $(LIBRARY) -o $@ -lwebpmux -lwebpdemux -lwebp -lm

$(OUT)/tests/no_memory: tests/no_memory.c $(LIBRARY) Makefile
	@mkdir -p $(@D)
	$(CC) $(FLAGS) $< $(LIBRARY) -o $@ -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc -lwebp -lm

$(OUT)/tests/odd: tests/odd.c $(LIBRARY) Makefile
	@mkdir -p $(@D)
	$(CC) $(FLAGS) $< $(LIBRARY) -o $@ -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free -lwebp -lm

try: $(OUT)/tests/try $(OUT)/tests/time_read

# RUNNER starts programs for another processor, such as qemu-aarch64 for CC=aarch64-linux-gnu-gcc.
RUNNER ?=
# Each test takes the number of its first case and how many follow. Another FIRST gives other cases.
FIRST ?= 0
RANDOM_COUNT ?= 600
DAMAGE_COUNT ?= 300
CONTAINER_COUNT ?= 20000
LOSSY_COUNT ?= 1700
STREAM_COUNT ?= 1500
ODD_COUNT ?= 600
ANIMATE_COUNT ?= 1000
# Each request for memory that fails takes a run of its own. With 4, only each fourth one fails.
NO_MEMORY_STEP ?= 1
# The linker of macOS cannot put itself between a program and malloc.
TESTS = random lossy streams damage limits container extras play animate calls \
    $(if $(filter Darwin,$(shell uname)),,no_memory odd)
test-programs: $(TESTS:%=$(OUT)/tests/%)
test: $(TESTS:%=$(OUT)/%.txt)
$(OUT)/random.txt: RUN = $(FIRST) $(RANDOM_COUNT)
$(OUT)/extras.txt $(OUT)/play.txt: RUN = $(FIRST) 1000
$(OUT)/animate.txt: RUN = $(FIRST) $(ANIMATE_COUNT)
$(OUT)/lossy.txt: RUN = $(FIRST) $(LOSSY_COUNT)
$(OUT)/streams.txt: RUN = $(FIRST) $(STREAM_COUNT)
$(OUT)/odd.txt: RUN = $(FIRST) $(ODD_COUNT)
$(OUT)/damage.txt: RUN = $(FIRST) $(DAMAGE_COUNT)
$(OUT)/container.txt: RUN = $(FIRST) $(CONTAINER_COUNT)
$(OUT)/no_memory.txt: RUN = $(NO_MEMORY_STEP)
$(OUT)/%.txt: $(OUT)/tests/% always
	@$(RUNNER) $< $(RUN) > $@.part || { cat $@.part; exit 1; }
	@mv $@.part $@
	@tail -n 1 $@

# gcc 13 on ARM leaves places taken where the sanitizer keeps the variables of functions that have returned. Once all are
# taken it looks at every one of them in every call, and tests seem to hang. Elsewhere this check stays.
RETURNED = $(if $(filter aarch64,$(shell uname -m)),$(if $(shell $(CC) --version | grep "Free Software"),\
    detect_stack_use_after_return=0))

# All builds have to pass, and to write the same files. Use it with -j.
check: check-strict check-sanitized check-plain check-threads check-header
	cmp $(OUT)/strict/random.txt $(OUT)/sanitized/random.txt
	cmp $(OUT)/strict/random.txt $(OUT)/plain/random.txt
	cmp $(OUT)/strict/animate.txt $(OUT)/sanitized/animate.txt
	cmp $(OUT)/strict/animate.txt $(OUT)/plain/animate.txt
	@echo "all checks passed"
check-strict:
	$(MAKE) --no-print-directory OUT=$(OUT)/strict WERROR=-Werror test
check-sanitized:
	ASAN_OPTIONS='$(ASAN_OPTIONS):$(strip $(RETURNED))' \
	    $(MAKE) --no-print-directory OUT=$(OUT)/sanitized WERROR=-Werror \
	    CFLAGS='-O1 -g -DTAB_THREAD_PIXELS=1000 $(SANITIZERS)' test
check-plain:
	$(MAKE) --no-print-directory OUT=$(OUT)/plain WERROR=-Werror CFLAGS='-O2 -DTAB_PLAIN' test
check-threads:
	$(MAKE) --no-print-directory OUT=$(OUT)/thread WERROR=-Werror \
	    CFLAGS='-O1 -g -DTAB_THREAD_PIXELS=1000 -fsanitize=thread' \
	    RANDOM_COUNT=60 LOSSY_COUNT=300 STREAM_COUNT=300 ODD_COUNT=100 $(OUT)/thread/random.txt $(OUT)/thread/limits.txt \
	    $(OUT)/thread/animate.txt $(OUT)/thread/lossy.txt $(OUT)/thread/streams.txt $(OUT)/thread/odd.txt
check-header:
	$(CXX) -std=c++20 -Wall -Wextra -Wpedantic -Werror -fsyntax-only -x c++ include/tabella.h

# What every landing has to pass: all test programs in one build with both sanitizers, the longest ones with fewer cases
# than in `check`. check-build compiles them without running any.
LANDING = --no-print-directory OUT=$(OUT)/landing WERROR=-Werror \
    CFLAGS='-O1 -g -DTAB_THREAD_PIXELS=1000 $(SANITIZERS)'
check-build:
	$(MAKE) $(LANDING) test-programs
check-landing: check-header check-build
	ASAN_OPTIONS='$(ASAN_OPTIONS):$(strip $(RETURNED))' $(MAKE) $(LANDING) \
	    RANDOM_COUNT=100 DAMAGE_COUNT=100 ODD_COUNT=300 ANIMATE_COUNT=400 NO_MEMORY_STEP=4 test
	@echo "the check of a landing passed"

# Turns small pictures around with the tool, and gives it some that it has to refuse.
check-tool: tool
	ASAN_OPTIONS=allocator_may_return_null=1 python3 tests/check_tool.py $(OUT)/tabella

# Installs all into a folder of its own, and builds a program against each library there.
check-install:
	tests/check_install.sh $(OUT)/installed "$(MAKE)" "$(CC)"

# Lets clang's libFuzzer look for files that reach new code, for this many seconds.
FUZZ_SECONDS ?= 600
fuzz: $(OUT)/tests/streams
	@mkdir -p $(OUT)/fuzz/corpus
	$(OUT)/tests/streams 0 100 $(OUT)/fuzz/corpus
	clang -std=c11 -D_POSIX_C_SOURCE=200809L -O1 -g -Iinclude -Isrc -pthread -fsanitize=fuzzer $(SANITIZERS) \
	    tests/fuzz_read.c $(wildcard src/*.c) -o $(OUT)/fuzz/fuzz_read
	$(OUT)/fuzz/fuzz_read -max_len=20000 -timeout=20 -max_total_time=$(FUZZ_SECONDS) \
	    -artifact_prefix=$(OUT)/fuzz/ $(OUT)/fuzz/corpus

TITELLUS ?= ../titellus
TITELLUS_LIB ?= $(TITELLUS)/build/libtitellus.a
race: $(OUT)/tests/race $(OUT)/tests/race_animations
$(OUT)/tests/race: tests/race.c $(LIBRARY) Makefile
	@mkdir -p $(@D)
	$(CC) $(FLAGS) -I$(TITELLUS)/include $< $(LIBRARY) $(TITELLUS_LIB) -o $@ -lwebp -lm

install: $(LIBRARY) $(OUT)/tabella.pc
	install -d $(DESTDIR)$(INCLUDEDIR) $(DESTDIR)$(LIBDIR) $(DESTDIR)$(PKGCONFIGDIR)
	install -m 644 include/tabella.h $(DESTDIR)$(INCLUDEDIR)/
	install -m 644 $(LIBRARY) $(DESTDIR)$(LIBDIR)/
	install -m 644 $(OUT)/tabella.pc $(DESTDIR)$(PKGCONFIGDIR)/

install-shared: shared
	install -d $(DESTDIR)$(LIBDIR)
	install -m 755 $(OUT)/$(SHARED) $(DESTDIR)$(LIBDIR)/
	ln -sf $(SHARED) $(DESTDIR)$(LIBDIR)/$(SONAME)
	ln -sf $(SONAME) $(DESTDIR)$(LIBDIR)/libtabella.so

install-tool: tool
	install -d $(DESTDIR)$(BINDIR)
	install -m 755 $(OUT)/tabella $(DESTDIR)$(BINDIR)/

$(OUT)/tabella.pc: tabella.pc.in VERSION Makefile always
	@mkdir -p $(@D)
	sed -e 's|@PREFIX@|$(PREFIX)|' -e 's|@LIBDIR@|$(LIBDIR)|' -e 's|@INCLUDEDIR@|$(INCLUDEDIR)|' \
	    -e 's|@VERSION@|$(VERSION)|' $< > $@

format:
	clang-format -i $(wildcard include/*.h src/*.[ch] tests/*.[ch] tools/*.[ch])

clean:
	rm -rf $(OUT)

-include $(OBJECTS:.o=.d) $(wildcard $(OUT)/shared/*.d) $(wildcard $(OUT)/tests/*.d)
.SECONDARY:

.PHONY: all shared tool check-tool check-install install-shared install-tool try test test-programs check \
    check-strict check-sanitized check-plain check-threads check-header check-build check-landing \
    fuzz race install format clean always
