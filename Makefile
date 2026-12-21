# Commands for building and flashing the firmware. Builds run in Docker (see README.md), so the only things needed are
# Docker and, for flashing from this computer, uv (https://docs.astral.sh/uv/). `make` alone lists the commands.

BOARDS := $(sort $(patsubst config/boards/%.defaults,%,$(wildcard config/boards/*.defaults)))

# BOARD    board preset, see config/boards/
# FLAVOR   matter (default), mqtt or zigbee
# OPTIONS  space separated NAME=value build settings, see README.md
# PORT     serial port, for example /dev/cu.usbmodem1101; esptool finds one if empty (monitor needs it)
BOARD   ?=
FLAVOR  ?= matter
OPTIONS ?=
PORT    ?=
CXX     ?= g++
PYTHON  ?= python3
MODE    ?= setup

CHIP = $(if $(findstring c6,$(BOARD)),esp32c6,esp32c5)
VERSION = $(or $(ODELIC_VERSION),$(shell head -n 1 version.txt))
NAME = dist/odelic-$(FLAVOR)-$(VERSION)-$(BOARD)
ESPTOOL = uvx esptool --chip $(CHIP) $(if $(PORT),--port $(PORT))

.DEFAULT_GOAL := help
# The Docker builds share one cache, so they run one after another.
.NOTPARALLEL:
.PHONY: help build flash flash-first monitor erase test preview clean need-board need-firmware

help:
	@echo "make build BOARD=<board> [FLAVOR=matter|mqtt|zigbee]  build in Docker, firmware goes to dist/ (BOARD=all: every board)"
	@echo "make flash BOARD=<board> [FLAVOR=...]        update a board, keeping its settings (optional PORT=...)"
	@echo "make flash-first BOARD=<board> [FLAVOR=...]  first install: overwrites everything, including settings"
	@echo "make monitor PORT=<port>                     show the serial log"
	@echo "make erase BOARD=<board>                     erase the whole flash, including settings and pairings"
	@echo "make test                                    run the host tests"
	@echo "make preview                                 serve the web page on this computer (MODE=normal)"
	@echo "make clean                                   delete build output"
	@echo
	@echo "Build settings: make build BOARD=xiao_esp32c6 OPTIONS=\"ODELIC_EXTERNAL_ANTENNA=y ODELIC_LED_GPIO=-1\""
	@echo "Boards: $(BOARDS)"

build:
	$(if $(BOARD),,$(error Set BOARD=<board> or BOARD=all. Boards: $(BOARDS)))
	scripts/docker-build.sh $(BOARD) "FLAVOR=$(FLAVOR) $(OPTIONS)"

flash: need-firmware
	$(ESPTOOL) write-flash 0x20000 $(NAME)-update.bin

flash-first: need-firmware
	$(ESPTOOL) write-flash 0x0 $(NAME).bin

erase: need-board
	$(ESPTOOL) erase-flash

monitor:
	$(if $(PORT),,$(error Set PORT=<serial port>))
	uvx --from pyserial python -m serial.tools.miniterm $(PORT) 115200

test:
	@mkdir -p build
	$(CXX) -std=gnu++17 -Wall -Wextra -Werror -fsanitize=address,undefined test/host_test.cpp -o build/host_test
	./build/host_test

preview:
	$(PYTHON) preview/serve.py --mode $(MODE)

clean:
	rm -rf build dist

need-board:
	$(if $(filter $(BOARD),$(BOARDS)),,$(error Set BOARD=<board>. Boards: $(BOARDS)))

need-firmware: need-board
	@test -f $(NAME).bin || { echo "Build it first: make build BOARD=$(BOARD) FLAVOR=$(FLAVOR)" >&2; exit 1; }
