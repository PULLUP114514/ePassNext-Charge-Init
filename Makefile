CC ?= cc
HOSTCC ?= cc
HOST_PKG_CONFIG ?= pkg-config
PKG_CONFIG ?= pkg-config
CFLAGS ?= -O2
WARNINGS = -std=gnu11 -Wall -Wextra -Wformat=2
BUILD ?= build
SOURCES = src/main.c src/session.c src/power.c src/display.c src/animation.c
HEADERS = src/session.h src/power.h src/display.h src/animation.h
DRM_CFLAGS = $(shell $(PKG_CONFIG) --cflags libdrm)
DRM_LIBS = $(shell $(PKG_CONFIG) --libs libdrm)
TEST_FLAGS = -Isrc $(WARNINGS) -Werror -O2

.PHONY: all install check
all: $(BUILD)/charge-init

$(BUILD):
	mkdir -p "$@"

$(BUILD)/charge-init: $(SOURCES) $(HEADERS) | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $(DRM_CFLAGS) $(SOURCES) \
		$(LDFLAGS) $(DRM_LIBS) -lm $(LDLIBS) -o "$@"

install: $(BUILD)/charge-init
	install -D -m 0755 "$<" "$(DESTDIR)/sbin/charge-init"

$(BUILD)/animation-test: tests/animation_test.c src/animation.c src/animation.h | $(BUILD)
	$(HOSTCC) $(TEST_FLAGS) tests/animation_test.c src/animation.c -lm -o "$@"

$(BUILD)/session-test: tests/session_test.c src/session.c $(HEADERS) | $(BUILD)
	$(HOSTCC) $(TEST_FLAGS) tests/session_test.c src/session.c -o "$@"

$(BUILD)/power-test: tests/power_test.c src/power.c src/power.h | $(BUILD)
	$(HOSTCC) $(TEST_FLAGS) -DBMC_DIR='"."' tests/power_test.c src/power.c -o "$@"

$(BUILD)/init-test: tests/init_test.c src/main.c src/session.h | $(BUILD)
	$(HOSTCC) $(TEST_FLAGS) tests/init_test.c -o "$@"

$(BUILD)/display-test: tests/display_test.c src/display.c src/display.h src/animation.h src/session.h | $(BUILD)
	$(HOSTCC) $(TEST_FLAGS) $(shell $(HOST_PKG_CONFIG) --cflags libdrm) $< -o "$@"

check: $(BUILD)/session-test $(BUILD)/power-test $(BUILD)/animation-test $(BUILD)/init-test $(BUILD)/display-test
	$(BUILD)/display-test
	$(BUILD)/init-test
	$(BUILD)/session-test
	$(BUILD)/power-test
	$(BUILD)/animation-test

.PHONY: preview
preview: $(BUILD)/preview.mp4

$(BUILD)/preview.mp4: tests/preview.c src/animation.c src/animation.h | $(BUILD)
	$(HOSTCC) $(TEST_FLAGS) tests/preview.c src/animation.c -lm -o "$(BUILD)/preview"
	"$(BUILD)/preview" | ffmpeg -loglevel error -y -f rawvideo -pixel_format bgr0 \
		-video_size 720x1280 -framerate 30 -i - -pix_fmt yuv420p -c:v libx264 \
		-crf 16 -movflags +faststart "$@"
