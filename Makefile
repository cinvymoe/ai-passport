# Convenience targets for local builds and remote flashing.
# Personal flashing-host details are never committed: put them in
# tools/flash-remote.local.env (gitignored); see tools/flash-remote.sh --help.

IMAGE  ?= build/FoloToy-AI-Passport-full.bin
# Empty DEVICE = flash whatever is connected, without a serial check.
# DEVICE=<n> opts in to the serial check against FLASH_SN_<n>.
DEVICE ?=

SERIAL_ARGS = $(if $(DEVICE),--device $(DEVICE),--allow-any-device)

.PHONY: help firmware flash-remote flash-remote-check

help:
	@printf '%s\n' \
		'ai-passport convenience targets:' \
		'  make firmware            Build and verify the merged firmware image' \
		'  make flash-remote       Copy and flash directly (no serial check by default)' \
		'  make flash-remote-check Copy + verify only (no flash; serial check with DEVICE=<n>)' \
		'' \
		'Variables:' \
		'  IMAGE=<path>   merged image (default $(IMAGE))' \
		'  DEVICE=<n>     optional: verify FLASH_SN_<n> before flashing' \
		'  ARGS="..."     extra options passed to tools/flash-remote.sh'

firmware:
	./tools/validate.sh --firmware

flash-remote:
	./tools/flash-remote.sh --image "$(IMAGE)" $(SERIAL_ARGS) $(ARGS)

flash-remote-check:
	./tools/flash-remote.sh --image "$(IMAGE)" $(SERIAL_ARGS) --check $(ARGS)
