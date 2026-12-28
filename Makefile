CC := clang
CFLAGS := -Wall -Wextra -O2 -pthread
OBJC_FLAGS := $(CFLAGS) -fobjc-arc
LDFLAGS := -pthread -framework IOKit -framework CoreFoundation
KEYS_LDFLAGS := $(LDFLAGS) -framework ApplicationServices
BRIDGE_LDFLAGS := $(KEYS_LDFLAGS) -framework AppKit

BUILD_DIR := build

USB_PROBE_BIN := $(BUILD_DIR)/usb_probe
USB_PROBE_SRC := tools/usb_probe.c tools/gip_report.c
USB_PROBE_HDR := tools/gip_report.h

MACOS_FOCUS_OBJ := $(BUILD_DIR)/macos_focus.o

BRIDGE_BIN := $(BUILD_DIR)/powera_bridge
BRIDGE_SRC := src/powera_bridge.c src/ws_server.c src/gip_usb.c src/keymap_profile.c src/cg_mapper.c
BRIDGE_HDR := src/ws_server.h src/gip_usb.h src/keymap_profile.h src/cg_mapper.h src/macos_focus.h

KEYS_BIN := $(BUILD_DIR)/powera_keys
KEYS_SRC := src/powera_keys.c src/gip_usb.c src/keymap_profile.c src/cg_mapper.c
KEYS_HDR := src/gip_usb.h src/keymap_profile.h src/cg_mapper.h

TEST_KEYS_BIN := $(BUILD_DIR)/test_powera_keys
TEST_KEYS_SRC := tests/test_powera_keys.c src/keymap_profile.c src/cg_mapper.c
TEST_KEYS_HDR := src/gip_usb.h src/keymap_profile.h src/cg_mapper.h src/macos_focus.h

.PHONY: all usb_probe powera_bridge powera_keys test clean

all: $(USB_PROBE_BIN) $(BRIDGE_BIN) $(KEYS_BIN)

usb_probe: $(USB_PROBE_BIN)

powera_bridge: $(BRIDGE_BIN)

powera_keys: $(KEYS_BIN)

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

$(MACOS_FOCUS_OBJ): src/macos_focus.m src/macos_focus.h | $(BUILD_DIR)
	$(CC) $(OBJC_FLAGS) -c src/macos_focus.m -o $@

$(USB_PROBE_BIN): $(USB_PROBE_SRC) $(USB_PROBE_HDR) | $(BUILD_DIR)
	$(CC) $(CFLAGS) -o $@ $(USB_PROBE_SRC) $(LDFLAGS)

$(BRIDGE_BIN): $(BRIDGE_SRC) $(BRIDGE_HDR) $(MACOS_FOCUS_OBJ) | $(BUILD_DIR)
	$(CC) $(CFLAGS) -o $@ $(BRIDGE_SRC) $(MACOS_FOCUS_OBJ) $(BRIDGE_LDFLAGS)

$(KEYS_BIN): $(KEYS_SRC) $(KEYS_HDR) | $(BUILD_DIR)
	$(CC) $(CFLAGS) -o $@ $(KEYS_SRC) $(KEYS_LDFLAGS)

$(TEST_KEYS_BIN): $(TEST_KEYS_SRC) $(TEST_KEYS_HDR) $(MACOS_FOCUS_OBJ) | $(BUILD_DIR)
	$(CC) $(CFLAGS) -o $@ $(TEST_KEYS_SRC) $(MACOS_FOCUS_OBJ) -framework CoreFoundation -framework ApplicationServices -framework AppKit

test: $(KEYS_BIN) $(TEST_KEYS_BIN)
	./$(TEST_KEYS_BIN)
	./$(KEYS_BIN) --validate-profile profiles/fps-wasd.json
	./$(KEYS_BIN) --validate-profile profiles/platformer-arrows.json
	./$(KEYS_BIN) --validate-profile profiles/desktop-media.json

clean:
	rm -rf $(BUILD_DIR)
