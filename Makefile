CC := clang
ARCH_FLAGS ?=
MACOSX_DEPLOYMENT_TARGET ?= 12.0
CFLAGS := -Wall -Wextra -O2 -pthread $(ARCH_FLAGS) -mmacosx-version-min=$(MACOSX_DEPLOYMENT_TARGET)
OBJC_FLAGS := $(CFLAGS) -fobjc-arc
LDFLAGS := $(ARCH_FLAGS) -mmacosx-version-min=$(MACOSX_DEPLOYMENT_TARGET) -pthread -framework IOKit -framework CoreFoundation
KEYS_LDFLAGS := $(LDFLAGS) -framework ApplicationServices
BRIDGE_LDFLAGS := $(KEYS_LDFLAGS) -framework AppKit

BUILD_DIR := build
APP_BUNDLE := $(BUILD_DIR)/PowerA MacAdapter.app
APP_MACOS := $(APP_BUNDLE)/Contents/MacOS
APP_RES := $(APP_BUNDLE)/Contents/Resources
APP_BIN := $(APP_MACOS)/PowerA MacAdapter
MENUBAR_BIN := $(BUILD_DIR)/powera_menubar

USB_PROBE_BIN := $(BUILD_DIR)/usb_probe
USB_PROBE_SRC := tools/usb_probe.c tools/gip_report.c
USB_PROBE_HDR := tools/gip_report.h

MACOS_FOCUS_OBJ := $(BUILD_DIR)/macos_focus.o
TESTER_WIN_OBJ := $(BUILD_DIR)/tester_window.o
MENUBAR_OBJ := $(BUILD_DIR)/powera_menubar.o

BRIDGE_BIN := $(BUILD_DIR)/powera_bridge
BRIDGE_SRC := src/powera_bridge.c src/ws_server.c src/gip_usb.c src/keymap_profile.c src/cg_mapper.c src/bridge_proto.c
BRIDGE_HDR := src/ws_server.h src/gip_usb.h src/keymap_profile.h src/cg_mapper.h src/macos_focus.h src/bridge_proto.h

KEYS_BIN := $(BUILD_DIR)/powera_keys
KEYS_SRC := src/powera_keys.c src/gip_usb.c src/keymap_profile.c src/cg_mapper.c
KEYS_HDR := src/gip_usb.h src/keymap_profile.h src/cg_mapper.h

MENUBAR_SRC := src/ws_server.c src/gip_usb.c src/keymap_profile.c src/cg_mapper.c src/bridge_proto.c
MENUBAR_HDR := $(BRIDGE_HDR)

TEST_KEYS_BIN := $(BUILD_DIR)/test_powera_keys
TEST_KEYS_SRC := tests/test_powera_keys.c src/keymap_profile.c src/cg_mapper.c
TEST_KEYS_HDR := src/gip_usb.h src/keymap_profile.h src/cg_mapper.h src/macos_focus.h

.PHONY: all usb_probe powera_bridge powera_keys app extensions dist cert update install-agent uninstall-agent test clean distclean

all: $(USB_PROBE_BIN) $(BRIDGE_BIN) $(KEYS_BIN) app

usb_probe: $(USB_PROBE_BIN)

powera_bridge: $(BRIDGE_BIN)

powera_keys: $(KEYS_BIN)

extensions:
	./scripts/build-extensions.sh

dist:
	./scripts/package-release.sh

app: $(MENUBAR_BIN) resources/Info.plist
	mkdir -p "$(APP_MACOS)" "$(APP_RES)/profiles"
	cp "$(MENUBAR_BIN)" "$(APP_BIN)"
	cp resources/Info.plist "$(APP_BUNDLE)/Contents/Info.plist"
	cp profiles/*.json "$(APP_RES)/profiles/"
	codesign --force --deep --sign - "$(APP_BUNDLE)"

cert:
	./scripts/setup-local-cert.sh

update: extensions
	./scripts/install-launchagent.sh

install-agent: app
	./scripts/install-launchagent.sh

uninstall-agent:
	./scripts/uninstall-launchagent.sh

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

$(MACOS_FOCUS_OBJ): src/macos_focus.m src/macos_focus.h | $(BUILD_DIR)
	$(CC) $(OBJC_FLAGS) -c src/macos_focus.m -o $@

$(TESTER_WIN_OBJ): src/tester_window.m src/tester_window.h src/gip_usb.h | $(BUILD_DIR)
	$(CC) $(OBJC_FLAGS) -c src/tester_window.m -o $@

$(MENUBAR_OBJ): src/powera_menubar.m src/tester_window.h $(MENUBAR_HDR) | $(BUILD_DIR)
	$(CC) $(OBJC_FLAGS) -c src/powera_menubar.m -o $@

$(USB_PROBE_BIN): $(USB_PROBE_SRC) $(USB_PROBE_HDR) | $(BUILD_DIR)
	$(CC) $(CFLAGS) -o $@ $(USB_PROBE_SRC) $(LDFLAGS)

$(BRIDGE_BIN): $(BRIDGE_SRC) $(BRIDGE_HDR) $(MACOS_FOCUS_OBJ) | $(BUILD_DIR)
	$(CC) $(CFLAGS) -o $@ $(BRIDGE_SRC) $(MACOS_FOCUS_OBJ) $(BRIDGE_LDFLAGS)

$(KEYS_BIN): $(KEYS_SRC) $(KEYS_HDR) | $(BUILD_DIR)
	$(CC) $(CFLAGS) -o $@ $(KEYS_SRC) $(KEYS_LDFLAGS)

$(MENUBAR_BIN): $(MENUBAR_SRC) $(MENUBAR_HDR) $(MACOS_FOCUS_OBJ) $(TESTER_WIN_OBJ) $(MENUBAR_OBJ) | $(BUILD_DIR)
	$(CC) $(CFLAGS) -o $@ $(MENUBAR_SRC) $(MACOS_FOCUS_OBJ) $(TESTER_WIN_OBJ) $(MENUBAR_OBJ) $(BRIDGE_LDFLAGS)

$(TEST_KEYS_BIN): $(TEST_KEYS_SRC) $(TEST_KEYS_HDR) $(MACOS_FOCUS_OBJ) | $(BUILD_DIR)
	$(CC) $(CFLAGS) -o $@ $(TEST_KEYS_SRC) $(MACOS_FOCUS_OBJ) -framework CoreFoundation -framework ApplicationServices -framework AppKit

test: $(KEYS_BIN) $(TEST_KEYS_BIN)
	./$(TEST_KEYS_BIN)
	./$(KEYS_BIN) --validate-profile profiles/fps-wasd.json
	./$(KEYS_BIN) --validate-profile profiles/platformer-arrows.json
	./$(KEYS_BIN) --validate-profile profiles/desktop-media.json

clean:
	rm -rf $(BUILD_DIR)

distclean: clean
	rm -rf dist
