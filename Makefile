CXX := g++
CC  := gcc

COMMON_FLAGS := -Wall -Wextra -MMD -MP
LDFLAGS      := -Wl,--as-needed -lraylib -lm

ifeq ($(DEBUG),1)
	OPT_FLAGS := -g -O0
	BUILD_DIR := build/debug
else
	OPT_FLAGS := -O2
	BUILD_DIR := build
endif

CXXFLAGS := -std=c++20 $(COMMON_FLAGS) $(OPT_FLAGS)
CFLAGS   := -std=c11 $(COMMON_FLAGS) $(OPT_FLAGS)

ifdef FILE
	SRC := $(patsubst $(CURDIR)/%,%,$(abspath $(FILE)))
	EXT := $(suffix $(SRC))
	BIN := $(BUILD_DIR)/$(basename $(SRC))
endif

.PHONY: help build run clean

help:
	@echo "Usage:"
	@echo "  make run   FILE=path/to/file.cpp  [DEBUG=1]"
	@echo "  make build FILE=path/to/file.cpp  [DEBUG=1]"
	@echo "  make clean"

ifdef FILE
-include $(BIN).d

$(BIN): $(SRC)
	@mkdir -p $(dir $@)
ifeq ($(EXT),.c)
	$(CC) $(CFLAGS) $< -o $@ $(LDFLAGS)
else ifneq ($(filter $(EXT),.cpp .cc .cxx),)
	$(CXX) $(CXXFLAGS) $< -o $@ $(LDFLAGS)
else
	@echo "Error: unsupported file extension '$(EXT)' for '$(SRC)'. Expected .c, .cpp, .cc, or .cxx" >&2
	@exit 1
endif

build: $(BIN)

run: $(BIN)
	@./$(BIN)
else
build run:
	@echo "Error: FILE is required. Example: make $@ FILE=path/to/file.cpp" >&2
	@exit 1
endif

clean:
	rm -rf build
