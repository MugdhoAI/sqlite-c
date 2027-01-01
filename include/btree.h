#ifndef BTREE_H
#define BTREE_H

#include <stddef.h>

#include "pager.h"
#include "sqlite.h"

/* The common fields and the sibling/right-child field occupy four words. */
#define BTREE_NODE_HEADER_SIZE (4U * sizeof(uint32_t))
#define BTREE_LEAF_MAX_CELLS ((PAGE_SIZE - BTREE_NODE_HEADER_SIZE) / SQLITE_ROW_SIZE)
#define BTREE_LEAF_MIN_CELLS ((BTREE_LEAF_MAX_CELLS + 1U) / 2U)
#define BTREE_INTERNAL_CELL_SIZE (2U * sizeof(uint32_t))
#define BTREE_INTERNAL_MAX_CELLS ((PAGE_SIZE - BTREE_NODE_HEADER_SIZE) / BTREE_INTERNAL_CELL_SIZE)
#define BTREE_INTERNAL_MIN_CHILDREN ((BTREE_INTERNAL_MAX_CELLS + 2U) / 2U)

typedef enum {
    BTREE_OK = 0,
    BTREE_INVALID_ARGUMENT,
    BTREE_IO_ERROR,
    BTREE_DUPLICATE_KEY,
    BTREE_TABLE_FULL,
    BTREE_CORRUPT,
    BTREE_ROW_NOT_FOUND,
    BTREE_NESTED_TRANSACTION,
    BTREE_NO_TRANSACTION,
    BTREE_INVALID_SAVEPOINT_NAME,
    BTREE_NO_SAVEPOINT
} BTreeResult;

typedef struct BTree BTree;

BTree *btree_open(Pager *pager, BTreeResult *result);
BTreeResult btree_close(BTree *tree);
BTreeResult btree_flush(BTree *tree);

BTreeResult btree_begin(BTree *tree);
BTreeResult btree_commit(BTree *tree);
BTreeResult btree_rollback(BTree *tree);
int btree_in_transaction(const BTree *tree);

/* Within BEGIN, the newest matching name wins. Rollback keeps the target,
 * release removes it, and both discard newer marks without ending BEGIN. */
BTreeResult btree_savepoint(BTree *tree, const char *name);
BTreeResult btree_rollback_to(BTree *tree, const char *name);
BTreeResult btree_release(BTree *tree, const char *name);

BTreeResult btree_insert(BTree *tree, const Row *row);
BTreeResult btree_update(BTree *tree, const Row *row, int set_username, int set_email);
BTreeResult btree_delete(BTree *tree, int id);
BTreeResult btree_find(const BTree *tree, int id, Row *row);
/* Reserve before-images for the leaves of a sorted set of matching IDs. */
BTreeResult btree_prepare_batch(BTree *tree, const int *ids, size_t count);
void btree_print(const BTree *tree);
size_t btree_size(const BTree *tree);

typedef struct BTreeCursor BTreeCursor;

BTreeCursor *btree_scan_begin(const BTree *tree, BTreeResult *result);
BTreeResult btree_scan_next(BTreeCursor *cursor, Row *row);
void btree_scan_close(BTreeCursor *cursor);

const char *btree_result_string(BTreeResult result);

#endif
