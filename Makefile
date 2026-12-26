include config.mk

# 1. Discover runnable tests by their Makefiles, excluding support directories
# such as test/helper/.
TEST_UNITS := $(notdir $(patsubst %/,%,$(dir $(wildcard test/*/Makefile))))
UTIL_UNITS := $(notdir $(patsubst %/,%,$(wildcard utils/*/)))

.PHONY: all clean $(TEST_UNITS) $(UTIL_UNITS)

# 2. General 'make' builds everything
all: $(TEST_UNITS) $(UTIL_UNITS)

# 3. Dynamic target creation
# This allows you to run 'make flush' or 'make node' directly from root
$(TEST_UNITS):
	@echo "Building test unit: $@"
	@$(MAKE) -C test/$@

# ... and 'make temp' for a utility directory
$(UTIL_UNITS):
	@echo "Building utility: $@"
	@$(MAKE) -C utils/$@

clean:
	@echo "Cleaning all units..."
	rm -rf $(OBJ_DIR) $(BIN_DIR)

# Unit builds share core objects. Let -j parallelize within each submake
# while keeping the units (and clean/build steps) in order.
.NOTPARALLEL:
.PHONY: test-fast test test-full test-build check-adversaries

check-adversaries: all
	@CC='$(CC)' python3 test/adversaries/check.py

# The integration drivers use the checkout's bin/ and obj/ directly.
# Always rebuild against the working tree, even after a header-only change.
test-build:
	@test "$(OBJ_DIR)" = "$(ROOT_DIR)/obj" && test "$(BIN_DIR)" = "$(ROOT_DIR)/bin" || \
	    { echo "Test profiles require the default obj/ and bin/ directories" >&2; exit 1; }
	@test -f core/bptree.h && test -f deps/unity/src/unity.c || \
	    { echo "Initialize the core and deps/unity submodules first" >&2; exit 1; }
	@echo "Testing core $$(git -C core describe --always --dirty 2>/dev/null || echo 'working tree')"
	@$(MAKE) -s clean
	@$(MAKE) -s all

test-fast test: test-build
	@python3 test/run.py $@
	@echo "$@: PASS"

# The integration drivers rely on Python assertions.
test-full: export PYTHONOPTIMIZE := 0
test-full: test-build
	@python3 -B test/test_run.py
	@python3 test/run.py $@
	@$(MAKE) -s -C test/insert check-harness
	@$(MAKE) -s -C test/search check
	@$(MAKE) -s -C test/node_split check-tools
	@echo "Running node split integration checks"
	@python3 test/node_split/checks/integration.py
	@CC='$(CC)' python3 test/adversaries/check.py
	@$(MAKE) -s -C utils/temp check
	@echo "$@: PASS"
