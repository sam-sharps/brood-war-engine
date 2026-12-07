SCENARIO_BIN := artifacts/scenarios
SCENARIO_FLAGS := -std=c++17 $(CXXFLAGS) -Iexternal/openbw -Isrc $(CASC_FLAGS)
SCENARIO_HEADERS := src/installed_game_data.h src/openbw_control_session.h src/openbw_modern_replay.h src/openbw_rush_opening.h

.PHONY: scenarios
scenarios: $(SCENARIO_BIN)/four-pool $(SCENARIO_BIN)/tank-expand $(SCENARIO_BIN)/nine-pool $(SCENARIO_BIN)/extract-map

$(SCENARIO_BIN)/four-pool: scenarios/asl-four-pool/controller.cpp $(SCENARIO_HEADERS) $(OPENBW_PATCH) $(CASC_LIBRARY)
	mkdir -p $(@D)
	$(CXX) $(SCENARIO_FLAGS) $< $(CASC_LIBRARY) -lz -o $@

$(SCENARIO_BIN)/tank-expand: scenarios/tank-expand/controller.cpp $(SCENARIO_BIN)/observer/bwgame.h scenarios/tank-expand/tank_expand.h scenarios/tank-expand/protoss_range.h $(SCENARIO_HEADERS) $(OPENBW_PATCH) $(CASC_LIBRARY)
	mkdir -p $(@D)
	$(CXX) -I$(SCENARIO_BIN)/observer -Iscenarios $(SCENARIO_FLAGS) $< $(CASC_LIBRARY) -lz -o $@

$(SCENARIO_BIN)/nine-pool: scenarios/nine-pool/controller.cpp $(wildcard scenarios/nine-pool/*.h) $(SCENARIO_BIN)/observer/bwgame.h $(SCENARIO_HEADERS) $(CASC_LIBRARY)
	mkdir -p $(@D)
	$(CXX) -I$(SCENARIO_BIN)/observer -Iscenarios $(SCENARIO_FLAGS) $< $(CASC_LIBRARY) -lz -o $@

$(SCENARIO_BIN)/observer/bwgame.h: scenarios/scout-vision.patch scenarios/sight_audit.h $(OPENBW_PATCH) | deps
	mkdir -p $(@D)
	patch -s -o $@.tmp external/openbw/bwgame.h scenarios/scout-vision.patch
	mv $@.tmp $@

$(SCENARIO_BIN)/extract-map: scenarios/extract_chk.cpp $(OPENBW_PATCH) | deps
	mkdir -p $(@D)
	$(CXX) -std=c++17 $(CXXFLAGS) -Iexternal/openbw $< -o $@

.PHONY: control-example
control-example: artifacts/control-example/train-worker $(SCENARIO_BIN)/extract-map

artifacts/control-example/train-worker: examples/train_worker.cpp src/installed_game_data.h src/openbw_control_session.h src/openbw_modern_replay.h $(OPENBW_PATCH) $(CASC_LIBRARY)
	mkdir -p $(@D)
	$(CXX) $(SCENARIO_FLAGS) $< $(CASC_LIBRARY) -lz -o $@
