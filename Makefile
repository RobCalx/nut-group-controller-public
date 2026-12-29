# SPDX-License-Identifier: GPL-2.0-or-later
CC ?= cc
CFLAGS ?= -O2 -g
WARN := -std=c17 -Wall -Wextra -Wpedantic -Wformat=2 -Wshadow -Wconversion -Wstrict-prototypes
BUILD := build

.PHONY: all test test-group test-config test-state test-state-store test-nut test-nut-native test-publish test-publish-native test-controller clean
all: $(BUILD)/test_group $(BUILD)/test_config $(BUILD)/test_state $(BUILD)/test_state_store $(BUILD)/test_nut $(BUILD)/test_publish $(BUILD)/test_controller

$(BUILD):
	mkdir -p $@

$(BUILD)/group.o: src/group.c src/group.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -MMD -MP -c $< -o $@

$(BUILD)/test_group.o: tests/test_group.c src/group.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -Isrc -MMD -MP -c $< -o $@

$(BUILD)/test_group: $(BUILD)/group.o $(BUILD)/test_group.o
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

$(BUILD)/config.o: src/config.c src/config.h src/group.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -MMD -MP -c $< -o $@

$(BUILD)/test_config.o: tests/test_config.c src/config.h src/group.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -Isrc -MMD -MP -c $< -o $@

$(BUILD)/test_config: $(BUILD)/config.o $(BUILD)/group.o $(BUILD)/test_config.o
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

$(BUILD)/state.o: src/state.c src/state.h src/config.h src/group.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -MMD -MP -c $< -o $@

$(BUILD)/test_state.o: tests/test_state.c src/state.h src/config.h src/group.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -Isrc -MMD -MP -c $< -o $@

$(BUILD)/test_state: $(BUILD)/state.o $(BUILD)/config.o $(BUILD)/group.o $(BUILD)/test_state.o
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

$(BUILD)/state_store.o: src/state_store.c src/state_store.h src/state.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -MMD -MP -c $< -o $@

$(BUILD)/test_state_store.o: tests/test_state_store.c src/state_store.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -Isrc -MMD -MP -c $< -o $@

$(BUILD)/test_state_store: $(BUILD)/state_store.o $(BUILD)/state.o $(BUILD)/config.o $(BUILD)/group.o $(BUILD)/test_state_store.o
	$(CC) $(LDFLAGS) -Wl,--wrap=write -Wl,--wrap=fsync -Wl,--wrap=renameat -o $@ $^ $(LDLIBS)

$(BUILD)/nut_values.o: src/nut_values.c src/nut.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -MMD -MP -c $< -o $@

$(BUILD)/nut_query_fake.o: src/nut_query.c src/nut.h src/nut_transport.h tests/fake_upsclient/upsclient.h | $(BUILD)
	$(CC) -Itests/fake_upsclient $(CPPFLAGS) $(CFLAGS) $(WARN) -MMD -MP -c $< -o $@

$(BUILD)/test_nut.o: tests/test_nut.c src/nut.h tests/fake_upsclient/upsclient.h | $(BUILD)
	$(CC) -Itests/fake_upsclient $(CPPFLAGS) $(CFLAGS) $(WARN) -Isrc -MMD -MP -c $< -o $@

$(BUILD)/test_nut: $(BUILD)/nut_query_fake.o $(BUILD)/nut_transport_fake.o $(BUILD)/nut_values.o $(BUILD)/config.o $(BUILD)/group.o $(BUILD)/test_nut.o $(BUILD)/startup.o
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

test-nut: $(BUILD)/test_nut
	./$(BUILD)/test_nut

PKG_CONFIG ?= pkg-config
NUT_CFLAGS = $(shell $(PKG_CONFIG) --cflags libupsclient)
NUT_LIBS = $(shell $(PKG_CONFIG) --libs libupsclient)
# Only the reviewed NUT 2.8.1 NSS build is a candidate for strict TLS.
# The adapter also checks the actual loaded client library before use.
NUT_TLS_CFLAGS = $(if $(and $(filter 2.8.1,$(shell $(PKG_CONFIG) --modversion libupsclient)),$(filter -lnss3,$(NUT_LIBS)),$(filter -lssl3,$(NUT_LIBS))),-DNGC_NUT_NSS_281=1)

$(BUILD)/nut_query.o: src/nut_query.c src/nut.h src/nut_transport.h | $(BUILD)
	$(PKG_CONFIG) --exists libupsclient
	$(CC) $(CPPFLAGS) $(NUT_CFLAGS) $(CFLAGS) $(WARN) -MMD -MP -c $< -o $@

$(BUILD)/nut_transport_fake.o: src/nut_transport.c src/nut_transport.h tests/fake_upsclient/upsclient.h | $(BUILD)
	$(CC) -Itests/fake_upsclient $(CPPFLAGS) $(CFLAGS) $(WARN) -MMD -MP -c $< -o $@

$(BUILD)/nut_transport.o: src/nut_transport.c src/nut_transport.h Makefile | $(BUILD)
	$(PKG_CONFIG) --exists libupsclient
	$(CC) $(CPPFLAGS) $(NUT_CFLAGS) $(NUT_TLS_CFLAGS) $(CFLAGS) $(WARN) -MMD -MP -c $< -o $@

-include $(BUILD)/nut_transport.d $(BUILD)/nut_transport_fake.d

$(BUILD)/test_nut_native.o: tests/test_nut_native.c src/nut.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -Isrc -MMD -MP -c $< -o $@

$(BUILD)/test_nut_native: $(BUILD)/nut_query.o $(BUILD)/nut_transport.o $(BUILD)/nut_values.o $(BUILD)/config.o $(BUILD)/group.o $(BUILD)/test_nut_native.o $(BUILD)/startup.o
	$(CC) $(LDFLAGS) -o $@ $^ $(NUT_LIBS) $(LDLIBS)

test-nut-native: $(BUILD)/test_nut_native
	python3 tests/test_nut_native.py ./$(BUILD)/test_nut_native

$(BUILD)/publish.o: src/publish.c src/publish.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -MMD -MP -c $< -o $@

$(BUILD)/test_publish.o: tests/test_publish.c src/publish.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -Isrc -MMD -MP -c $< -o $@

$(BUILD)/test_publish: $(BUILD)/publish.o $(BUILD)/test_publish.o
	$(CC) $(LDFLAGS) -Wl,--wrap=write -Wl,--wrap=fsync -Wl,--wrap=renameat -Wl,--wrap=futimens -o $@ $^ $(LDLIBS)

test-publish: $(BUILD)/test_publish
	./$(BUILD)/test_publish

$(BUILD)/test_publish_native.o: tests/test_publish_native.c src/publish.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -Isrc -MMD -MP -c $< -o $@

$(BUILD)/test_publish_native: $(BUILD)/publish.o $(BUILD)/test_publish_native.o
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

test-publish-native: $(BUILD)/test_publish_native
	python3 tests/test_publish_native.py ./$(BUILD)/test_publish_native

$(BUILD)/controller.o: src/controller.c src/controller.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -MMD -MP -c $< -o $@

$(BUILD)/test_controller.o: tests/test_controller.c src/controller.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -Isrc -MMD -MP -c $< -o $@

$(BUILD)/test_controller: $(BUILD)/controller.o $(BUILD)/state_store.o $(BUILD)/state.o $(BUILD)/publish.o $(BUILD)/nut_values.o $(BUILD)/config.o $(BUILD)/group.o $(BUILD)/test_controller.o
	$(CC) $(LDFLAGS) -Wl,--wrap=fsync -Wl,--wrap=renameat -o $@ $^ $(LDLIBS)

test-controller: $(BUILD)/test_controller
	./$(BUILD)/test_controller

test: test-group test-config test-state test-state-store test-nut test-publish test-controller
test-state-store: $(BUILD)/test_state_store
	./$(BUILD)/test_state_store

test-state: $(BUILD)/test_state
	./$(BUILD)/test_state

test-config: $(BUILD)/test_config
	./$(BUILD)/test_config

test-group: $(BUILD)/test_group
	./$(BUILD)/test_group

clean:
	rm -rf -- $(BUILD)

-include $(BUILD)/group.d $(BUILD)/test_group.d $(BUILD)/config.d $(BUILD)/test_config.d $(BUILD)/state.d $(BUILD)/test_state.d $(BUILD)/state_store.d $(BUILD)/test_state_store.d

-include $(BUILD)/nut_values.d $(BUILD)/nut_query_fake.d $(BUILD)/test_nut.d $(BUILD)/nut_query.d $(BUILD)/test_nut_native.d

-include $(BUILD)/publish.d $(BUILD)/test_publish.d $(BUILD)/test_publish_native.d

-include $(BUILD)/controller.d $(BUILD)/test_controller.d

.PHONY: test-runtime
all: $(BUILD)/test_runtime
RUNTIME_OBJS := $(addprefix $(BUILD)/,runtime.o controller.o state_store.o state.o publish.o nut_values.o config.o group.o status_view.o)
$(BUILD)/runtime.o: src/runtime.c src/runtime.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -MMD -MP -c $< -o $@

$(BUILD)/test_runtime.o: tests/test_runtime.c src/runtime.h | $(BUILD)
	$(CC) -Itests/fake_upsclient $(CPPFLAGS) $(CFLAGS) $(WARN) -Isrc -MMD -MP -c $< -o $@

$(BUILD)/test_runtime: $(RUNTIME_OBJS) $(BUILD)/status_record.o $(BUILD)/nut_query_fake.o $(BUILD)/nut_transport_fake.o $(BUILD)/test_runtime.o $(BUILD)/startup.o
	$(CC) $(LDFLAGS) -Wl,--wrap=clock_gettime -o $@ $^ $(LDLIBS)

test-runtime: $(BUILD)/test_runtime
	./$(BUILD)/test_runtime

test: test-runtime
-include $(BUILD)/runtime.d $(BUILD)/test_runtime.d

.PHONY: test-runtime-native
$(BUILD)/test_runtime_native.o: tests/test_runtime_native.c src/runtime.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -Isrc -MMD -MP -c $< -o $@

$(BUILD)/test_runtime_native: $(RUNTIME_OBJS) $(BUILD)/nut_query.o $(BUILD)/nut_transport.o $(BUILD)/test_runtime_native.o $(BUILD)/startup.o
	$(CC) $(LDFLAGS) -o $@ $^ $(NUT_LIBS) $(LDLIBS)

test-runtime-native: $(BUILD)/test_runtime_native
	python3 tests/test_runtime_native.py ./$(BUILD)/test_runtime_native

-include $(BUILD)/test_runtime_native.d

# The actual program always links the native NUT library. Offline tests
# remain independent of it and do not build/install a service.
.PHONY: program
all: program
program: $(BUILD)/nut-group-controller
$(BUILD)/main.o: src/main.c src/runtime.h src/startup.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -MMD -MP -c $< -o $@

$(BUILD)/startup.o: src/startup.c src/startup.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -MMD -MP -c $< -o $@

STATUS_OBJS := $(addprefix $(BUILD)/,status_record.o status_file.o status_format.o status_process.o)
$(BUILD)/nut-group-controller: $(RUNTIME_OBJS) $(STATUS_OBJS) $(BUILD)/startup.o $(BUILD)/main.o $(BUILD)/log.o $(BUILD)/nut_query.o $(BUILD)/nut_transport.o
	$(CC) $(LDFLAGS) -o $@ $^ $(NUT_LIBS) $(LDLIBS)

-include $(BUILD)/main.d $(BUILD)/startup.d

.PHONY: test-cli
$(BUILD)/cli_fake_nut.o: tests/cli_fake_nut.c tests/fake_upsclient/upsclient.h | $(BUILD)
	$(CC) -Itests/fake_upsclient $(CPPFLAGS) $(CFLAGS) $(WARN) -MMD -MP -c $< -o $@

$(BUILD)/test_cli: $(RUNTIME_OBJS) $(STATUS_OBJS) $(BUILD)/startup.o $(BUILD)/main.o $(BUILD)/log.o $(BUILD)/nut_query_fake.o $(BUILD)/nut_transport_fake.o $(BUILD)/cli_fake_nut.o
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

test-cli: $(BUILD)/test_cli
	python3 tests/test_cli.py ./$(BUILD)/test_cli

test: test-cli
-include $(BUILD)/cli_fake_nut.d

.PHONY: test-cli-native test-cli-live-native test-cli-off-native
test-cli-native: $(BUILD)/nut-group-controller
	python3 tests/test_cli_native.py ./$(BUILD)/nut-group-controller

test-cli-live-native: $(BUILD)/nut-group-controller
	python3 tests/test_cli_native.py ./$(BUILD)/nut-group-controller --live

test-cli-off-native: $(BUILD)/nut-group-controller
	python3 tests/test_cli_native.py ./$(BUILD)/nut-group-controller --ignore-off
	python3 tests/test_cli_native.py ./$(BUILD)/nut-group-controller --live --ignore-off

.PHONY: test-log
$(BUILD)/log.o: src/log.c src/log.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -MMD -MP -c $< -o $@
$(BUILD)/test_log.o: tests/test_log.c src/log.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -Isrc -MMD -MP -c $< -o $@
$(BUILD)/test_log: $(BUILD)/log.o $(BUILD)/test_log.o
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)
test-log: $(BUILD)/test_log
	./$(BUILD)/test_log
test: test-log
all: $(BUILD)/test_log
-include $(BUILD)/log.d $(BUILD)/test_log.d

.PHONY: test-unit
test-unit:
	python3 tests/test_unit.py packaging/systemd/nut-group-controller.service packaging/systemd/live.conf.example
test: test-unit

PACKAGE_VERSION ?= 1.1
.PHONY: deb test-package test-package-source
deb: program
	sh scripts/build-deb.sh "$(PACKAGE_VERSION)"
test-package-source:
	python3 tests/test_package.py
test-package: deb
	python3 tests/test_package.py "dist/nut-group-controller_$(PACKAGE_VERSION)_$$(dpkg --print-architecture).deb" "$(PACKAGE_VERSION)"
test: test-package-source

# Read-only status projection; no native library or service access.
.PHONY: test-status-view
$(BUILD)/status_view.o: src/status_view.c src/status_view.h src/group.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -MMD -MP -c $< -o $@
$(BUILD)/test_status_view.o: tests/test_status_view.c src/status_view.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -Isrc -MMD -MP -c $< -o $@
$(BUILD)/test_status_view: $(BUILD)/status_view.o $(BUILD)/group.o $(BUILD)/test_status_view.o
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)
test-status-view: $(BUILD)/test_status_view
	./$(BUILD)/test_status_view
test: test-status-view
-include $(BUILD)/status_view.d $(BUILD)/test_status_view.d

# Bounded diagnostic rendering; independent of the status transport.
.PHONY: test-status-format
$(BUILD)/status_format.o: src/status_format.c src/status_format.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -MMD -MP -c $< -o $@
$(BUILD)/test_status_format.o: tests/test_status_format.c src/status_format.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -Isrc -MMD -MP -c $< -o $@
$(BUILD)/test_status_format: $(BUILD)/nut_values.o $(BUILD)/group.o $(BUILD)/status_view.o $(BUILD)/status_format.o $(BUILD)/log.o $(BUILD)/test_status_format.o
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)
test-status-format: $(BUILD)/test_status_format
	./$(BUILD)/test_status_format
test: test-status-format
-include $(BUILD)/status_format.d $(BUILD)/test_status_format.d

# Ephemeral diagnostic codec with canonical configuration identity.
.PHONY: test-status-record
$(BUILD)/status_record.o: src/status_record.c src/status_record.h src/record_bytes.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -MMD -MP -c $< -o $@
$(BUILD)/test_status_record.o: tests/test_status_record.c src/status_record.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -Isrc -MMD -MP -c $< -o $@
$(BUILD)/test_status_record: $(BUILD)/nut_values.o $(BUILD)/status_record.o $(BUILD)/status_view.o $(BUILD)/state.o $(BUILD)/config.o $(BUILD)/group.o $(BUILD)/test_status_record.o
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)
test-status-record: $(BUILD)/test_status_record
	./$(BUILD)/test_status_record
test: test-status-record
-include $(BUILD)/status_record.d $(BUILD)/test_status_record.d

# Private ephemeral snapshot files, not controller.state or control.dev.
.PHONY: test-status-file
$(BUILD)/status_file.o: src/status_file.c src/status_file.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -MMD -MP -c $< -o $@
$(BUILD)/test_status_file.o: tests/test_status_file.c src/status_file.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -Isrc -MMD -MP -c $< -o $@
$(BUILD)/test_status_file: $(BUILD)/nut_values.o $(BUILD)/status_file.o $(BUILD)/status_record.o $(BUILD)/status_view.o $(BUILD)/state.o $(BUILD)/config.o $(BUILD)/group.o $(BUILD)/test_status_file.o
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)
test-status-file: $(BUILD)/test_status_file
	./$(BUILD)/test_status_file
test: test-status-file
-include $(BUILD)/status_file.d $(BUILD)/test_status_file.d

$(BUILD)/status_process.o: src/status_process.c src/status_process.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -MMD -MP -c $< -o $@
-include $(BUILD)/status_process.d

# Native NSS TLS contract probe, isolated real upsd/dummy-ups, not in offline tests.
.PHONY: test-tls-native
$(BUILD)/test_tls_native.o: tests/test_tls_native.c src/nut_transport.h | $(BUILD)
	$(PKG_CONFIG) --exists libupsclient
	$(CC) $(CPPFLAGS) $(NUT_CFLAGS) $(CFLAGS) $(WARN) -Isrc -MMD -MP -c $< -o $@

$(BUILD)/test_tls_native: $(BUILD)/test_tls_native.o $(BUILD)/nut_transport.o $(BUILD)/nut_query.o $(BUILD)/nut_values.o $(BUILD)/startup.o $(BUILD)/config.o $(BUILD)/group.o
	$(CC) $(LDFLAGS) -o $@ $^ $(NUT_LIBS) $(LDLIBS)

test-tls-native: $(BUILD)/test_tls_native
	python3 tests/test_tls_native.py ./$(BUILD)/test_tls_native

-include $(BUILD)/test_tls_native.d

# Native PLAIN->TLS transition procedure with the real controller and
# isolated real NUT, not in offline tests.
.PHONY: test-transition-native
test-transition-native: $(BUILD)/nut-group-controller
	python3 tests/test_transition_native.py ./$(BUILD)/nut-group-controller


# Real isolated TLS server outage during an active battery event.
.PHONY: test-tls-outage-native
test-tls-outage-native: $(BUILD)/nut-group-controller
	python3 tests/test_transition_native.py ./$(BUILD)/nut-group-controller --outage

# Read-only filesystem contract for the reviewed NSS client database.
.PHONY: test-tls-trust
$(BUILD)/test_tls_trust.o: tests/test_tls_trust.c src/startup.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -Isrc -MMD -MP -c $< -o $@

$(BUILD)/test_tls_trust: $(BUILD)/test_tls_trust.o $(BUILD)/startup.o $(BUILD)/config.o $(BUILD)/group.o
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

test-tls-trust: $(BUILD)/test_tls_trust
	./$(BUILD)/test_tls_trust

test: test-tls-trust
-include $(BUILD)/test_tls_trust.d

# Sequential release preflight; deliberately excludes privileged fixtures.
.PHONY: test-release
test-release:
	@set -eu; \
	    if [ "$$(id -u)" -eq 0 ]; then echo "Run release preflight as ordinary development user." >&2; exit 1; fi; \
	    dirty=$$(git status --porcelain --untracked-files=normal); \
	    if [ -n "$$dirty" ]; then echo "Release preflight requires a clean Git checkout." >&2; exit 1; fi; \
	    head=$$(git rev-parse HEAD); printf 'Release source: %s\n' "$$head"; \
	    $(MAKE) -j1 clean; \
	    $(MAKE) -j1 test; \
	    $(MAKE) -j1 test-nut-native; \
	    $(MAKE) -j1 test-publish-native; \
	    $(MAKE) -j1 test-runtime-native; \
	    $(MAKE) -j1 test-cli-native; \
	    $(MAKE) -j1 test-cli-live-native; \
	    $(MAKE) -j1 test-cli-off-native; \
	    $(MAKE) -j1 test-tls-native; \
	    $(MAKE) -j1 test-transition-native; \
	    $(MAKE) -j1 test-tls-outage-native; \
	    $(MAKE) -j1 test-package; \
	    dirty=$$(git status --porcelain --untracked-files=normal); \
	    if [ -n "$$dirty" ] || [ "$$(git rev-parse HEAD)" != "$$head" ]; then echo "Source changed during release preflight." >&2; exit 1; fi; \
	    printf 'Release source: %s\n' "$$head"; \
	    ./$(BUILD)/nut-group-controller --version; \
	    archive="dist/nut-group-controller_$(PACKAGE_VERSION)_$$(dpkg --print-architecture).deb"; \
	    dpkg-deb -f "$$archive" Package Version Architecture; \
	    sha256sum "$$archive"; \
	    echo "Ordinary-user release preflight: PASS (no installation performed)"
