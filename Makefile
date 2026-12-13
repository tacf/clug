# Convenience wrapper around CMake to build and run the renderers
#
#   make run-sw  [FONT=path.ttf] [RANGE=start,end] [RES=w,h]
#   make run-gpu [FONT=path.ttf] [TEXT=abc123]

BUILD_DIR  ?= build
BUILD_TYPE ?= Release
OUT_DIR    ?= $(BUILD_DIR)/out

# Defaults to the system sans-serif font
FONT  ?= $(shell fc-match -f '%{file}' sans 2>/dev/null)
RANGE ?= 65,90
RES   ?= 512,512
TEXT  ?=

BIN       := $(BUILD_DIR)/bin
FONT_COPY := $(OUT_DIR)/$(notdir $(FONT))
CLUG  := $(basename $(FONT_COPY)).sluggish

.PHONY: all build run-sw run-gpu clean

all: build

$(BUILD_DIR)/CMakeCache.txt:
	cmake -S . -B $(BUILD_DIR) -DCMAKE_BUILD_TYPE=$(BUILD_TYPE)

build: $(BUILD_DIR)/CMakeCache.txt
	cmake --build $(BUILD_DIR)

# fontgen writes next to its input, so work on a copy in OUT_DIR
$(CLUG): $(FONT) | build
	@test -n "$(FONT)" || { echo "No font found, pass FONT=path/to/font.ttf"; exit 1; }
	mkdir -p $(OUT_DIR)
	cp "$(FONT)" "$(FONT_COPY)"
	$(BIN)/fontgen "$(FONT_COPY)"

# Writes one .tga per code point into OUT_DIR
run-sw: build $(CLUG)
	$(BIN)/fontrender "$(CLUG)" -range=$(RANGE) -res=$(RES)
	@echo "Images written to $(OUT_DIR)"

run-gpu: build $(CLUG)
	@test -x $(BIN)/fontrendersdl3 || { echo "fontrendersdl3 was not built, is slangc installed?"; exit 1; }
	$(BIN)/fontrendersdl3 "$(CLUG)" "$(TEXT)"

clean:
	rm -rf $(BUILD_DIR)
