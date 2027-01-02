# Andesite Linux. Needs a Linux host with root; see README.md or `make help`.
SHELL = /bin/bash
B := $(if $(ANDESITE_BUILD),$(ANDESITE_BUILD),build)
QUARRY = $(B)/host/bin/quarry
PKGS ?=

.PHONY: help bootstrap host packages repo iso run test lint clean distclean

help:
	@echo 'Andesite Linux build'
	@echo
	@echo '  make bootstrap   cross toolchain and the stage1 seed (once)'
	@echo '  make test-tools  exercise package tools without root'
	@echo '  make packages    build every package that is not up to date (PKGS="a b" for some)'
	@echo '  make repo        rebuild, sign and check the repository index'
	@echo '  make iso         live and installer image in build/images'
	@echo '  make run         boot the image in QEMU'
	@echo '  make test        lint, image planning, installer, initramfs, splash, sysuser, service, quarry'
	@echo '                   also boot tests if there is an image and daemon tests as root'
	@echo '  Quick checks without root or an ISO'
	@echo '  make test-image test-installer test-installer-ui test-initramfs test-boot-tools test-sysuser test-service test-splash test-debian'
	@echo '  make clean       remove work directories and images; keeps sources, seed and packages'
	@echo '  make distclean   remove build/ altogether'
	@echo
	@echo 'Root is needed for bootstrap, packages and images. Single packages: tools/mkpkg <name>.'

host: $(QUARRY)

# quarry for this machine: it signs the repository and assembles images.
$(QUARRY): $(wildcard src/quarry/*.c src/quarry/*.h src/quarry/vendor/*) src/quarry/Makefile
	$(MAKE) -C src/quarry O=$(abspath $(B))/host/obj/quarry STATIC= CFLAGS="-O2 -g"
	mkdir -p $(@D)
	cp $(B)/host/obj/quarry/quarry $@.new && mv $@.new $@

bootstrap: host
	bootstrap/stage0.sh
	bootstrap/stage1.sh

packages: $(QUARRY)
	tools/buildall $(PKGS)

repo: $(QUARRY)
	tools/mkrepo --app-icons --check --require-signature

iso: $(QUARRY)
	image/build

# The image plan uses the local repository index; no root or ISO tools needed.
.PHONY: test-image
test-image:
	python3 tests/image/test_plan.py
	python3 -B tests/image/test_run.py

test: test-image test-tools test-sysuser test-service test-splash test-debian

# Needs gpg, gpgv, curl, zstd and squashfs-tools. With QUARRY=PATH it installs what it made, too.
# Keep the original suites mandatory; standalone test_*.py fixtures join the same gate.
.PHONY: test-debian
test-debian:
	@[[ -d tests && ! -L tests && -d tests/debian && ! -L tests/debian ]] || { printf '%s\n' 'test-debian: expected regular tests/debian directory' >&2; exit 1; }; \
	  shopt -s nullglob; tests=(tests/debian/test_debian.py tests/debian/test_appimage.py); \
	  had_lc_all=$${LC_ALL+x}; old_lc_all=$${LC_ALL-}; export LC_ALL=C; \
	  extra=(tests/debian/test_*.py); \
	  if [[ $$had_lc_all ]]; then export LC_ALL="$$old_lc_all"; else unset LC_ALL; fi; \
	  for t in "$${extra[@]}"; do \
	    case "$$t" in tests/debian/test_debian.py|tests/debian/test_appimage.py) ;; *) tests+=("$$t");; esac; \
	  done; \
	  for t in "$${tests[@]}"; do \
	    [[ -f "$$t" && ! -L "$$t" ]] || { printf 'test-debian: not a regular test file: %s\n' "$$t" >&2; exit 1; }; \
	    printf '==> test-debian: %s\n' "$$t"; \
	    python3 -B "$$t" || exit 1; \
	  done

.PHONY: test-tools
test-tools:
	@[[ -d tests && ! -L tests && -d tests/tools && ! -L tests/tools ]] || { printf '%s\n' 'test-tools: expected regular tests/tools directory' >&2; exit 1; }; \
	  shopt -s nullglob; \
	  had_lc_all=$${LC_ALL+x}; old_lc_all=$${LC_ALL-}; export LC_ALL=C; \
	  tests=(tests/tools/test_*.py); \
	  if [[ $$had_lc_all ]]; then export LC_ALL="$$old_lc_all"; else unset LC_ALL; fi; \
	  (($${#tests[@]})) || { echo 'test-tools: no test modules found' >&2; exit 1; }; \
	  for t in "$${tests[@]}"; do \
	    [[ -f "$$t" && ! -L "$$t" ]] || { printf 'test-tools: not a regular test file: %s\n' "$$t" >&2; exit 1; }; \
	    printf '==> test-tools: %s\n' "$$t"; \
	    python3 -B "$$t" || exit 1; \
	  done

.PHONY: test-sysuser
test-sysuser:
	sh tests/sysuser/run.sh

.PHONY: test-service
test-service:
	python3 -B tests/service/test_service.py

.PHONY: test-splash
test-splash:
	$(MAKE) -C src/splash check

run:
	image/run

.PHONY: test-installer-ui
test: test-installer-ui

test-installer-ui:
	python3 -B tests/installer/test_text_ui.py
	python3 -B tests/installer/test_ui_password.py

.PHONY: test-installer-repo
test: test-installer-repo

test-installer-repo: $(QUARRY)
	bash tests/installer/check-local-repo.sh "$(abspath $(QUARRY))"

lint:
	tools/lint
	# A failed file listing or unreadable file must fail lint, not silently skip scripts.
	# Prefix names so "-" is a filename; grep status 1 just means no matches.
	set -o pipefail; git ls-files -z | \
	  xargs -0r bash -c 'files=(); for f; do files+=("./$$f"); done; \
	    grep -lZE "^#!/bin/(ba)?sh|^#!/usr/bin/env (ba)?sh" -- "$${files[@]}" || [ "$$?" -eq 1 ]' _ | \
	  xargs -0r shellcheck -S warning -e SC1090 --
	shellcheck -S warning packages/andesite-initramfs/init

.PHONY: test-installer test-boot-tools test-initramfs
test-installer:
	python3 -B tests/installer/test_installer.py

test-boot-tools:
	python3 -B tests/boot/test_harness.py
	python3 -B tests/boot/test_reader_output.py
	python3 -B tests/boot/test_serial_getty.py
	python3 -B tests/boot/test_boot_scripts.py

test-initramfs:
	python3 -B tests/initramfs/test_copytoram.py
	tests/initramfs/test_cmdline.sh
	tests/initramfs/test_kernel_hook.sh

test: lint test-installer test-boot-tools test-initramfs
	tests/quarry/run.sh
	@if [ $$(id -u) = 0 ]; then tests/daemon/run.sh; else echo 'not root: andesited tests skipped'; fi
	@if compgen -G '$(B)/images/*.iso' >/dev/null && [ -x tests/boot/run ]; then tests/boot/run; \
	else echo 'no image in build/images: boot tests skipped'; fi

# Bubblewrap isolates the trust-store paths from the host.
.PHONY: test-ca-certificates
test: test-ca-certificates

test-ca-certificates:
	tests/ca-certificates/run.sh

# Keep the selected directory in the environment, not in the shell source.
clean distclean: override export ANDESITE_CLEAN_DIR := $(B)
clean:
	rm -rf -- "$${ANDESITE_CLEAN_DIR:?}/work" "$$ANDESITE_CLEAN_DIR/images" \
		"$$ANDESITE_CLEAN_DIR/test" "$$ANDESITE_CLEAN_DIR/host"

distclean:
	rm -rf -- "$${ANDESITE_CLEAN_DIR:?}"
