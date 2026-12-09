CXX := g++
CXXFLAGS := -std=c++20 -O2 -Wall -Wextra -Wpedantic -MMD -MP -Isrc
PKGS_UI := gtk+-3.0 cairo pangocairo gdk-pixbuf-2.0 x11 xcomposite xrender xfixes nlohmann_json
PKGS_CORE := nlohmann_json x11

UI_CFLAGS := $(shell pkg-config --cflags $(PKGS_UI))
UI_LIBS := $(shell pkg-config --libs $(PKGS_UI))
CORE_CFLAGS := $(shell pkg-config --cflags $(PKGS_CORE))
CORE_LIBS := $(shell pkg-config --libs $(PKGS_CORE))

BUILD_DIR := build
TARGET := i3tileview
TEST_TARGET := $(BUILD_DIR)/test_i3tileview

SRCS := \
	src/config.cpp \
	src/model.cpp \
	src/i3_ipc.cpp \
	src/capture.cpp \
	src/layout.cpp \
	src/renderer.cpp \
	src/ctl_socket.cpp \
	src/overlay.cpp \
	src/main.cpp

OBJS := $(patsubst src/%.cpp,$(BUILD_DIR)/%.o,$(SRCS))

TEST_SRCS := \
	src/config.cpp \
	src/model.cpp \
	src/layout.cpp \
	tests/test_i3tileview.cpp

TEST_OBJS := \
	$(BUILD_DIR)/config.o \
	$(BUILD_DIR)/model.o \
	$(BUILD_DIR)/layout.o \
	$(BUILD_DIR)/test_i3tileview.o

PREFIX ?= $(HOME)/.local
BINDIR ?= $(PREFIX)/bin
CONFDIR ?= $(HOME)/.config/i3tileview

.PHONY: all test install clean

all: $(TARGET)

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

$(BUILD_DIR)/%.o: src/%.cpp | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(UI_CFLAGS) -c $< -o $@

$(BUILD_DIR)/test_i3tileview.o: tests/test_i3tileview.cpp | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(CORE_CFLAGS) -c $< -o $@

$(TARGET): $(OBJS)
	$(CXX) $(CXXFLAGS) $^ -o $@ $(UI_LIBS)

$(TEST_TARGET): $(TEST_OBJS)
	$(CXX) $(CXXFLAGS) $^ -o $@ $(CORE_LIBS)

test: $(TEST_TARGET)
	./$(TEST_TARGET)

install: $(TARGET)
	install -Dm755 $(TARGET) $(BINDIR)/$(TARGET)
	@if [ ! -f "$(CONFDIR)/config.ini" ]; then \
		install -Dm644 config.ini.example "$(CONFDIR)/config.ini"; \
		echo "Installed default config to $(CONFDIR)/config.ini"; \
	else \
		echo "Preserving existing $(CONFDIR)/config.ini"; \
	fi

clean:
	rm -rf $(BUILD_DIR) $(TARGET)

-include $(OBJS:.o=.d) $(TEST_OBJS:.o=.d)
