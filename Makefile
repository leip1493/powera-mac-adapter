CC := clang
CFLAGS := -Wall -Wextra -O2 -pthread
LDFLAGS := -pthread -framework IOKit -framework CoreFoundation

BUILD_DIR := build

USB_PROBE_BIN := $(BUILD_DIR)/usb_probe
USB_PROBE_SRC := tools/usb_probe.c tools/gip_report.c
USB_PROBE_HDR := tools/gip_report.h

BRIDGE_BIN := $(BUILD_DIR)/powera_bridge
BRIDGE_SRC := src/powera_bridge.c src/ws_server.c
BRIDGE_HDR := src/ws_server.h

.PHONY: all usb_probe powera_bridge clean

all: $(USB_PROBE_BIN) $(BRIDGE_BIN)

usb_probe: $(USB_PROBE_BIN)

powera_bridge: $(BRIDGE_BIN)

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

$(USB_PROBE_BIN): $(USB_PROBE_SRC) $(USB_PROBE_HDR) | $(BUILD_DIR)
	$(CC) $(CFLAGS) -o $@ $(USB_PROBE_SRC) $(LDFLAGS)

$(BRIDGE_BIN): $(BRIDGE_SRC) $(BRIDGE_HDR) | $(BUILD_DIR)
	$(CC) $(CFLAGS) -o $@ $(BRIDGE_SRC) $(LDFLAGS)

clean:
	rm -rf $(BUILD_DIR)
