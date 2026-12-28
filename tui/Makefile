# sdm-tui: the SYSTEM-D dashboard in a terminal.
#   make            build ./build/sdm-tui
#   make test       build and run the tests
#   make install    install to $(PREFIX)/bin (default ~/.local)
#
# Needs a C++17 compiler, make and curl (curl is also what sdm-tui fetches with at run time).
# The only library is ArduinoJson (header-only, the version the firmware pins in platformio.ini): it is
# taken from ARDUINOJSON_DIR if you set it, else from PlatformIO's copy if the firmware was built here,
# else downloaded once into build/deps and checked against its SHA-256.

CXX      ?= g++
CXXFLAGS ?= -O2
PREFIX   ?= $(HOME)/.local
ROOT     := ..
BUILD    := build

AJ_VERSION := 7.4.3
AJ_SHA256  := ab5fbb8268b846b5f4bc5a5fee11bb2c96f7b8b846f5bef6540afb6a9cc76a5b
AJ_URL     := https://github.com/bblanchon/ArduinoJson/releases/download/v$(AJ_VERSION)/ArduinoJson-v$(AJ_VERSION).h
AJ_PIO     := $(firstword $(wildcard $(ROOT)/.pio/libdeps/*/ArduinoJson/src))
ifdef ARDUINOJSON_DIR
AJ_INC  := $(ARDUINOJSON_DIR)
AJ_DEP  :=
else ifneq ($(AJ_PIO),)
AJ_INC  := $(AJ_PIO)
AJ_DEP  :=
else
AJ_INC  := $(BUILD)/deps
AJ_DEP  := $(BUILD)/deps/ArduinoJson.h
endif

# The firmware's Arduino-free code, exactly the files its host tests and the mirror build compile.
# include/ is deliberately not on the include path: nothing here may read include/config.h.
SHARED := $(wildcard $(ROOT)/src/gfx/*.cpp $(ROOT)/src/ui/*.cpp $(ROOT)/src/metrics/*.cpp) \
          $(ROOT)/tools/mirror/poll.cpp $(ROOT)/tools/mirror/fetch.cpp
APP    := src/canvas.cpp src/palette.cpp src/config.cpp src/term.cpp src/source.cpp src/pages.cpp
TESTS  := $(wildcard tests/*.cpp)

INC    := -Isrc -I$(BUILD)/gen -I$(ROOT)/src -I$(ROOT)/tools/mirror -isystem $(AJ_INC)
BASE   := -std=c++17 -pthread $(CXXFLAGS) $(INC)
FLAGS  := $(BASE) -Wall -Wextra

obj = $(patsubst %.cpp,$(BUILD)/obj/%.o,$(subst $(ROOT)/,root/,$(1)))
SHARED_OBJ := $(call obj,$(SHARED))
APP_OBJ    := $(call obj,$(APP))
TEST_OBJ   := $(call obj,$(TESTS))
GEN        := $(BUILD)/gen/btop_default.inc $(BUILD)/gen/config_example.inc

all: $(BUILD)/sdm-tui

$(BUILD)/sdm-tui: $(SHARED_OBJ) $(APP_OBJ) $(call obj,src/main.cpp)
	$(CXX) $(FLAGS) $^ -o $@ $(LDFLAGS)

$(BUILD)/sdm-tui-tests: $(SHARED_OBJ) $(APP_OBJ) $(TEST_OBJ)
	$(CXX) $(FLAGS) $^ -o $@ $(LDFLAGS)

test: $(BUILD)/sdm-tui-tests $(BUILD)/sdm-tui
	$(BUILD)/sdm-tui-tests $(ROOT)
	python3 tests/end_to_end.py $(BUILD)/sdm-tui

# A text file as a C++ raw string literal, for #include.
define embed
	@mkdir -p $(dir $@)
	{ printf 'R"SDMRAW('; cat $<; printf ')SDMRAW"\n'; } > $@
endef
$(BUILD)/gen/btop_default.inc: $(ROOT)/third_party/btop/default_theme.txt
	$(embed)
$(BUILD)/gen/config_example.inc: config.example.toml
	$(embed)

$(BUILD)/deps/ArduinoJson.h:
	@mkdir -p $(dir $@)
	curl -fsSL -o $@.part $(AJ_URL)
	echo "$(AJ_SHA256)  $@.part" | sha256sum -c -
	mv $@.part $@

# The firmware's own files are built as its own build does: without this directory's extra warnings.
$(BUILD)/obj/root/%.o: $(ROOT)/%.cpp $(AJ_DEP)
	@mkdir -p $(dir $@)
	$(CXX) $(BASE) -MMD -MP -c $< -o $@

$(BUILD)/obj/%.o: %.cpp $(GEN) $(AJ_DEP)
	@mkdir -p $(dir $@)
	$(CXX) $(FLAGS) -MMD -MP -c $< -o $@

install: $(BUILD)/sdm-tui
	install -Dm755 $(BUILD)/sdm-tui $(DESTDIR)$(PREFIX)/bin/sdm-tui

clean:
	rm -rf $(BUILD)

.PHONY: all test install clean
-include $(shell find $(BUILD)/obj -name '*.d' 2>/dev/null)
