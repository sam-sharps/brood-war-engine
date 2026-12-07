.DEFAULT_GOAL := replay-browser

CXXFLAGS ?= -O2
CASC := external/CascLib
CASC_LIBRARY := $(CASC)/build/casc.framework/casc
CASC_FLAGS := -I$(CASC)/src -Wl,-rpath,@loader_path/../../external/CascLib/build
OPENBW_FLAGS := -Iexternal/openbw -Isrc/third_party
RENDERER := artifacts/render/openbw_render_frame
PROBE := artifacts/casc/casc_asset_probe
OPENBW_PATCH := patches/openbw/0001-openbw-remastered-compat-rollup.patch

.PHONY: deps replay-browser build-casclib build-openbw-renderer build-casc-probe test

deps:
	python3 scripts/prepare_deps.py

build-casclib: $(CASC_LIBRARY)

$(CASC_LIBRARY): | deps
	cmake -S $(CASC) -B $(CASC)/build -DCMAKE_BUILD_TYPE=Release -DCMAKE_POLICY_VERSION_MINIMUM=3.5
	cmake --build $(CASC)/build --parallel 4

build-openbw-renderer: $(RENDERER)

$(RENDERER): src/openbw_render_frame.cpp $(wildcard src/*.h) src/third_party/stb_image_write.h $(OPENBW_PATCH) $(CASC_LIBRARY)
	mkdir -p $(@D)
	$(CXX) -std=c++17 $(CXXFLAGS) $(OPENBW_FLAGS) $(CASC_FLAGS) $< $(CASC_LIBRARY) -o $@

build-casc-probe: $(PROBE)

$(PROBE): src/casc_asset_probe.cpp src/replay_asset_path.h $(CASC_LIBRARY)
	mkdir -p $(@D)
	$(CXX) -std=c++17 $(CXXFLAGS) $(CASC_FLAGS) $< $(CASC_LIBRARY) -o $@

replay-browser:
	python3 tools/replay-browser/build.py

test:
	go test ./cmd/screpsections

include scenarios/scenarios.mk

.PHONY: web
web: | deps
	python3 web/build.py

INSTALL ?= /Applications/StarCraft
PLAYBACK_TEST := build/local-playback-test
PLAYBACK_SOURCES := $(filter-out tools/replay-browser/BrowserEntry.swift,$(wildcard tools/replay-browser/*.swift))

$(PLAYBACK_TEST): $(PLAYBACK_SOURCES) tools/replay-browser/tests/LocalPlayback.swift
	mkdir -p $(@D)
	xcrun swiftc $(PLAYBACK_SOURCES) tools/replay-browser/tests/LocalPlayback.swift -o $@

.PHONY: test-local-playback
test-local-playback: replay-browser $(PLAYBACK_TEST)
	@test -f "$(REPLAY)" || { echo 'Set REPLAY to a local two-player melee replay.' >&2; exit 2; }
	$(PLAYBACK_TEST) "build/Brood War Replay Browser.app" "$(INSTALL)" "$(REPLAY)"
