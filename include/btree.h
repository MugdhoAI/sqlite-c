#ifndef BTREE_H
#define BTREE_H

#include <stddef.h>

#include "pager.h"
#include "sqlite.h"

typedef enum {
    BTREE_OK = 0,
    BTREE_INVALID_ARGUMENT,
    BTREE_IO_ERROR,
    BTREE_DUPLICATE_KEY,
    BTREE_TABLE_FULL,
    BTREE_CORRUPT,
    BTREE_ROW_NOT_FOUND,
    BTREE_NESTED_TRANSACTION,
    BTREE_NO_TRANSACTION
} BTreeResult;

typedef struct BTree BTree;

BTree *btree_open(Pager *pager, BTreeResult *result);
BTreeResult btree_close(BTree *tree);
BTreeResult btree_flush(BTree *tree);

BTreeResult btree_begin(BTree *tree);
BTreeResult btree_commit(BTree *tree);
BTreeResult btree_rollback(BTree *tree);
int btree_in_transaction(const BTree *tree);

BTreeResult btree_insert(BTree *tree, const Row *row);
BTreeResult btree_update(BTree *tree, const Row *row, int set_username, int set_email);
BTreeResult btree_delete(BTree *tree, int id);
BTreeResult btree_find(const BTree *tree, int id, Row *row);
void btree_print(const BTree *tree);
size_t btree_size(const BTree *tree);

typedef struct BTreeCursor BTreeCursor;

BTreeCursor *btree_scan_begin(const BTree *tree, BTreeResult *result);
BTreeResult btree_scan_next(BTreeCursor *cursor, Row *row);
void btree_scan_close(BTreeCursor *cursor);

const char *btree_result_string(BTreeResult result);

#endif
