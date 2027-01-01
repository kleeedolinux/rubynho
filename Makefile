CC ?= cc
AR ?= ar
BUILD ?= build
CFLAGS ?= -O3
WARN = -std=c11 -Wall -Wextra -Wpedantic
CPPFLAGS += -Iinclude -Isrc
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
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -MMD -MP -c $< -o $@
$(LIB): $(OBJECTS) Makefile
	$(RM) $@.tmp
	$(AR) rcs $@.tmp $(OBJECTS)
	mv $@.tmp $@
$(CLI): $(BUILD)/cli/main.o $(LIB)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)
$(BUILD)/tests/%: $(BUILD)/tests/%.o $(LIB)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)
$(EMBED): $(BUILD)/examples/embed.o $(LIB)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)
example: $(EMBED)
	$(EMBED)
unit: $(TESTS)
	@set -e; for t in $(TESTS); do echo "$$t"; "$$t"; done
test check: all unit example
	sh tests/cli/run.sh $(CLI)
	sh tests/compat/run.sh $(CLI) --strict
compat: all
	sh tests/compat/run.sh $(CLI) --strict
bench: all
	sh bench/run.sh $(CLI)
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
	$(CC) $(WARN) $(CFLAGS) -I$(BUILD)/dist -DRN_NO_NATIVE_JIT $(BUILD)/dist/rubynho.c examples/embed.c $(LDFLAGS) $(LDLIBS) -o $(BUILD)/dist/embed
	$(BUILD)/dist/embed
clean:
	$(RM) -r $(BUILD)/src $(BUILD)/tests $(BUILD)/cli $(BUILD)/examples $(BUILD)/sanitize $(BUILD)/gc-stress $(BUILD)/dist
	$(RM) $(CLI) $(LIB) $(EMBED)
.SECONDARY:
-include $(OBJECTS:.o=.d) $(BUILD)/cli/main.d $(BUILD)/examples/embed.d $(addsuffix .d,$(TESTS))
