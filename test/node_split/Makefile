include ../../config.mk

TARGET_NAME := node_split
TARGET      := $(BIN_DIR)/$(TARGET_NAME)

TU_SRC_DIR := src
SHAPE_SRC := ../../utils/temp/src/temp_shape.c
SHAPE_OBJ := $(OBJ_DIR)/$(TARGET_NAME)/common/temp_shape.o
PROGRESS_OBJ := $(OBJ_DIR)/test_util/progress.o
CORE_HEADERS := $(wildcard $(SRC_DIR)/*.h $(CORE_DIR)/*.h)
CPPFLAGS += -I$(ROOT_DIR)/utils/temp/src

SRCS += main.c templates.c temp_split.c split_sampler.c tools.c
SRCS_PATH = $(addprefix $(TU_SRC_DIR)/, $(SRCS))
OBJS := $(SRCS_PATH:%.c=$(OBJ_DIR)/$(TARGET_NAME)/%.o) $(SHAPE_OBJ) $(PREREQ_OBJS)

SAMPLER_TEST := $(BIN_DIR)/node_split_sampler
SAMPLER_TEST_OBJS := $(OBJ_DIR)/$(TARGET_NAME)/checks/sampler.o \
                     $(OBJ_DIR)/$(TARGET_NAME)/src/split_sampler.o $(SHAPE_OBJ) $(UNITY_OBJ)
LIFECYCLE_TEST := $(BIN_DIR)/node_split_lifecycle
LIFECYCLE_TEST_OBJS := $(OBJ_DIR)/$(TARGET_NAME)/checks/lifecycle.o \
                       $(OBJ_DIR)/$(TARGET_NAME)/src/temp_split.o \
                       $(OBJ_DIR)/$(TARGET_NAME)/src/split_sampler.o \
                       $(PROGRESS_OBJ) $(SHAPE_OBJ) $(UNITY_OBJ)
TEMPLATES_TEST := $(BIN_DIR)/node_split_templates
TEMPLATES_TEST_OBJS := $(OBJ_DIR)/$(TARGET_NAME)/checks/templates.o \
                       $(OBJ_DIR)/$(TARGET_NAME)/src/templates.o \
                       $(OBJ_DIR)/$(TARGET_NAME)/src/tools.o \
                       $(PROGRESS_OBJ) $(SHAPE_OBJ) $(UNITY_OBJ)

ROLLBACK_TEST := $(BIN_DIR)/node_split_rollback
ROLLBACK_DIR := $(OBJ_DIR)/$(TARGET_NAME)/rollback
INSERT_SRC := ../insert/src
ROLLBACK_OBJS := $(addprefix $(ROLLBACK_DIR)/,rollback.o harness.o oracle.o temp_image.o bptr_node.o) \
                 $(filter-out $(OBJ_DIR)/core/bptr_node.o,$(PREREQ_OBJS))

.PHONY: all check check-rollback check-tools clean

all: $(TARGET) $(SAMPLER_TEST) $(LIFECYCLE_TEST) $(TEMPLATES_TEST) $(ROLLBACK_TEST)

check: check-rollback check-tools

check-tools: all
	$(SAMPLER_TEST)
	python3 checks/lifecycle.py $(LIFECYCLE_TEST)
	python3 checks/templates.py $(TEMPLATES_TEST)

check-rollback: $(ROLLBACK_TEST)
	cd "$(ROOT_DIR)" && "$(ROLLBACK_TEST)"

$(ROLLBACK_TEST): $(ROLLBACK_OBJS)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(LDFLAGS) $^ $(LDLIBS) -o $@

# Redirect calls only in this private node object. The wrappers call the real
# cache and I/O objects, including during rollback. No linker --wrap required.
$(ROLLBACK_DIR)/bptr_node.o: $(SRC_DIR)/bptr_node.c $(CORE_HEADERS)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(CPPFLAGS) -Dbptr_io_fread_node=split_read \
	    -Dbptr_node_fetch=split_fetch -c $< -o $@

$(ROLLBACK_DIR)/rollback.o: checks/rollback.c src/bptr_static.h
$(ROLLBACK_DIR)/harness.o: $(INSERT_SRC)/harness.c
$(ROLLBACK_DIR)/oracle.o: $(INSERT_SRC)/oracle.c
$(ROLLBACK_DIR)/temp_image.o: ../../utils/temp/src/temp_image.c
$(addprefix $(ROLLBACK_DIR)/,rollback.o harness.o oracle.o temp_image.o): \
    $(INSERT_SRC)/harness.h $(INSERT_SRC)/oracle.h $(TEST_HELPER_DIR)/progress.h \
    $(TEST_HELPER_DIR)/node_layout.h \
    $(wildcard ../../utils/temp/src/*.h) $(CORE_HEADERS)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(CPPFLAGS) -I$(INSERT_SRC) -c $(filter %.c,$^) -o $@

$(SAMPLER_TEST): $(SAMPLER_TEST_OBJS)
	@mkdir -p $(@D)
	$(CC) $(SAMPLER_TEST_OBJS) -o $@

$(LIFECYCLE_TEST): $(LIFECYCLE_TEST_OBJS)
	@mkdir -p $(@D)
	$(CC) $(LIFECYCLE_TEST_OBJS) -o $@

$(TEMPLATES_TEST): $(TEMPLATES_TEST_OBJS)
	@mkdir -p $(@D)
	$(CC) $(TEMPLATES_TEST_OBJS) -o $@

$(TARGET): $(OBJS)
	@mkdir -p $(@D)
	$(CC) $(OBJS) -o $@

$(SHAPE_OBJ): $(SHAPE_SRC) ../../utils/temp/src/temp_shape.h ../../utils/temp/src/temp_full.h
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(CPPFLAGS) -c $< -o $@

# A submodule update can change struct bptr_node without touching the runner.
$(CORE_OBJS): $(CORE_HEADERS)
$(OBJ_DIR)/$(TARGET_NAME)/%.o: %.c src/templates.h src/tools.h src/split_sampler.h $(TEST_HELPER_DIR)/progress.h ../../utils/temp/src/temp_shape.h $(CORE_HEADERS)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(CPPFLAGS) -c $< -o $@

clean:
	rm -rf $(OBJ_DIR)/$(TARGET_NAME) $(TARGET) $(SAMPLER_TEST) $(LIFECYCLE_TEST) $(TEMPLATES_TEST) $(ROLLBACK_TEST)
