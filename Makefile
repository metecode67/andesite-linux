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
	@echo '  make packages    build every package that is not up to date (PKGS="a b" for some)'
	@echo '  make repo        rebuild, sign and check the repository index'
	@echo '  make iso         live and installer image in build/images'
	@echo '  make run         boot the image in QEMU'
	@echo '  make test        recipe lint, shellcheck, quarry tests; boot tests if there is an image'
	@echo '  make clean       remove work directories and images; keeps sources, seed and packages'
	@echo '  make distclean   remove build/ altogether'
	@echo
	@echo 'Everything but `make test` needs root. Single packages: tools/mkpkg <name>.'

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

test: test-image test-tools

.PHONY: test-tools
test-tools:
	for t in tests/tools/test_*.py; do python3 -B $$t || exit 1; done

run:
	image/run

.PHONY: test-installer-ui
test: test-installer-ui

test-installer-ui:
	python3 -B tests/installer/test_text_ui.py

.PHONY: test-installer-repo
test: test-installer-repo

test-installer-repo: $(QUARRY)
	bash tests/installer/check-local-repo.sh "$(abspath $(QUARRY))"

lint:
	tools/lint
	git ls-files -z | xargs -0 grep -lZE '^#!/bin/(ba)?sh|^#!/usr/bin/env (ba)?sh' | xargs -0r shellcheck -S warning -e SC1090

test: lint
	tests/quarry/run.sh
	@if [ $$(id -u) = 0 ]; then tests/daemon/run.sh; else echo 'not root: andesited tests skipped'; fi
	@if compgen -G '$(B)/images/*.iso' >/dev/null && [ -x tests/boot/run ]; then tests/boot/run; \
	else echo 'no image in build/images: boot tests skipped'; fi

# Bubblewrap isolates the trust-store paths from the host.
.PHONY: test-ca-certificates
test: test-ca-certificates

test-ca-certificates:
	tests/ca-certificates/run.sh

clean:
	rm -rf $(B)/work $(B)/images $(B)/test $(B)/host

distclean:
	rm -rf $(B)
