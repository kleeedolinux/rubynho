CC ?= cc
AR ?= ar
BUILD ?= build
CFLAGS ?= -O3
WARN = -std=c11 -Wall -Wextra -Wpedantic
INCLUDES = -Iinclude -Isrc
LDLIBS += -lm

SOURCES := $(sort $(wildcard src/*/*.c))
OBJECTS := $(patsubst %.c,$(BUILD)/%.o,$(SOURCES))
LIB := $(BUILD)/librubynho.a
CLI := $(BUILD)/rubynho
TESTS := $(patsubst %.c,$(BUILD)/%,$(wildcard tests/*/*.c))
EMBED := $(BUILD)/embed
.PHONY: all test check unit compat bench sanitize clean example
all: $(CLI) $(LIB)
$(BUILD)/%.o: %.c
	@mkdir -p $(@D)
	$(CC) $(INCLUDES) $(CPPFLAGS) $(CFLAGS) $(WARN) -MMD -MP -c $< -o $@
$(LIB): $(OBJECTS) Makefile
	@tmp="$@.$$$$.tmp"; $(AR) rcs "$$tmp" $(OBJECTS) && mv "$$tmp" "$@"
$(CLI): $(BUILD)/cli/main.o $(LIB)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)
$(BUILD)/tests/%: $(BUILD)/tests/%.o $(LIB)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)
$(EMBED): $(BUILD)/examples/embed.o $(LIB)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)
$(BUILD)/sandbox: $(BUILD)/examples/sandbox.o $(LIB)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)
$(BUILD)/frame: $(BUILD)/examples/frame.o $(LIB)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)
example: $(EMBED) $(BUILD)/sandbox $(BUILD)/frame
	$(EMBED)
	$(BUILD)/sandbox
	$(BUILD)/frame
unit: $(TESTS)
	@set -e; for t in $(TESTS); do echo "$$t"; "$$t"; done
test check: all unit example
	sh tests/cli/run.sh $(CLI)
	sh tests/compat/run.sh $(CLI) --strict
compat: all
	sh tests/compat/run.sh $(CLI) --strict
bench: all
	sh bench/run.sh $(CLI)
.PHONY: check-benchmarks
check-benchmarks: all
	sh tests/benchmarks.sh $(CLI)
.PHONY: bench-bytecode
bench-bytecode: all
	sh bench/bytecode.sh $(CLI)
.PHONY: bench-embedded
bench-embedded: $(BUILD)/bench/embedded.o $(LIB)
	$(CC) $(LDFLAGS) -o $(BUILD)/bench/embedded $^ $(LDLIBS)
	sh bench/run.sh --embedded $(BUILD)/bench/embedded
.PHONY: bench-paired
MRUBY_CONFIG ?= mruby-config
bench-paired: $(LIB)
	@mkdir -p $(BUILD)/bench
	$(CC) -Iinclude $$("$(MRUBY_CONFIG)" --cflags) $(CFLAGS) -std=c11 \
		bench/paired.c $(LIB) $(LDFLAGS) $$("$(MRUBY_CONFIG)" --ldflags) \
		$$("$(MRUBY_CONFIG)" --libs) -o $(BUILD)/bench/paired
	sh bench/run.sh --paired $(BUILD)/bench/paired
.PHONY: bench-pauses bench-host bench-literals
bench-pauses bench-host bench-literals: bench-%: $(BUILD)/bench/%.o $(LIB)
	$(CC) $(LDFLAGS) -o $(BUILD)/bench/$* $^ $(LDLIBS)
	$(BUILD)/bench/$*
.PHONY: compat-bytecode
compat-bytecode: all
	RN_COMPAT_BYTECODE=1 sh tests/compat/run.sh $(CLI) --strict
	RN_COMPAT_BYTECODE=2 sh tests/compat/run.sh $(CLI) --strict
.PHONY: userdata
userdata: $(LIB) examples/userdata.cpp
	$(CXX) $(INCLUDES) $(CPPFLAGS) $(CXXFLAGS) -std=c++17 -Wall -Wextra -Wpedantic examples/userdata.cpp $(LIB) $(LDFLAGS) $(LDLIBS) -o $(BUILD)/userdata
	$(BUILD)/userdata
.PHONY: watchdog
watchdog: $(LIB) tests/watchdog.c
	@mkdir -p $(BUILD)/tests
	$(CC) $(INCLUDES) $(CPPFLAGS) $(CFLAGS) $(WARN) -pthread tests/watchdog.c $(LIB) $(LDFLAGS) $(LDLIBS) -o $(BUILD)/tests/watchdog
	$(BUILD)/tests/watchdog
TINY_FLAGS = -Os -DRN_NO_NATIVE_JIT -DRN_STACK_MAX=256
.PHONY: tiny
tiny:
	$(MAKE) BUILD=build/tiny CFLAGS="$(TINY_FLAGS)" all example
SANFLAGS = -O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined -fno-sanitize-recover=all
sanitize:
	$(MAKE) BUILD=build/sanitize CFLAGS="$(SANFLAGS)" LDFLAGS="-fsanitize=address,undefined" test
.PHONY: stress
stress:
	$(MAKE) BUILD=build/gc-stress CFLAGS="$(SANFLAGS) -DRN_GC_STRESS -DRN_NO_NATIVE_JIT" LDFLAGS="-fsanitize=address,undefined" test
# This optional distribution target only needs Python at generation time.
.PHONY: amalgamation
amalgamation:
	python3 tools/amalgamate.py $(BUILD)/dist
	$(CC) $(WARN) $(CPPFLAGS) $(CFLAGS) -I$(BUILD)/dist -DRN_NO_NATIVE_JIT $(BUILD)/dist/rubynho.c examples/embed.c $(LDFLAGS) $(LDLIBS) -o $(BUILD)/dist/embed
	$(BUILD)/dist/embed
clean:
	$(RM) -r $(BUILD)/sizes $(BUILD)/worker $(BUILD)/bench $(BUILD)/src $(BUILD)/tests $(BUILD)/cli $(BUILD)/examples $(BUILD)/sanitize $(BUILD)/gc-stress $(BUILD)/dist $(BUILD)/tiny
	$(RM) $(CLI) $(LIB) $(EMBED) $(BUILD)/sandbox $(BUILD)/frame $(BUILD)/userdata
# Keep test objects between runs. Ordinary prerequisites, especially new
# library objects, must still rebuild when missing from an existing build.
.SECONDARY: $(addsuffix .o,$(TESTS))
-include $(wildcard $(BUILD)/bench/*.d) $(OBJECTS:.o=.d) $(BUILD)/cli/main.d $(BUILD)/examples/embed.d $(BUILD)/examples/sandbox.d $(BUILD)/examples/frame.d $(addsuffix .d,$(TESTS))

# Optional Linux/macOS supervisor. Keep native code generation out of the
# entire worker build, including the static library.
.PHONY: worker test-worker
worker:
	$(MAKE) BUILD=$(BUILD)/worker CPPFLAGS="$(CPPFLAGS) -DRN_NO_NATIVE_JIT" $(BUILD)/worker/rubynho-worker
$(BUILD)/rubynho-worker: $(BUILD)/cli/worker.o $(LIB)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)
-include $(BUILD)/cli/worker.d
test-worker: worker
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) tests/worker_policy.c $(LDFLAGS) -o $(BUILD)/worker/policy
	$(BUILD)/worker/policy
	python3 tests/worker.py $(BUILD)/worker/rubynho-worker

# Measure complete executables separately from the archive. Never strip the
# developer's regular binaries or mix their objects with a size build.
STRIP ?= strip
.PHONY: sizes
sizes: size-minimal
	$(MAKE) BUILD=$(BUILD)/sizes/default CFLAGS="-Os" all $(BUILD)/sizes/default/embed
	$(MAKE) BUILD=$(BUILD)/sizes/tiny CFLAGS="$(TINY_FLAGS)" all $(BUILD)/sizes/tiny/embed
	@set -e; for dir in $(BUILD)/sizes/default $(BUILD)/sizes/tiny; do \
		for name in rubynho embed; do \
			$(STRIP) -o "$$dir/$$name.stripped" "$$dir/$$name"; \
		done; \
		test "$$("$$dir/rubynho.stripped" -e 'puts 6 * 7')" = 42; \
		test "$$("$$dir/embed.stripped")" = 42; \
		wc -c "$$dir/rubynho" "$$dir/rubynho.stripped" "$$dir/embed" "$$dir/embed.stripped" "$$dir/librubynho.a"; \
	done

# Compare the same minimal host and archive under two linker policies.
# Override DEAD_STRIP for a cross-linker. LTO is a separate, optional build.
ifeq ($(shell uname -s),Darwin)
DEAD_STRIP ?= -Wl,-dead_strip
else
DEAD_STRIP ?= -Wl,--gc-sections
endif
MINIMAL_FLAGS = $(TINY_FLAGS) -ffunction-sections -fdata-sections
.PHONY: size-minimal size-lto measure-minimal
size-minimal:
	$(MAKE) BUILD=$(BUILD)/sizes/minimal CFLAGS="$(MINIMAL_FLAGS)" measure-minimal
size-lto:
	$(MAKE) BUILD=$(BUILD)/sizes/lto CFLAGS="$(MINIMAL_FLAGS) -flto" LDFLAGS="$(LDFLAGS) -Os -flto" measure-minimal
measure-minimal: $(BUILD)/examples/state.o $(BUILD)/examples/minimal.o $(BUILD)/examples/precompiled.o $(LIB)
	@set -e; for host in state minimal precompiled; do \
		$(CC) $(LDFLAGS) -o $(BUILD)/$$host $(BUILD)/examples/$$host.o $(LIB) $(LDLIBS); \
		$(CC) $(LDFLAGS) $(DEAD_STRIP) -o $(BUILD)/$$host.dead $(BUILD)/examples/$$host.o $(LIB) $(LDLIBS); \
		for exe in $(BUILD)/$$host $(BUILD)/$$host.dead; do \
			$(STRIP) -o "$$exe.stripped" "$$exe"; \
			"$$exe"; "$$exe.stripped"; \
			wc -c "$$exe" "$$exe.stripped"; \
		done; \
	done
-include $(BUILD)/examples/state.d $(BUILD)/examples/minimal.d

# Compile a trusted image with this build's CLI and link its bytes into a
# separate host. A unique temporary path respects --compile's no-clobber rule.
$(BUILD)/program.inc: $(CLI) Makefile
	@set -e; dir=$$(mktemp -d "$(BUILD)/image.XXXXXXXX"); \
		trap '$(RM) "$$dir/program.rnb" "$$dir/data" "$$dir/program.inc"; rmdir "$$dir"' EXIT; \
		$(CLI) --compile "$$dir/program.rnb" -e '6 * 7'; \
		od -An -v -tu1 "$$dir/program.rnb" > "$$dir/data"; \
		awk '{for(i=1;i<=NF;i++) printf "%s,", $$i; print ""}' "$$dir/data" > "$$dir/program.inc"; \
		mv "$$dir/program.inc" "$@"
$(BUILD)/examples/precompiled.o: examples/precompiled.c $(BUILD)/program.inc
	@mkdir -p $(@D)
	$(CC) $(INCLUDES) -I$(BUILD) $(CPPFLAGS) $(CFLAGS) $(WARN) -MMD -MP -c $< -o $@
-include $(BUILD)/examples/precompiled.d
