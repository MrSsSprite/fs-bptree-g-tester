include ../../config.mk

TARGET_NAME := find
TARGET := $(BIN_DIR)/$(TARGET_NAME)
UNIT_OBJ_DIR := $(OBJ_DIR)/$(TARGET_NAME)
# The directory/name loader and quiet tool runner are shared with search.
SUPPORT_DIR := ../search/src
CPPFLAGS += -I$(ROOT_DIR)/utils/temp/src -I$(SUPPORT_DIR) -Isrc -D_POSIX_C_SOURCE=200809L -D_DARWIN_C_SOURCE=1
UNIT_FLAGS := -std=c99 -Werror
SRCS := main.c find.c failures.c values.c
UNIT_OBJS := $(addprefix $(UNIT_OBJ_DIR)/src/,$(SRCS:.c=.o))
SUPPORT_OBJS := $(addprefix $(UNIT_OBJ_DIR)/common/,templates.o tools.o temp_shape.o temp_image.o)

.PHONY: all check clean
all: $(TARGET)

$(TARGET): $(UNIT_OBJS) $(SUPPORT_OBJS) $(PREREQ_OBJS)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(LDFLAGS) $^ $(LDLIBS) -o $@

$(UNIT_OBJ_DIR)/src/%.o: src/%.c $(wildcard src/*.h) $(wildcard $(SUPPORT_DIR)/*.h) $(wildcard $(CORE_DIR)/*.h) $(wildcard $(SRC_DIR)/*.h)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(UNIT_FLAGS) $(CPPFLAGS) -c $< -o $@

$(UNIT_OBJ_DIR)/common/%.o: $(SUPPORT_DIR)/%.c $(wildcard $(SUPPORT_DIR)/*.h) $(wildcard ../../utils/temp/src/*.h)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(UNIT_FLAGS) $(CPPFLAGS) -c $< -o $@

$(UNIT_OBJ_DIR)/common/temp_shape.o: ../../utils/temp/src/temp_shape.c $(wildcard ../../utils/temp/src/*.h)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(UNIT_FLAGS) $(CPPFLAGS) -c $< -o $@

$(UNIT_OBJ_DIR)/common/temp_image.o: ../../utils/temp/src/temp_image.c $(wildcard ../../utils/temp/src/*.h)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(UNIT_FLAGS) $(CPPFLAGS) -c $< -o $@

check: all
	$(MAKE) -C $(ROOT_DIR)/utils/temp
	CC='$(CC)' python3 checks/integration.py

clean:
	rm -rf $(UNIT_OBJ_DIR) $(TARGET)
