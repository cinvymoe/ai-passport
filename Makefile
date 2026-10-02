# Convenience targets for local builds and remote flashing.
# Personal flashing-host details are never committed: put them in
# tools/flash-remote.local.env (gitignored); see tools/flash-remote.sh --help.

IMAGE  ?= build/FoloToy-AI-Passport-full.bin
DEVICE ?= 1

.PHONY: help firmware flash-remote flash-remote-check

help:
	@printf '%s\n' \
		'ai-passport convenience targets:' \
		'  make firmware            Build and verify the merged firmware image' \
		'  make flash-remote       Copy and flash the image on the remote flashing host' \
		'  make flash-remote-check Copy + verify + serial check only (no flash)' \
		'' \
		'Variables:' \
		'  IMAGE=<path>   merged image (default $(IMAGE))' \
		'  DEVICE=<n>     device number mapped to FLASH_SN_<n> in the local env file' \
		'  ARGS="..."     extra options passed to tools/flash-remote.sh'

firmware:
	./tools/validate.sh --firmware

flash-remote:
	./tools/flash-remote.sh --image "$(IMAGE)" $(if $(DEVICE),--device $(DEVICE),) $(ARGS)

flash-remote-check:
	./tools/flash-remote.sh --image "$(IMAGE)" $(if $(DEVICE),--device $(DEVICE),) --check $(ARGS)
