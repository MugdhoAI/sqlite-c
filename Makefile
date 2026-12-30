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

.PHONY: all clean test benchmark compare examples

SQLITE_DIR ?=

all: $(TARGET)

$(TARGET): $(OBJECTS) | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(OBJECTS) -o $@

$(BUILD_DIR)/%.o: $(SRC_DIR)/%.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(CPPFLAGS) -c $< -o $@

$(TEST_TARGET): $(TEST_DIR)/test_database.c $(SRC_DIR)/database.c $(SRC_DIR)/btree.c $(SRC_DIR)/pager.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(CPPFLAGS) -DPAGER_TEST_FAULTS $^ -o $@

$(BUILD_DIR)/test_pager: $(TEST_DIR)/test_pager.c $(SRC_DIR)/pager.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(CPPFLAGS) -DPAGER_TEST_FAULTS $^ -o $@

$(BUILD_DIR)/test_parser: $(TEST_DIR)/test_parser.c $(SRC_DIR)/parser.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(CPPFLAGS) $^ -o $@

test: $(TARGET) $(TEST_TARGET) $(BUILD_DIR)/test_pager $(BUILD_DIR)/test_parser
	./$(TEST_TARGET)
	./$(BUILD_DIR)/test_pager
	./$(BUILD_DIR)/test_parser
	sh $(TEST_DIR)/test_shell.sh

$(BUILD_DIR)/benchmark: bench/benchmark.c $(SRC_DIR)/database.c $(SRC_DIR)/btree.c $(SRC_DIR)/pager.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(CPPFLAGS) $^ -o $@

benchmark: $(BUILD_DIR)/benchmark
	./$(BUILD_DIR)/benchmark

$(BUILD_DIR)/sqlite3.o: | $(BUILD_DIR)
	@test -n "$(SQLITE_DIR)" || { echo "error: set SQLITE_DIR to the directory holding sqlite3.c and sqlite3.h from the SQLite amalgamation"; exit 1; }
	$(CC) -O2 -std=c11 -I$(SQLITE_DIR) -c $(SQLITE_DIR)/sqlite3.c -o $@

$(BUILD_DIR)/compare: bench/compare.c $(BUILD_DIR)/database.o $(BUILD_DIR)/btree.o $(BUILD_DIR)/pager.o $(BUILD_DIR)/sqlite3.o | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(CPPFLAGS) -I$(SQLITE_DIR) bench/compare.c $(BUILD_DIR)/database.o $(BUILD_DIR)/btree.o $(BUILD_DIR)/pager.o $(BUILD_DIR)/sqlite3.o -o $@ -lpthread -ldl

compare: $(BUILD_DIR)/compare
	./$(BUILD_DIR)/compare

$(BUILD_DIR)/embed: examples/embed.c $(BUILD_DIR)/database.o $(BUILD_DIR)/btree.o $(BUILD_DIR)/pager.o | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(CPPFLAGS) examples/embed.c $(BUILD_DIR)/database.o $(BUILD_DIR)/btree.o $(BUILD_DIR)/pager.o -o $@

examples: $(BUILD_DIR)/embed

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

clean:
	rm -rf $(BUILD_DIR)
