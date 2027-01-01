CC ?= cc
CFLAGS ?= -std=c11 -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror -O2
CPPFLAGS ?= -Iinclude

BUILD_DIR := build
SRC_DIR := src
TEST_DIR := tests

SOURCES := $(SRC_DIR)/main.c $(SRC_DIR)/database.c $(SRC_DIR)/btree.c $(SRC_DIR)/pager.c $(SRC_DIR)/parser.c
OBJECTS := $(SOURCES:$(SRC_DIR)/%.c=$(BUILD_DIR)/%.o)
TARGET := $(BUILD_DIR)/sqlite-c
TEST_TARGET := $(BUILD_DIR)/test_database
PATH_CPPFLAGS := -DSQLITE_C_BUILD_DIR=\"$(BUILD_DIR)\"
TEST_CPPFLAGS := -DPAGER_TEST_FAULTS $(PATH_CPPFLAGS)
HEADERS := $(wildcard include/*.h $(SRC_DIR)/*.h)
BUILD_OPTIONS := $(CC) | $(CFLAGS) | $(CPPFLAGS) | $(PATH_CPPFLAGS) | $(TEST_CPPFLAGS)
OPTIONS_FILE := $(BUILD_DIR)/.compile-options

.PHONY: all clean test benchmark compare examples

SQLITE_DIR ?=

all: $(TARGET)

# Changing the savepoint limit changes the size of Statement. Rebuild the
# parser, its callers and the test binaries together when options change.
# A phony prerequisite also works with coarse filesystem timestamps and
# older GNU Make versions without the file function.
ifneq ($(file <$(OPTIONS_FILE)),$(BUILD_OPTIONS))
.PHONY: $(OPTIONS_FILE)
endif
$(OPTIONS_FILE): | $(BUILD_DIR)
ifeq ($(findstring n,$(firstword -$(MAKEFLAGS))),)
	@$(file >$@,$(BUILD_OPTIONS))
endif

$(OBJECTS) $(TEST_TARGET) $(BUILD_DIR)/test_pager $(BUILD_DIR)/test_parser \
    $(BUILD_DIR)/benchmark $(BUILD_DIR)/embed $(BUILD_DIR)/compare: $(OPTIONS_FILE)

$(TARGET): $(OBJECTS) | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(OBJECTS) -o $@

$(BUILD_DIR)/main.o: APP_CPPFLAGS := $(PATH_CPPFLAGS)
$(BUILD_DIR)/%.o: $(SRC_DIR)/%.c $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(CPPFLAGS) $(APP_CPPFLAGS) -c $< -o $@

$(TEST_TARGET): $(TEST_DIR)/test_database.c $(SRC_DIR)/database.c $(SRC_DIR)/btree.c $(SRC_DIR)/pager.c $(HEADERS) $(TEST_DIR)/test_paths.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(CPPFLAGS) $(TEST_CPPFLAGS) $(filter %.c,$^) -o $@

$(BUILD_DIR)/test_pager: $(TEST_DIR)/test_pager.c $(SRC_DIR)/pager.c include/pager.h include/build_paths.h $(TEST_DIR)/test_paths.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(CPPFLAGS) $(TEST_CPPFLAGS) $(filter %.c,$^) -o $@

$(BUILD_DIR)/test_parser: $(TEST_DIR)/test_parser.c $(SRC_DIR)/parser.c $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(CPPFLAGS) $(filter %.c,$^) -o $@

test: $(TARGET) $(TEST_TARGET) $(BUILD_DIR)/test_pager $(BUILD_DIR)/test_parser
	$(TEST_TARGET)
	$(BUILD_DIR)/test_pager
	$(BUILD_DIR)/test_parser
	sh $(TEST_DIR)/test_shell.sh "$(TARGET)"

$(BUILD_DIR)/benchmark: bench/benchmark.c $(SRC_DIR)/database.c $(SRC_DIR)/btree.c $(SRC_DIR)/pager.c $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(CPPFLAGS) $(PATH_CPPFLAGS) $(filter %.c,$^) -o $@

benchmark: $(BUILD_DIR)/benchmark
	"$<"

$(BUILD_DIR)/sqlite3.o: | $(BUILD_DIR)
	@test -n "$(SQLITE_DIR)" || { echo "error: set SQLITE_DIR to the directory holding sqlite3.c and sqlite3.h from the SQLite amalgamation"; exit 1; }
	$(CC) -O2 -std=c11 -I$(SQLITE_DIR) -c $(SQLITE_DIR)/sqlite3.c -o $@

$(BUILD_DIR)/compare: bench/compare.c $(BUILD_DIR)/database.o $(BUILD_DIR)/btree.o $(BUILD_DIR)/pager.o $(BUILD_DIR)/sqlite3.o | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(CPPFLAGS) $(PATH_CPPFLAGS) -I$(SQLITE_DIR) bench/compare.c $(BUILD_DIR)/database.o $(BUILD_DIR)/btree.o $(BUILD_DIR)/pager.o $(BUILD_DIR)/sqlite3.o -o $@ -lpthread -ldl

compare: $(BUILD_DIR)/compare
	"$<"

$(BUILD_DIR)/embed: examples/embed.c $(BUILD_DIR)/database.o $(BUILD_DIR)/btree.o $(BUILD_DIR)/pager.o | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(CPPFLAGS) $(PATH_CPPFLAGS) examples/embed.c $(BUILD_DIR)/database.o $(BUILD_DIR)/btree.o $(BUILD_DIR)/pager.o -o $@

examples: $(BUILD_DIR)/embed

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

clean:
	rm -rf $(BUILD_DIR)
