# Builds the pilot (argus-pilot) and its tests (pilot-tests) for Android arm64 in the android-userland image (clang
# and bionic from Termux). Run through the top-level Makefile, which mounts this folder and the output folder. Objects and programs go to $(OUT).
#
# The game's NativeAOT runtime is reached only through runtime/ (game.hpp). The modules go into an archive, so a
# program links only what its modes reach. The game's classes of the pilot's own are made by
# game/hooks/callbacks_aot.cpp, and the game's cryptography is OpenSSL's (game/hooks/crypto.cpp).
OUT ?= out
CXX := clang++
# The modules, lowest first (README.md): runtime, game, jobs and observe, control, service; common beside them all.
MODULES := runtime common $(sort $(dir $(wildcard game/*/*.hpp jobs/*/*.hpp observe/*/*.hpp))) control service app
INCLUDES := $(addprefix -I,$(MODULES)) -Ithird_party/and64inlinehook -isystem third_party/json -isystem third_party/httplib
CXXFLAGS := -std=c++20 -O2 -g -fPIC -MMD -MP $(INCLUDES)
OURS := -Wall -Wextra -Wno-unused-parameter
# Third-party code builds as published, without our warnings.
THEIRS := -w

CORE := $(patsubst %.cpp,$(OUT)/%.o,$(wildcard common/*.cpp game/*/*.cpp jobs/*/*.cpp observe/*/*.cpp control/*.cpp service/*.cpp))
RUNTIME := $(patsubst %.cpp,$(OUT)/%.o,$(wildcard runtime/*.cpp)) $(OUT)/and64inlinehook.o
APP := $(OUT)/game/hooks/callbacks_aot.o $(OUT)/game/hooks/crypto.o

all: $(OUT)/argus-pilot $(OUT)/pilot-tests

$(OUT)/argus-pilot: $(OUT)/app/main.o $(OUT)/app/modes.o $(APP) $(RUNTIME) $(OUT)/libcore.a
	$(CXX) -rdynamic $^ -o $@ -ldl -lcrypto

# The tests: tests/*.cpp, written against the earlier runtime layer, run unchanged through tests/bridge (bridge.hpp,
# included ahead of each test file; bridge.cpp; its own main).
TESTS := $(patsubst %.cpp,$(OUT)/%.o,$(wildcard tests/*.cpp) $(wildcard tests/bridge/*.cpp))
TEST_FLAGS := -Itests -Itests/bridge -Ithird_party/doctest -DDOCTEST_CONFIG_NO_POSIX_SIGNALS -include tests/bridge/bridge.hpp

$(OUT)/pilot-tests: $(TESTS) $(APP) $(RUNTIME) $(OUT)/libcore.a
	$(CXX) -rdynamic $^ -o $@ -ldl -lcrypto

$(OUT)/tests/%.o: tests/%.cpp Makefile
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(TEST_FLAGS) $(OURS) -c $< -o $@

$(OUT)/libcore.a: $(filter-out $(APP),$(CORE))
	rm -f $@
	ar rcs $@ $^

$(OUT)/and64inlinehook.o: third_party/and64inlinehook/And64InlineHook.cpp Makefile
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(THEIRS) -c $< -o $@

$(OUT)/%.o: %.cpp Makefile
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(OURS) -c $< -o $@

-include $(shell find $(OUT) -name '*.d' 2>/dev/null)

# Every include that points up or across the layers (check-layers.sh); exits 1 on any.
layers:
	sh check-layers.sh

# clang-format (.clang-format) and clang-tidy (.clang-tidy) over our own files; exits 1 on any finding.
OUR_SOURCES := $(filter-out app/% tests/%,$(patsubst $(OUT)/%.o,%.cpp,$(CORE))) $(wildcard runtime/*.cpp app/*.cpp)
TEST_SOURCES := $(wildcard tests/*.cpp tests/bridge/*.cpp)
OUR_HEADERS := $(wildcard $(addsuffix /*.hpp,$(patsubst %/,%,$(MODULES)))) $(wildcard tests/*.hpp tests/bridge/*.hpp)

format-check:
	clang-format --dry-run -Werror $(OUR_SOURCES) $(TEST_SOURCES) $(OUR_HEADERS)

format:
	clang-format -i $(OUR_SOURCES) $(TEST_SOURCES) $(OUR_HEADERS)

tidy:
	printf '%s\n' $(OUR_SOURCES) | xargs -P "$$(nproc)" -I{} clang-tidy --quiet {} -- $(CXXFLAGS) $(OURS) 2>/dev/null

.PHONY: all layers format-check format tidy
