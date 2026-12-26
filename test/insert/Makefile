include ../../config.mk

TARGET_NAME := insert
TARGET := $(BIN_DIR)/$(TARGET_NAME)
UNIT_OBJ_DIR := $(OBJ_DIR)/$(TARGET_NAME)
CPPFLAGS += -I$(ROOT_DIR)/utils/temp/src -Isrc -D_POSIX_C_SOURCE=200809L
UNIT_FLAGS := -std=c11 -Werror
UNIT_SRCS := main.c harness.c oracle.c scenarios.c extended.c sampling.c failures.c guard_buffer.c guarded.c
UNIT_OBJS := $(addprefix $(UNIT_OBJ_DIR)/src/,$(UNIT_SRCS:.c=.o))
IMAGE_OBJ := $(UNIT_OBJ_DIR)/common/temp_image.o
ORACLE_CHECK := $(UNIT_OBJ_DIR)/checks/oracle
SAMPLING_CHECK := $(UNIT_OBJ_DIR)/checks/sampling
GUARD_CHECK := $(UNIT_OBJ_DIR)/checks/guard_buffer
GUARD_CHECK_OBJ := $(UNIT_OBJ_DIR)/checks/guard_buffer_impl.o

.PHONY: all check check-harness check-oracle check-sampling check-guard-buffer clean
all: $(TARGET)

$(TARGET): $(UNIT_OBJS) $(IMAGE_OBJ) $(PREREQ_OBJS)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(LDFLAGS) $^ $(LDLIBS) -o $@

$(UNIT_OBJ_DIR)/src/%.o: src/%.c $(wildcard src/*.h) $(TEST_HELPER_DIR)/node_layout.h $(wildcard $(CORE_DIR)/*.h) $(wildcard $(SRC_DIR)/*.h)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(UNIT_FLAGS) $(CPPFLAGS) -c $< -o $@

$(IMAGE_OBJ): ../../utils/temp/src/temp_image.c $(wildcard ../../utils/temp/src/*.h)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(UNIT_FLAGS) $(CPPFLAGS) -c $< -o $@

$(ORACLE_CHECK): checks/oracle.c src/oracle.c src/oracle.h $(TEST_HELPER_DIR)/node_layout.h
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(UNIT_FLAGS) $(CPPFLAGS) checks/oracle.c src/oracle.c -o $@

check-oracle: $(ORACLE_CHECK)
	$(ORACLE_CHECK)

$(SAMPLING_CHECK): checks/sampling.c src/sampling.c src/sampling.h $(IMAGE_OBJ)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(UNIT_FLAGS) $(CPPFLAGS) checks/sampling.c src/sampling.c $(IMAGE_OBJ) -o $@

check-sampling: $(SAMPLING_CHECK)
	$(SAMPLING_CHECK)

$(GUARD_CHECK_OBJ): src/guard_buffer.c src/guard_buffer.h
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(UNIT_FLAGS) $(CPPFLAGS) -Dmprotect=guard_test_mprotect -Dmunmap=guard_test_munmap -Dopen=guard_test_open -Dclose=guard_test_close -c $< -o $@

$(GUARD_CHECK): checks/guard_buffer.c src/guard_buffer.h $(GUARD_CHECK_OBJ)
	$(CC) $(CFLAGS) $(UNIT_FLAGS) $(CPPFLAGS) $< $(GUARD_CHECK_OBJ) -o $@

check-guard-buffer: $(GUARD_CHECK)
	$(GUARD_CHECK)

check-harness: all check-oracle check-sampling check-guard-buffer
	CC='$(CC)' python3 checks/integration.py

check: check-harness
	cd "$(ROOT_DIR)" && "$(TARGET)"

clean:
	rm -rf $(UNIT_OBJ_DIR) $(TARGET)
