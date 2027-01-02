# The P4's debug console: tools/p4port.sh finds it by the P4's USB hub
# port, so the C6's tty (also an Espressif USB-serial/JTAG unit) is never
# opened by mistake. P4_CONSOLE overrides it and is checked the same way;
# an rfc2217:// URL (a badge forwarded over the network) is taken as given.
# PORT is not read on purpose: it used to default to /dev/ttyACM0, which on
# a Tanmatsu is often the C6.
P4_CONSOLE ?=
P4_FIND = tools/p4port.sh $(if $(P4_CONSOLE),--check '$(P4_CONSOLE)')
# In a recipe: the console into $$console, or stop.
CONSOLE_SH = $(if $(PORT),echo "note: PORT is not used here; P4_CONSOLE picks the console" >&2;) \
	console="$$($(P4_FIND))" || exit 1;
# Empty: badgelink talks to the P4 over USB directly (16d0:0f9a). On a
# Tanmatsu /dev/ttyACM* is the ESP32-C6 radio coprocessor, and opening
# it resets the radio and crashes the running badge -- so install / run
# never touch it unless BADGELINKPORT is set on purpose (a serial port,
# or host:port for a TCP proxy).
BADGELINKPORT ?=

SHELL := /usr/bin/env bash

# App installation settings
APP_SLUG_NAME ?= at.cavac.barista
APP_INSTALL_BASE_PATH ?= /sd/apps/
APP_INSTALL_PATH = $(APP_INSTALL_BASE_PATH)$(APP_SLUG_NAME)

# ESP-IDF tools path (needed for the RISC-V cross-compiler)
IDF_PATH ?= $(shell cat .IDF_PATH 2>/dev/null || echo `pwd`/esp-idf)
IDF_TOOLS_PATH ?= $(shell cat .IDF_TOOLS_PATH 2>/dev/null || echo `pwd`/esp-idf-tools)
IDF_VERSION ?= v6.0.2
IDF_GITHUB_ASSETS ?= dl.espressif.com/github_assets

# The ESP-IDF environment script. Only mode_badgelink needs it (for pyserial
# out of the IDF python env -- the app build itself just needs the toolchain
# via IDF_TOOLS_PATH). Honours an IDF_SOURCE already exported by the shell.
IDF_SOURCE ?= $(shell cat .IDF_PATH 2>/dev/null && echo '$(IDF_PATH)/export.sh' || test -d `pwd`/esp-idf && echo '$(IDF_PATH)/export.sh' || echo '$(HOME)/.espressif/tools/activate_idf_$(IDF_VERSION).sh')

export IDF_TOOLS_PATH
export IDF_GITHUB_ASSETS

BUILD ?= build

MAKEFLAGS += --silent

####

.PHONY: all
all: build

.PHONY: build
build:
	@echo "=== Building app.so ==="
	mkdir -p $(BUILD)
	cd $(BUILD) && cmake -DBARISTA_TESTKIT=$(if $(TESTKIT),ON,OFF) .. && make
	@echo "=== Build complete: $(BUILD)/app.so ==="

# SynthEngine3D, the 3D engine: not part of the template, added per app as a
# git submodule (CMakeLists.txt builds it when synthengine3D/ is there, and is
# untouched otherwise). Run this once in a new app that wants 3D; afterwards a
# fresh clone needs `git clone --recursive` or `git submodule update --init`.
ENGINE_URL ?= git@github.com:nullislandspace/synthengine3D.git
ENGINE_REF ?= main

.PHONY: engine
engine:
	if test -d synthengine3D; then \
	  echo "synthengine3D/ is already there -- 'git submodule update --remote synthengine3D' updates it"; exit 1; \
	fi
	git submodule add -b $(ENGINE_REF) $(ENGINE_URL) synthengine3D
	git submodule update --init --recursive synthengine3D
	@echo "=== SynthEngine3D added. Commit .gitmodules and synthengine3D, then #include \"synthengine3d.h\" ==="

# Test automation (main/testkit/devtest.h, tools/testrun.py). Opt-in:
# the app has to compile main/testkit/*.c and call devtest_start(). See
# README, "Automated device tests".
#
#   make testrun TEST="perf scene=title secs=20"      the app must be running
#   make cycle   TEST="shots scene=title ms=0,2500"   build, install, run, test
#   make testrefs    TEST="shots ..."                 cycle, then store the shot hashes as references
#   make testcompare TEST="shots ..."                 cycle, then compare against them
#   make recover                                      after a crash or a hang
#
# The app runs the test and returns to the launcher by itself, so the
# whole cycle is hands-free. Shot images stay on the SD card; the hashes
# come back over the console, which is what a regression check compares.
# TESTFLAGS=--fetch downloads the images too (slow).
TEST ?=
TESTFLAGS ?=
DUAL_CORE ?= 1

.PHONY: testrun cycle testrefs testcompare recover wait_console
# The console appears once the app runs (the badge leaves BadgeLink mode
# for it); p4port.sh says why if it does not.
wait_console:
	for i in $$(seq 1 30); do $(P4_FIND) >/dev/null 2>&1 && exit 0; sleep 1; done; \
	$(P4_FIND) >/dev/null || true; \
	echo "the P4's console did not appear in 30 s"; exit 1

testrun:
	$(CONSOLE_SH) source "$(IDF_SOURCE)" >/dev/null && \
	python3 -u tools/testrun.py --port "$$console" --badgelink-conn "$(BADGELINK_CONN)" $(TESTFLAGS) -- $(TEST)

cycle: build install run
	$(MAKE) wait_console
	$(MAKE) testrun

testrefs:
	$(MAKE) cycle TESTFLAGS="--capture-refs"

testcompare:
	$(MAKE) cycle TESTFLAGS="--compare"

recover:
	$(CONSOLE_SH) source "$(IDF_SOURCE)" >/dev/null && python3 tools/recover.py --port "$$console"

# Badgelink
.PHONY: badgelink
badgelink:
	rm -rf badgelink
	#git clone https://github.com/badgeteam/esp32-component-badgelink.git badgelink
	git clone https:///github.com/nullislandspace/esp32-component-badgelink.git badgelink
	cd badgelink/tools; ./install.sh

# The badgelink connection: none (USB, 16d0:0f9a) unless BADGELINKPORT is
# set; then --tcp for host:port (a TCP proxy), --port for a serial device --
# whose /dev/serial/by-path name has colons in it too.
BADGELINK_CONN := $(if $(BADGELINKPORT),$(if $(shell echo '$(BADGELINKPORT)' | grep -E '^[^/]+:[0-9]+$$'),--tcp,--port) $(BADGELINKPORT))

# Fast re-flash for testing: code + metadata only (app.so, modules/*.so,
# metadata.json, models.json). Icons and the large model .bin files are
# left untouched, so the slow BadgeLink model uploads are skipped.
.PHONY: flash
flash: modules
	@echo "=== Flashing code to device (icons and model .bin files untouched) ==="
	# BadgeLink mode: the moment to learn the P4's USB port (tools/p4port.sh).
	tools/p4port.sh --learn || true
	@echo "Creating directory $(APP_INSTALL_PATH)..."
	cd badgelink/tools; ./badgelink.sh $(BADGELINK_CONN) fs mkdir $(APP_INSTALL_PATH) || true
	@echo "Uploading metadata.json..."
	cd badgelink/tools; ./badgelink.sh $(BADGELINK_CONN) fs upload $(APP_INSTALL_PATH)/metadata.json ../../metadata/metadata.json
	@echo "Uploading app.so..."
	cd badgelink/tools; ./badgelink.sh $(BADGELINK_CONN) fs upload $(APP_INSTALL_PATH)/app.so ../../$(BUILD)/app.so
	@echo "Uploading modules..."
	cd badgelink/tools; ./badgelink.sh $(BADGELINK_CONN) fs mkdir $(APP_INSTALL_PATH)/modules || true
	for so in $(BUILD)/modules/*.so; do \
	  (cd badgelink/tools; ./badgelink.sh $(BADGELINK_CONN) fs upload $(APP_INSTALL_PATH)/modules/$$(basename $$so) ../../$$so) || exit 1; \
	done
	@echo "Uploading models.json..."
	cd badgelink/tools; ./badgelink.sh $(BADGELINK_CONN) fs upload $(APP_INSTALL_PATH)/models.json ../../models.json
	@echo "=== Flash complete ==="

.PHONY: install
install: flash
	@echo "=== Installing icons and model files to device ==="
	@echo "Uploading icon16.png..."
	cd badgelink/tools; ./badgelink.sh $(BADGELINK_CONN) fs upload $(APP_INSTALL_PATH)/icon16.png ../../metadata/icon16.png
	@echo "Uploading icon32.png..."
	cd badgelink/tools; ./badgelink.sh $(BADGELINK_CONN) fs upload $(APP_INSTALL_PATH)/icon32.png ../../metadata/icon32.png
	@echo "Uploading icon64.png..."
	cd badgelink/tools; ./badgelink.sh $(BADGELINK_CONN) fs upload $(APP_INSTALL_PATH)/icon64.png ../../metadata/icon64.png
	@echo "Uploading barista_model.bin..."
	cd badgelink/tools; ./badgelink.sh $(BADGELINK_CONN) fs upload $(APP_INSTALL_PATH)/barista_model.bin ../../models/barista/assets/model.bin
	@echo "Uploading tinystories_model.bin..."
	cd badgelink/tools; ./badgelink.sh $(BADGELINK_CONN) fs upload $(APP_INSTALL_PATH)/tinystories_model.bin ../../models/tinystories/assets/model.bin
	@echo "Uploading tanmatsuexpert_model.bin..."
	cd badgelink/tools; ./badgelink.sh $(BADGELINK_CONN) fs upload $(APP_INSTALL_PATH)/tanmatsuexpert_model.bin ../../models/tanmatsuexpert/assets/model.bin
	@echo "=== Installation complete ==="

GRACELOADER_SLUG ?= at.cavac.graceloader

.PHONY: run
run:
	cd badgelink/tools; ./badgelink.sh $(BADGELINK_CONN) start $(GRACELOADER_SLUG) $(APP_INSTALL_PATH)/app.so

# USB mode switching
#
# The device's USB peripheral is in one of two modes: BadgeLink (USB_DEVICE),
# which is what install / run need, or flash-and-monitor (USB_DEBUG). An
# `install` that fails to reach the device usually means the launcher left it
# in debug mode -- `make mode_badgelink` puts it back.
#
# Ask the firmware (in USB_DEBUG mode) to switch its USB into BadgeLink mode
# by sending the token "BADGELINK\n" on the USB-serial/JTAG peripheral. The
# launcher listens for it (see ../tanmatsu-launcher/main/usb_device.c), so
# this only works against firmware that implements the listener.
#
# The console is the P4's (tools/p4port.sh), or P4_CONSOLE: the P4's tty, or
# an rfc2217:// URL pointing at ../tanmatsu-badgefs/rfc2217proxy when the
# device is forwarded over the network.
.PHONY: mode_badgelink
mode_badgelink:
	$(CONSOLE_SH) source "$(IDF_SOURCE)" >/dev/null && \
	python3 -c "import serial, sys; s=serial.serial_for_url(sys.argv[1], timeout=1); s.write(b'BADGELINK\n'); s.flush(); sys.stdout.write(s.read(128).decode(errors='replace')); s.close()" "$$console"

# The other direction: ask the firmware (in BadgeLink mode) to switch its USB
# back to flash/monitor mode, through BadgeLink's own `mode` command. Uses the
# badgelink checkout that `make badgelink` creates, and the same BADGELINK_CONN
# as install / run, so it follows a networked device too.
BADGELINK_SH := badgelink/tools/badgelink.sh

.PHONY: mode_debug
mode_debug:
	if [ ! -x "$(BADGELINK_SH)" ]; then \
	  echo "$(BADGELINK_SH) not found -- run 'make badgelink' first"; \
	  exit 1; \
	fi; \
	echo "Using $(BADGELINK_SH)"; \
	"$(BADGELINK_SH)" $(BADGELINK_CONN) mode debug

APP_REPO_PATH ?= ../tanmatsu-app-repository/$(APP_SLUG_NAME)

.PHONY: apprepo
apprepo: modules
	@echo "=== Updating app repository ==="
	mkdir -p $(APP_REPO_PATH)
	cp metadata/metadata.json $(APP_REPO_PATH)/metadata.json
	cp metadata/icon16.png $(APP_REPO_PATH)/icon16.png
	cp metadata/icon32.png $(APP_REPO_PATH)/icon32.png
	cp metadata/icon64.png $(APP_REPO_PATH)/icon64.png
	cp $(BUILD)/app.so $(APP_REPO_PATH)/app.so
	mkdir -p $(APP_REPO_PATH)/modules
	cp $(BUILD)/modules/*.so $(APP_REPO_PATH)/modules/
	cp models.json $(APP_REPO_PATH)/models.json
	cp models/barista/assets/model.bin $(APP_REPO_PATH)/barista_model.bin
	cp models/tinystories/assets/model.bin $(APP_REPO_PATH)/tinystories_model.bin
	cp models/tanmatsuexpert/assets/model.bin $(APP_REPO_PATH)/tanmatsuexpert_model.bin
	# Fail if any asset promised by metadata.json is missing from the repo.
	@python3 -c "import json, os, sys; d=json.load(open('metadata/metadata.json')); missing=[a['source_file'] for app in d['application'] for a in app.get('assets', []) if not os.path.exists(os.path.join('$(APP_REPO_PATH)', a['source_file']))]; sys.exit('missing assets: ' + ','.join(missing)) if missing else print('apprepo check: all ' + str(sum(len(app.get('assets', [])) for app in d['application'])) + ' metadata assets present')"
	@echo "=== App repository updated at $(APP_REPO_PATH) ==="

# Preparation

.PHONY: prepare
prepare: sdk

.PHONY: sdk
sdk:
	if test -d "$(IDF_PATH)"; then echo -e "ESP-IDF target folder exists!\r\nPlease remove the folder or un-set the environment variable."; exit 1; fi
	if test -d "$(IDF_TOOLS_PATH)"; then echo -e "ESP-IDF tools target folder exists!\r\nPlease remove the folder or un-set the environment variable."; exit 1; fi
	git clone --recursive --branch "$(IDF_VERSION)" https://github.com/espressif/esp-idf.git "$(IDF_PATH)" --depth=1 --shallow-submodules
	cd "$(IDF_PATH)"; git submodule update --init --recursive
	cd "$(IDF_PATH)"; bash install.sh all

.PHONY: reinstallsdk
reinstallsdk:
	cd "$(IDF_PATH)"; bash install.sh all

.PHONY: removesdk
removesdk:
	rm -rf "$(IDF_PATH)"
	rm -rf "$(IDF_TOOLS_PATH)"

.PHONY: refreshsdk
refreshsdk: removesdk sdk

GRACELOADER_DIR ?= ../tanmatsu-graceloader
PYTHON ?= $(shell find $(IDF_TOOLS_PATH) -path '*python_env*' -name python 2>/dev/null | head -1)
PYTHON := $(if $(PYTHON),$(PYTHON),python3)

# Build-time stub libapp.so from app.so's defined dynamic symbols (same
# asm_lib approach as graceloader's symbol_export.sh for liball.so), so
# modules can link against the shared UI surface exported by app.so.
.PHONY: libapp
libapp: build
	@nm -D --defined-only $(BUILD)/app.so | awk '{print $$3}' | sed 's/@@.*//' | grep -v '^VER_' | sort -u > fakelib/libapp.symbols
	@assembler=$$(find $(IDF_TOOLS_PATH) -name riscv32-esp-elf-cc | head -1); \
	  test -n "$$assembler" || { echo "riscv32-esp-elf-cc not found"; exit 1; }; \
	  $(PYTHON) $(GRACELOADER_DIR)/main/symbol_export.py --symbols fakelib/libapp.symbols --lib fakelib/libapp.so --assembler "$$assembler" -F=-march=rv32imafc_zicsr_zifencei_zaamo_zalrsc_xesploop_xespv2p1 -F=-mabi=ilp32f; \
	  echo "libapp.so generated from app.so defined symbols"

# Build every models/*/ module into $(BUILD)/modules/<name>.so.
.PHONY: modules
modules: libapp
	@for d in models/*/; do \
	  name=$$(basename $$d); \
	  mkdir -p $(BUILD)/modules/$$name; \
	  (cd $(BUILD)/modules/$$name && cmake -DBARISTA_TESTKIT=$(if $(TESTKIT),ON,OFF) -DBARISTA_DUAL_CORE=$(DUAL_CORE) ../../../models/$$name && make) || exit 1; \
	  cp $(BUILD)/modules/$$name/$$name.so $(BUILD)/modules/$$name.so; \
	  echo "Built $(BUILD)/modules/$$name.so"; \
	done

# Virtual graceloader (../virtual-tanmatsu-graceloader): same app.so on an
# RV32 interpreter with an SDL window. Barista is staged by that repo's
# tools/stage-app.py from metadata.json (app.so + modules + models.json +
# icons + both model .bin files, disambiguated by parent directory).
#   make emu-run            build (testkit ON), stage, run until window closes
#   make emu-run EMU_SECS=20   ... and quit by itself after 20 s
#   make emu-test          run tools/emutests.txt (functional smoke only;
#                         performance numbers are device-only)
EMU_DIR ?= ../virtual-tanmatsu-graceloader
EMU_BIN ?= $(EMU_DIR)/build/graceloader-emulator
EMU_INT ?= $(EMU_DIR)/int
EMU_SD ?= $(EMU_DIR)/sd
EMU_CARD ?= $(EMU_DIR)/card
EMU_SECS ?= 0
EMU_GUEST_PATH = $(APP_INSTALL_PATH)/app.so
EMU_ARGS = --int $(EMU_INT) --sd $(EMU_SD) --card $(EMU_CARD) $(EMU_GUEST_PATH)

.PHONY: emu-build
emu-build:
	$(MAKE) -C $(EMU_DIR) build

.PHONY: emu-install
emu-install: TESTKIT := ON
emu-install: emu-build modules
	@echo "=== Staging Barista into the virtual card ==="
	python3 $(EMU_DIR)/tools/stage-app.py . --int $(EMU_INT) --sd $(EMU_SD)

.PHONY: emu-run
emu-run: emu-install
	@if [ "$(EMU_SECS)" -gt 0 ]; then \
	  timeout -k 2 "$(EMU_SECS)" "$(EMU_BIN)" $(EMU_ARGS) || test $$? -eq 124; \
	else \
	  "$(EMU_BIN)" $(EMU_ARGS); \
	fi

EMU_TEST_FILE ?= tools/emutests.txt
EMU_TEST_LOG ?= results/emulator/latest.log
EMU_TEST_SECS ?= 600

.PHONY: emu-test
emu-test: emu-install
	@mkdir -p $(dir $(EMU_TEST_LOG))
	@: > $(EMU_TEST_LOG)
	@n=0; fail=0; \
	 while IFS= read -r line; do \
	   case "$$line" in ''|'#'*) continue;; esac; \
	   n=$$((n+1)); \
	   echo "--- $$line"; \
	   out=$$(mktemp); \
	   printf '%s\n' "$$line" | tr ';' '\n' | timeout -k 2 $(EMU_TEST_SECS) "$(EMU_BIN)" $(EMU_ARGS) > "$$out" 2>&1; \
	   rc=$$?; \
	   cat "$$out" >> "$(EMU_TEST_LOG)"; \
	   grep -aE '@@SR-[A-Z]+@@' "$$out" | sed 's/^/    /'; \
	   rm -f "$$out"; \
	   if [ $$rc -ne 0 ] && [ $$rc -ne 124 ]; then echo "    exit $$rc"; fail=1; fi; \
	 done < $(EMU_TEST_FILE); \
	 echo "--- $$n test(s) -> $(EMU_TEST_LOG)"; \
	 grep -q 'picker: 3 model(s)' "$(EMU_TEST_LOG)" || { echo "FAIL: picker did not list 3 models"; fail=1; }; \
	 grep -q 'picker: launching Barista' "$(EMU_TEST_LOG)" || { echo "FAIL: Barista not launched"; fail=1; }; \
	 grep -q 'barista: \[' "$(EMU_TEST_LOG)" || { echo "FAIL: Barista generation did not report"; fail=1; }; \
	 grep -q 'picker: launching TinyStories' "$(EMU_TEST_LOG)" || { echo "FAIL: TinyStories not launched"; fail=1; }; \
	 grep -q 'tinystories: \[' "$(EMU_TEST_LOG)" || { echo "FAIL: TinyStories generation did not report"; fail=1; }; \
	 grep -q 'picker: launching Tanmatsu Expert' "$(EMU_TEST_LOG)" || { echo "FAIL: Tanmatsu Expert not launched"; fail=1; }; \
	 grep -q 'tanmatsuexpert: \[' "$(EMU_TEST_LOG)" || { echo "FAIL: Tanmatsu Expert generation did not report"; fail=1; }; \
	 test $$fail -eq 0

# Verification

.PHONY: verify
verify: build
	@echo "=== Verifying symbols ==="
	@MISSING=$$(comm -23 \
	  <(nm -D --undefined-only $(BUILD)/app.so | awk '{print $$2}' | sort -u) \
	  <(nm -D --defined-only fakelib/liball.so | awk '{print $$3}' | sort -u)); \
	if [ -n "$$MISSING" ]; then \
	  echo "ERROR: app.so requires symbols not in fakelib:"; \
	  echo "$$MISSING"; \
	  exit 1; \
	else \
	  echo "All symbols satisfied."; \
	fi

# Cleaning

# Regeneration check: rebuild the committed generated headers from the
# committed assets with the upstream tools and diff byte-for-byte.
# Requires a sibling esp32-ai checkout (ESP32_AI, default ../esp32-ai)
# at commit 52ebcbb; this is a check only, never a build step.
ESP32_AI ?= ../esp32-ai
# TinyStories vocab.h needs the `tokenizers` Python package (0.23.1);
# HF_PY defaults to the local venv used for Phase 12, fall back to python3.
HF_PY ?= /tmp/hfvenv/bin/python

.PHONY: check-generated
check-generated:
	@echo "=== Checking generated headers against committed assets ==="
	tmp=$$(mktemp -d); \
	python3 $(ESP32_AI)/firmware/esp32_barista/tools/generate_vocab_headers.py \
	  --vocab models/barista/assets/vocab.json \
	  --layout models/barista/assets/layout.json \
	  --out-dir $$tmp || exit 1; \
	python3 $(ESP32_AI)/firmware/esp32_barista/tools/generate_tokenizer_header.py \
	  --tokenizer models/barista/assets/tokenizer.json \
	  --out $$tmp/tokenizer_encoder.h || exit 1; \
	diff -r $$tmp models/barista/generated || { echo "generated headers differ from regeneration"; exit 1; }; \
	$(HF_PY) $(ESP32_AI)/firmware/esp32_tinystories/tools/generate_vocab.py \
	  --tokenizer models/tinystories/assets/tokenizer.json \
	  --out $$tmp/vocab.h || exit 1; \
	diff $$tmp/vocab.h models/tinystories/generated/vocab.h || { echo "tinystories vocab.h differs from regeneration"; exit 1; }; \
	rm -rf $$tmp; \
	echo "Generated headers byte-identical to regeneration."

.PHONY: clean
clean:
	rm -rf $(BUILD)

.PHONY: fullclean
fullclean: clean

# Formatting

.PHONY: format
format:
	find main/ -iname '*.h' -o -iname '*.c' -o -iname '*.cpp' | xargs clang-format -i
