#include "btree.h"
#include "savepoint_name.h"

#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    NODE_LEAF = 1,
    NODE_INTERNAL = 2
};

#define LEAF_CELL_SIZE SQLITE_ROW_SIZE
#define LEAF_MAX_CELLS BTREE_LEAF_MAX_CELLS
#define INTERNAL_CELL_SIZE BTREE_INTERNAL_CELL_SIZE
#define INTERNAL_MAX_CELLS BTREE_INTERNAL_MAX_CELLS
#define INTERNAL_MIN_CHILDREN BTREE_INTERNAL_MIN_CHILDREN
#define LEAF_SPLIT_LEFT BTREE_LEAF_MIN_CELLS
#define LEAF_SPLIT_RIGHT ((LEAF_MAX_CELLS + 1U) - LEAF_SPLIT_LEFT)
#define LEAF_MIN_CELLS LEAF_SPLIT_LEFT

#define META_MAGIC 0x53514c43U
#define META_VERSION 1U

/* Page zero uses little-endian words. Open, sync and commit must agree
 * on the fields restored from a savepoint, independent of struct layout. */
#define META_VERSION_OFFSET sizeof(uint32_t)
#define META_ROOT_OFFSET (2U * sizeof(uint32_t))
#define META_ROWS_OFFSET (3U * sizeof(uint32_t))
#define META_FREE_HEAD_OFFSET (4U * sizeof(uint32_t))
#define META_FREE_COUNT_OFFSET (5U * sizeof(uint32_t))

typedef struct Savepoint {
    char name[SQLITE_SAVEPOINT_NAME_MAX + 1U];
    PagerSnapshot *snapshot;
    uint32_t root_page;
    uint32_t row_count;
    uint32_t freelist_head;
    uint32_t freelist_count;
    struct Savepoint *older;
} Savepoint;

struct BTree {
    Pager *pager;
    uint32_t root_page;
    uint32_t row_count;
    uint32_t freelist_head;
    uint32_t freelist_count;
    int txn_active;
    int needs_rollback;
    size_t scan_generation;
    uint32_t snap_root_page;
    uint32_t snap_row_count;
    uint32_t snap_freelist_head;
    uint32_t snap_freelist_count;
    Savepoint *savepoints;
};

static void store_metadata(const BTree *tree, unsigned char *page);

static uint32_t read_u32(const unsigned char *source)
{
    return ((uint32_t)source[0]) |
           ((uint32_t)source[1] << 8U) |
           ((uint32_t)source[2] << 16U) |
           ((uint32_t)source[3] << 24U);
}

static void write_u32(unsigned char *destination, uint32_t value)
{
    destination[0] = (unsigned char)(value & 0xffU);
    destination[1] = (unsigned char)((value >> 8U) & 0xffU);
    destination[2] = (unsigned char)((value >> 16U) & 0xffU);
    destination[3] = (unsigned char)((value >> 24U) & 0xffU);
}

static void serialize_row(unsigned char *destination, const Row *row)
{
    write_u32(destination, (uint32_t)row->id);
    memcpy(destination + sizeof(uint32_t), row->username, SQLITE_USERNAME_MAX + 1U);
    memcpy(destination + sizeof(uint32_t) + SQLITE_USERNAME_MAX + 1U,
           row->email, SQLITE_EMAIL_MAX + 1U);
}

static void deserialize_row(Row *row, const unsigned char *source)
{
    row->id = (int)read_u32(source);
    memcpy(row->username, source + sizeof(uint32_t), SQLITE_USERNAME_MAX + 1U);
    memcpy(row->email,
           source + sizeof(uint32_t) + SQLITE_USERNAME_MAX + 1U,
           SQLITE_EMAIL_MAX + 1U);
    row->username[SQLITE_USERNAME_MAX] = '\0';
    row->email[SQLITE_EMAIL_MAX] = '\0';
}

static unsigned char *page_for(BTree *tree, uint32_t page_number, BTreeResult *result)
{
    PagerResult pager_result;
    unsigned char *page = pager_get_page(tree->pager, page_number, &pager_result);
    if (page == NULL) {
        *result = PAGER_OUT_OF_PAGES == pager_result ? BTREE_TABLE_FULL : BTREE_IO_ERROR;
        return NULL;
    }

    if (pager_mark_write(tree->pager, page_number, page) != PAGER_OK) {
        *result = BTREE_IO_ERROR;
        return NULL;
    }

    *result = BTREE_OK;
    return page;
}

static const unsigned char *const_page_for(const BTree *tree, uint32_t page_number,
                                           BTreeResult *result)
{
    if (tree->needs_rollback) {
        *result = BTREE_IO_ERROR;
        return NULL;
    }
    /* pager_get_page can allocate. A read must never extend the tree. */
    if (page_number >= tree->pager->num_pages) {
        *result = BTREE_CORRUPT;
        return NULL;
    }
    PagerResult pager_result;
    const unsigned char *page = pager_get_page(tree->pager, page_number, &pager_result);
    if (page == NULL) {
        *result = PAGER_OUT_OF_PAGES == pager_result ? BTREE_TABLE_FULL : BTREE_IO_ERROR;
        return NULL;
    }

    *result = BTREE_OK;
    return page;
}

static uint8_t node_type(const unsigned char *page)
{
    return page[0];
}

static void set_node_type(unsigned char *page, uint8_t type)
{
    page[0] = type;
}

static uint32_t node_parent(const unsigned char *page)
{
    return read_u32(page + 4U);
}

static void set_node_parent(unsigned char *page, uint32_t parent)
{
    write_u32(page + 4U, parent);
}

static uint32_t node_count(const unsigned char *page)
{
    return read_u32(page + 8U);
}

static void set_node_count(unsigned char *page, uint32_t count)
{
    write_u32(page + 8U, count);
}

static uint32_t leaf_next(const unsigned char *page)
{
    return read_u32(page + 12U);
}

static void set_leaf_next(unsigned char *page, uint32_t next)
{
    write_u32(page + 12U, next);
}

static unsigned char *leaf_cell(unsigned char *page, uint32_t index)
{
    return page + BTREE_NODE_HEADER_SIZE + ((size_t)index * LEAF_CELL_SIZE);
}

static const unsigned char *const_leaf_cell(const unsigned char *page, uint32_t index)
{
    return page + BTREE_NODE_HEADER_SIZE + ((size_t)index * LEAF_CELL_SIZE);
}

static uint32_t leaf_key(const unsigned char *page, uint32_t index)
{
    return read_u32(const_leaf_cell(page, index));
}

static unsigned char *internal_cell(unsigned char *page, uint32_t index)
{
    return page + BTREE_NODE_HEADER_SIZE + ((size_t)index * INTERNAL_CELL_SIZE);
}

static const unsigned char *const_internal_cell(const unsigned char *page, uint32_t index)
{
    return page + BTREE_NODE_HEADER_SIZE + ((size_t)index * INTERNAL_CELL_SIZE);
}

static uint32_t internal_child(const unsigned char *page, uint32_t index)
{
    return read_u32(const_internal_cell(page, index));
}

static uint32_t internal_key(const unsigned char *page, uint32_t index)
{
    return read_u32(const_internal_cell(page, index) + 4U);
}

static uint32_t internal_right_child(const unsigned char *page)
{
    return read_u32(page + 12U);
}

static void set_internal_right_child(unsigned char *page, uint32_t child)
{
    write_u32(page + 12U, child);
}

static void initialize_leaf(unsigned char *page, uint32_t parent)
{
    memset(page, 0, PAGE_SIZE);
    set_node_type(page, NODE_LEAF);
    set_node_parent(page, parent);
    set_node_count(page, 0);
    set_leaf_next(page, 0);
}

static uint32_t allocate_page(BTree *tree, BTreeResult *result)
{
    if (tree->freelist_head != 0U) {
        uint32_t page_number = tree->freelist_head;
        unsigned char *page = page_for(tree, page_number, result);
        if (page == NULL) {
            return 0;
        }

        /* A savepoint restore can evict page zero. Fetch it before unlinking
         * the free page so an I/O failure leaves the freelist intact. */
        unsigned char *meta = page_for(tree, 0U, result);
        if (meta == NULL) {
            return 0;
        }
        tree->freelist_head = read_u32(page);
        tree->freelist_count -= 1U;
        memset(page, 0, PAGE_SIZE);
        store_metadata(tree, meta);
        *result = BTREE_OK;
        return page_number;
    }

    uint32_t page_number = (uint32_t)tree->pager->num_pages;
    if (page_number >= TABLE_MAX_PAGES) {
        *result = BTREE_TABLE_FULL;
        return 0;
    }

    unsigned char *page = page_for(tree, page_number, result);
    if (page == NULL) {
        return 0;
    }

    memset(page, 0, PAGE_SIZE);
    return page_number;
}

static void store_metadata(const BTree *tree, unsigned char *page)
{
    write_u32(page, META_MAGIC);
    write_u32(page + META_VERSION_OFFSET, META_VERSION);
    write_u32(page + META_ROOT_OFFSET, tree->root_page);
    write_u32(page + META_ROWS_OFFSET, tree->row_count);
    write_u32(page + META_FREE_HEAD_OFFSET, tree->freelist_head);
    write_u32(page + META_FREE_COUNT_OFFSET, tree->freelist_count);
}

static BTreeResult write_metadata(BTree *tree)
{
    BTreeResult result;
    unsigned char *page = page_for(tree, 0, &result);
    if (page != NULL) {
        store_metadata(tree, page);
    }
    return result;
}

static BTreeResult sync_metadata_if_needed(BTree *tree)
{
    BTreeResult result;
    const unsigned char *page = const_page_for(tree, 0, &result);
    if (page == NULL) {
        return result;
    }

    if (read_u32(page) == META_MAGIC &&
        read_u32(page + META_VERSION_OFFSET) == META_VERSION &&
        read_u32(page + META_ROOT_OFFSET) == tree->root_page &&
        read_u32(page + META_ROWS_OFFSET) == tree->row_count &&
        read_u32(page + META_FREE_HEAD_OFFSET) == tree->freelist_head &&
        read_u32(page + META_FREE_COUNT_OFFSET) == tree->freelist_count) {
        return BTREE_OK;
    }

    return write_metadata(tree);
}

static uint32_t leaf_find_index(const unsigned char *page, int id)
{
    uint32_t low = 0;
    uint32_t high = node_count(page);

    while (low < high) {
        uint32_t middle = low + ((high - low) / 2U);
        uint32_t key = leaf_key(page, middle);

        if (key < (uint32_t)id) {
            low = middle + 1U;
        } else {
            high = middle;
        }
    }

    return low;
}

static uint32_t internal_child_index(const unsigned char *page, int id)
{
    uint32_t low = 0;
    uint32_t high = node_count(page);

    while (low < high) {
        uint32_t middle = low + ((high - low) / 2U);
        uint32_t key = internal_key(page, middle);

        if (key < (uint32_t)id) {
            low = middle + 1U;
        } else {
            high = middle;
        }
    }

    return low;
}

static uint32_t child_page_at(const unsigned char *page, uint32_t index)
{
    return index == node_count(page) ? internal_right_child(page) : internal_child(page, index);
}

static uint32_t max_key(const BTree *tree, uint32_t page_number, BTreeResult *result)
{
    const unsigned char *page = const_page_for(tree, page_number, result);
    if (page == NULL) {
        return 0;
    }

    if (node_type(page) == NODE_LEAF) {
        uint32_t count = node_count(page);
        return count == 0 ? 0 : leaf_key(page, count - 1U);
    }

    return max_key(tree, internal_right_child(page), result);
}

static BTreeResult update_parent_separator(BTree *tree, uint32_t page_number)
{
    uint32_t child = page_number;

    for (;;) {
        BTreeResult result;
        const unsigned char *child_page = const_page_for(tree, child, &result);
        if (child_page == NULL) {
            return result;
        }

        uint32_t parent_page = node_parent(child_page);
        if (parent_page == 0U) {
            return BTREE_OK;
        }

        const unsigned char *parent = const_page_for(tree, parent_page, &result);
        if (parent == NULL) {
            return result;
        }

        if (internal_right_child(parent) == child) {
            child = parent_page;
            continue;
        }

        uint32_t count = node_count(parent);
        uint32_t index = 0;
        while (index < count && internal_child(parent, index) != child) {
            ++index;
        }

        if (index >= count) {
            return BTREE_CORRUPT;
        }

        uint32_t new_separator = max_key(tree, child, &result);
        if (result != BTREE_OK) {
            return result;
        }

        if (internal_key(parent, index) == new_separator) {
            return BTREE_OK;
        }

        unsigned char *writable_parent = page_for(tree, parent_page, &result);
        if (writable_parent == NULL) {
            return result;
        }

        write_u32(internal_cell(writable_parent, index) + 4U, new_separator);
        return BTREE_OK;
    }
}

static BTreeResult internal_insert(BTree *tree, uint32_t parent_page,
                                   uint32_t left_child, uint32_t right_child)
{
    BTreeResult result;
    unsigned char *parent = page_for(tree, parent_page, &result);
    if (parent == NULL) {
        return result;
    }

    uint32_t count = node_count(parent);
    if (count >= INTERNAL_MAX_CELLS) {
        return BTREE_TABLE_FULL;
    }

    uint32_t insert_at = count;
    if (internal_right_child(parent) != left_child) {
        insert_at = 0;
        while (insert_at < count && internal_child(parent, insert_at) != left_child) {
            ++insert_at;
        }
        if (insert_at == count) {
            return BTREE_CORRUPT;
        }
    }

    uint32_t separator = max_key(tree, left_child, &result);
    if (result != BTREE_OK) {
        return result;
    }

    if (insert_at == count) {
        set_internal_right_child(parent, right_child);
        unsigned char *cell = internal_cell(parent, count);
        write_u32(cell, left_child);
        write_u32(cell + 4U, separator);
    } else {
        uint32_t right_separator = max_key(tree, right_child, &result);
        if (result != BTREE_OK) {
            return result;
        }

        uint32_t move_count = count - insert_at - 1U;
        if (move_count > 0U) {
            memmove(internal_cell(parent, insert_at + 2U),
                    internal_cell(parent, insert_at + 1U),
                    (size_t)move_count * INTERNAL_CELL_SIZE);
        }

        write_u32(internal_cell(parent, insert_at), left_child);
        write_u32(internal_cell(parent, insert_at) + 4U, separator);

        unsigned char *right_cell = internal_cell(parent, insert_at + 1U);
        write_u32(right_cell, right_child);
        write_u32(right_cell + 4U, right_separator);
    }

    set_node_count(parent, count + 1U);

    unsigned char *right = page_for(tree, right_child, &result);
    if (right == NULL) {
        return result;
    }
    set_node_parent(right, parent_page);

    return BTREE_OK;
}

static BTreeResult create_root_from_split(BTree *tree,
                                          uint32_t old_root,
                                          uint32_t right_child)
{
    BTreeResult result;
    unsigned char *root = page_for(tree, old_root, &result);
    if (root == NULL) {
        return result;
    }

    uint32_t left_child = allocate_page(tree, &result);
    if (result != BTREE_OK) {
        return result;
    }

    unsigned char *left = page_for(tree, left_child, &result);
    if (left == NULL) {
        return result;
    }

    memcpy(left, root, PAGE_SIZE);
    set_node_parent(left, old_root);

    unsigned char *right = page_for(tree, right_child, &result);
    if (right == NULL) {
        return result;
    }

    set_node_parent(right, old_root);
    set_node_type(root, NODE_INTERNAL);
    set_node_parent(root, 0);
    set_node_count(root, 1);
    write_u32(internal_cell(root, 0), left_child);
    write_u32(internal_cell(root, 0) + 4U, max_key(tree, left_child, &result));
    set_internal_right_child(root, right_child);

    if (result != BTREE_OK) {
        return result;
    }

    return BTREE_OK;
}

static BTreeResult split_leaf_pages(BTree *tree, uint32_t leaf_page,
                                    int id, const Row *row,
                                    uint32_t *new_page_out)
{
    BTreeResult result = BTREE_IO_ERROR;
    unsigned char *old_page = page_for(tree, leaf_page, &result);
    if (old_page == NULL) {
        return result;
    }

    uint32_t new_page_number = allocate_page(tree, &result);
    if (result != BTREE_OK) {
        return result;
    }
    *new_page_out = new_page_number;

    unsigned char *new_page = page_for(tree, new_page_number, &result);
    if (new_page == NULL) {
        return result;
    }

    uint32_t old_count = node_count(old_page);
    uint32_t insert_at = leaf_find_index(old_page, id);
    uint32_t parent = node_parent(old_page);
    uint32_t next = leaf_next(old_page);
    uint32_t left_count = LEAF_SPLIT_LEFT;
    uint32_t right_count = LEAF_SPLIT_RIGHT;

    if (insert_at == old_count) {
        left_count = old_count;
        right_count = 1U;
    } else if (insert_at == 0U) {
        left_count = 1U;
        right_count = old_count;
    }

    initialize_leaf(new_page, parent);

    if (insert_at < left_count) {
        memcpy(leaf_cell(new_page, 0U),
               const_leaf_cell(old_page, left_count - 1U),
               (size_t)right_count * LEAF_CELL_SIZE);

        uint32_t shift_count = (left_count - 1U) - insert_at;
        if (shift_count > 0U) {
            memmove(leaf_cell(old_page, insert_at + 1U),
                    leaf_cell(old_page, insert_at),
                    (size_t)shift_count * LEAF_CELL_SIZE);
        }
        serialize_row(leaf_cell(old_page, insert_at), row);
    } else {
        uint32_t right_insert = insert_at - left_count;
        if (right_insert > 0U) {
            memcpy(leaf_cell(new_page, 0U),
                   const_leaf_cell(old_page, left_count),
                   (size_t)right_insert * LEAF_CELL_SIZE);
        }
        serialize_row(leaf_cell(new_page, right_insert), row);

        uint32_t tail_count = old_count - insert_at;
        if (tail_count > 0U) {
            memcpy(leaf_cell(new_page, right_insert + 1U),
                   const_leaf_cell(old_page, insert_at),
                   (size_t)tail_count * LEAF_CELL_SIZE);
        }
    }

    if (old_count > left_count) {
        memset(leaf_cell(old_page, left_count), 0,
               (size_t)(old_count - left_count) * LEAF_CELL_SIZE);
    }

    set_node_count(old_page, left_count);
    set_leaf_next(old_page, new_page_number);
    set_node_count(new_page, right_count);
    set_leaf_next(new_page, next);

    return BTREE_OK;
}

static BTreeResult collect_children_with_pair(BTree *tree, uint32_t node_page,
                                              uint32_t left_child,
                                              uint32_t right_child,
                                              uint32_t *children,
                                              uint32_t *child_count)
{
    BTreeResult result;
    const unsigned char *page = const_page_for(tree, node_page, &result);
    if (page == NULL) {
        return result;
    }

    uint32_t count = node_count(page);
    uint32_t total = count + 1U;
    for (uint32_t i = 0; i < total; ++i) {
        children[i] = child_page_at(page, i);
    }

    uint32_t insert_at = 0;
    while (insert_at < total && children[insert_at] != left_child) {
        ++insert_at;
    }

    if (insert_at == total) {
        return BTREE_CORRUPT;
    }

    for (uint32_t i = total; i > insert_at + 1U; --i) {
        children[i] = children[i - 1U];
    }
    children[insert_at + 1U] = right_child;

    *child_count = total + 1U;
    return BTREE_OK;
}

static BTreeResult write_internal_node(BTree *tree, uint32_t page_number,
                                       uint32_t parent,
                                       const uint32_t *children,
                                       uint32_t child_count)
{
    BTreeResult result;
    unsigned char *page = page_for(tree, page_number, &result);
    if (page == NULL) {
        return result;
    }

    memset(page, 0, PAGE_SIZE);
    set_node_type(page, NODE_INTERNAL);
    set_node_parent(page, parent);
    set_node_count(page, child_count - 1U);

    for (uint32_t i = 0; i + 1U < child_count; ++i) {
        unsigned char *cell = internal_cell(page, i);
        write_u32(cell, children[i]);
        write_u32(cell + 4U, max_key(tree, children[i], &result));
        if (result != BTREE_OK) {
            return result;
        }
    }

    set_internal_right_child(page, children[child_count - 1U]);
    return BTREE_OK;
}

static BTreeResult split_internal(BTree *tree, uint32_t node_page,
                                  uint32_t left_child, uint32_t right_child,
                                  uint32_t *right_page_out)
{
    uint32_t children[INTERNAL_MAX_CELLS + 2U];
    uint32_t child_count = 0;
    BTreeResult result = collect_children_with_pair(
        tree, node_page, left_child, right_child, children, &child_count);
    if (result != BTREE_OK) {
        return result;
    }

    BTreeResult page_result;
    const unsigned char *page = const_page_for(tree, node_page, &page_result);
    if (page == NULL) {
        return page_result;
    }
    uint32_t parent = node_parent(page);

    uint32_t right_page = allocate_page(tree, &result);
    if (result != BTREE_OK) {
        return result;
    }

    uint32_t left_children = child_count / 2U;
    result = write_internal_node(tree, node_page, parent, children, left_children);
    if (result != BTREE_OK) {
        return result;
    }

    result = write_internal_node(tree, right_page, parent,
                                 children + left_children,
                                 child_count - left_children);
    if (result != BTREE_OK) {
        return result;
    }

    for (uint32_t i = left_children; i < child_count; ++i) {
        unsigned char *child = page_for(tree, children[i], &result);
        if (child == NULL) {
            return result;
        }
        set_node_parent(child, right_page);
    }

    *right_page_out = right_page;
    return BTREE_OK;
}

static BTreeResult grow_root(BTree *tree, uint32_t root_page,
                             uint32_t left_child, uint32_t right_child)
{
    uint32_t children[INTERNAL_MAX_CELLS + 2U];
    uint32_t child_count = 0;
    BTreeResult result = collect_children_with_pair(
        tree, root_page, left_child, right_child, children, &child_count);
    if (result != BTREE_OK) {
        return result;
    }

    uint32_t left_page = allocate_page(tree, &result);
    if (result != BTREE_OK) {
        return result;
    }

    uint32_t right_page = allocate_page(tree, &result);
    if (result != BTREE_OK) {
        return result;
    }

    uint32_t left_children = child_count / 2U;
    result = write_internal_node(tree, left_page, root_page, children, left_children);
    if (result != BTREE_OK) {
        return result;
    }

    result = write_internal_node(tree, right_page, root_page,
                                 children + left_children,
                                 child_count - left_children);
    if (result != BTREE_OK) {
        return result;
    }

    for (uint32_t i = 0; i < child_count; ++i) {
        unsigned char *child = page_for(tree, children[i], &result);
        if (child == NULL) {
            return result;
        }
        set_node_parent(child, i < left_children ? left_page : right_page);
    }

    uint32_t halves[2] = {left_page, right_page};
    return write_internal_node(tree, root_page, 0, halves, 2);
}

static BTreeResult reserve_split_pages(BTree *tree, const uint32_t *path,
                                       uint32_t depth)
{
    size_t needed = 1U;

    if (depth == 0U) {
        needed += 1U;
    } else {
        for (uint32_t i = 0; i < depth; ++i) {
            BTreeResult result;
            const unsigned char *page = const_page_for(tree, path[i], &result);
            if (page == NULL) {
                return result;
            }

            if (node_type(page) == NODE_INTERNAL &&
                node_count(page) >= INTERNAL_MAX_CELLS) {
                needed += path[i] == tree->root_page ? 2U : 1U;
            }
        }
    }

    size_t room = tree->pager->num_pages < TABLE_MAX_PAGES
                      ? TABLE_MAX_PAGES - (size_t)tree->pager->num_pages
                      : 0U;
    if (needed > (size_t)tree->freelist_count + room) {
        return BTREE_TABLE_FULL;
    }

    return BTREE_OK;
}

static BTreeResult propagate_split(BTree *tree, const uint32_t *path,
                                   uint32_t depth, uint32_t left_child,
                                   uint32_t right_child)
{
    uint32_t left = left_child;
    uint32_t right = right_child;

    for (uint32_t level = depth; level-- > 0U;) {
        uint32_t parent_page = path[level];
        BTreeResult result;
        unsigned char *parent = page_for(tree, parent_page, &result);
        if (parent == NULL) {
            return result;
        }

        if (node_count(parent) < INTERNAL_MAX_CELLS) {
            return internal_insert(tree, parent_page, left, right);
        }

        if (parent_page == tree->root_page) {
            return grow_root(tree, parent_page, left, right);
        }

        uint32_t parent_right = 0;
        result = split_internal(tree, parent_page, left, right, &parent_right);
        if (result != BTREE_OK) {
            return result;
        }

        left = parent_page;
        right = parent_right;
    }

    return BTREE_CORRUPT;
}


static BTreeResult validate_node(BTree *tree, uint32_t page_number,
                                 uint32_t expected_parent,
                                 unsigned char *visited, uint32_t *leaf_pages,
                                 size_t *leaf_count, uint32_t *row_count,
                                 uint32_t *minimum, uint32_t *maximum, int is_root,
                                 uint32_t depth, uint32_t *leaf_depth)
{
    if (page_number == 0U || page_number >= tree->pager->num_pages ||
        page_number >= TABLE_MAX_PAGES || visited[page_number] != 0U) {
        return BTREE_CORRUPT;
    }

    visited[page_number] = 1U;

    BTreeResult result;
    const unsigned char *page = const_page_for(tree, page_number, &result);
    if (page == NULL) {
        return result;
    }
    if (node_parent(page) != expected_parent) {
        return BTREE_CORRUPT;
    }

    uint8_t type = node_type(page);
    uint32_t count = node_count(page);

    if (type == NODE_LEAF) {
        if (count > LEAF_MAX_CELLS || (!is_root && count == 0U)) {
            return BTREE_CORRUPT;
        }

        uint32_t previous = 0U;
        for (uint32_t i = 0; i < count; ++i) {
            uint32_t key = leaf_key(page, i);
            if (key == 0U || key > (uint32_t)INT32_MAX ||
                (i > 0U && key <= previous)) {
                return BTREE_CORRUPT;
            }
            previous = key;
        }

        uint32_t next = leaf_next(page);
        if (next >= tree->pager->num_pages && next != 0U) {
            return BTREE_CORRUPT;
        }

        if (*leaf_depth == UINT32_MAX) {
            *leaf_depth = depth;
        } else if (*leaf_depth != depth) {
            return BTREE_CORRUPT;
        }

        leaf_pages[*leaf_count] = page_number;
        ++(*leaf_count);
        *row_count += count;
        *minimum = count == 0U ? 0U : leaf_key(page, 0U);
        *maximum = count == 0U ? 0U : leaf_key(page, count - 1U);
        return BTREE_OK;
    }

    if (type != NODE_INTERNAL || count == 0U ||
        count > INTERNAL_MAX_CELLS) {
        return BTREE_CORRUPT;
    }

    uint32_t previous_maximum = 0U;
    for (uint32_t i = 0; i <= count; ++i) {
        uint32_t child = child_page_at(page, i);
        uint32_t child_minimum = 0U;
        uint32_t child_maximum = 0U;
        result = validate_node(tree, child, page_number, visited, leaf_pages,
                               leaf_count, row_count, &child_minimum,
                               &child_maximum, 0, depth + 1U, leaf_depth);
        if (result != BTREE_OK) {
            return result;
        }

        if (child_minimum == 0U || child_maximum == 0U ||
            (i > 0U && child_minimum <= previous_maximum)) {
            return BTREE_CORRUPT;
        }

        if (i < count && internal_key(page, i) != child_maximum) {
            return BTREE_CORRUPT;
        }

        if (i == 0U) {
            *minimum = child_minimum;
        }
        previous_maximum = child_maximum;
    }

    *maximum = previous_maximum;
    return BTREE_OK;
}

static BTreeResult validate_tree(BTree *tree)
{
    size_t page_total = tree->pager->num_pages;
    unsigned char *visited = calloc(page_total, sizeof(*visited));
    uint32_t *leaf_pages = malloc(page_total * sizeof(*leaf_pages));
    if (visited == NULL || leaf_pages == NULL) {
        free(visited);
        free(leaf_pages);
        return BTREE_IO_ERROR;
    }

    size_t leaf_count = 0U;
    uint32_t row_count = 0U;
    uint32_t minimum = 0U;
    uint32_t maximum = 0U;
    uint32_t leaf_depth = UINT32_MAX;

    BTreeResult result = validate_node(tree, tree->root_page, 0U, visited, leaf_pages,
                                      &leaf_count, &row_count, &minimum, &maximum, 1,
                                      0U, &leaf_depth);

    if (result == BTREE_OK && (row_count != tree->row_count || leaf_count == 0U)) {
        result = BTREE_CORRUPT;
    }

    if (result == BTREE_OK) {
        uint32_t free_page = tree->freelist_head;
        uint32_t free_seen = 0U;
        while (free_page != 0U) {
            if (free_page >= page_total || visited[free_page] != 0U) {
                result = BTREE_CORRUPT;
                break;
            }
            visited[free_page] = 1U;
            ++free_seen;

            const unsigned char *page = const_page_for(tree, free_page, &result);
            if (page == NULL) {
                break;
            }
            free_page = read_u32(page);
        }

        if (result == BTREE_OK && free_seen != tree->freelist_count) {
            result = BTREE_CORRUPT;
        }
    }

    if (result == BTREE_OK) {
        for (size_t page_number = 1U; page_number < page_total; ++page_number) {
            if (visited[page_number] == 0U) {
                result = BTREE_CORRUPT;
                break;
            }
        }
    }

    if (result == BTREE_OK) {
        for (size_t i = 0; i < leaf_count; ++i) {
            const unsigned char *leaf = const_page_for(tree, leaf_pages[i], &result);
            if (leaf == NULL) {
                break;
            }

            uint32_t expected_next = i + 1U < leaf_count ? leaf_pages[i + 1U] : 0U;
            if (leaf_next(leaf) != expected_next) {
                result = BTREE_CORRUPT;
                break;
            }
        }
    }

    free(visited);
    free(leaf_pages);
    return result;
}

BTree *btree_open(Pager *pager, BTreeResult *result)
{
    if (pager == NULL || result == NULL) {
        return NULL;
    }

    *result = BTREE_OK;

    BTree *tree = calloc(1, sizeof(*tree));
    if (tree == NULL) {
        *result = BTREE_IO_ERROR;
        return NULL;
    }

    tree->pager = pager;

    PagerResult pager_result;
    unsigned char *meta = pager_get_page(pager, 0, &pager_result);
    if (meta == NULL) {
        free(tree);
        *result = BTREE_IO_ERROR;
        return NULL;
    }

    if (pager->file_length == 0U) {
        tree->root_page = 1;
        tree->row_count = 0;

        unsigned char *root = page_for(tree, tree->root_page, result);
        if (root == NULL) {
            pager_cancel_initialization(pager);
            free(tree);
            return NULL;
        }

        initialize_leaf(root, 0);
        if (write_metadata(tree) != BTREE_OK) {
            pager_cancel_initialization(pager);
            free(tree);
            *result = BTREE_IO_ERROR;
            return NULL;
        }
        return tree;
    }

    if (read_u32(meta) != META_MAGIC || read_u32(meta + META_VERSION_OFFSET) != META_VERSION) {
        free(tree);
        *result = BTREE_CORRUPT;
        return NULL;
    }

    tree->root_page = read_u32(meta + META_ROOT_OFFSET);
    tree->row_count = read_u32(meta + META_ROWS_OFFSET);
    tree->freelist_head = read_u32(meta + META_FREE_HEAD_OFFSET);
    tree->freelist_count = read_u32(meta + META_FREE_COUNT_OFFSET);

    if (tree->root_page == 0 || tree->root_page >= TABLE_MAX_PAGES ||
        tree->root_page >= pager->num_pages) {
        free(tree);
        *result = BTREE_CORRUPT;
        return NULL;
    }

    *result = validate_tree(tree);
    if (*result != BTREE_OK) {
        free(tree);
        return NULL;
    }

    return tree;
}

BTreeResult btree_flush(BTree *tree)
{
    if (tree == NULL) {
        return BTREE_INVALID_ARGUMENT;
    }

    if (tree->txn_active) {
        return BTREE_OK;
    }

    BTreeResult metadata_result = sync_metadata_if_needed(tree);
    if (metadata_result != BTREE_OK) {
        return metadata_result;
    }

    if (pager_flush_dirty(tree->pager) != PAGER_OK) {
        return BTREE_IO_ERROR;
    }

    return BTREE_OK;
}

int btree_in_transaction(const BTree *tree)
{
    return tree != NULL && tree->txn_active;
}

static void discard_savepoints(BTree *tree, const Savepoint *keep)
{
    while (tree->savepoints != keep) {
        Savepoint *frame = tree->savepoints;
        tree->savepoints = frame->older;
        pager_snapshot_destroy(frame->snapshot);
        free(frame);
    }
}

static BTreeResult check_savepoint(const BTree *tree, const char *name,
                                   char key[SQLITE_SAVEPOINT_NAME_MAX + 1U])
{
    if (tree == NULL) {
        return BTREE_INVALID_ARGUMENT;
    }
    if (!tree->txn_active) {
        return BTREE_NO_TRANSACTION;
    }
    /* Finalization can fail after some database pages have been written.
     * The pager reopens the journal for edits only on a successful BEGIN. */
    if (!pager_txn_writable(tree->pager)) {
        return BTREE_IO_ERROR;
    }
    return savepoint_name_copy(key, name) ? BTREE_OK : BTREE_INVALID_SAVEPOINT_NAME;
}

static BTreeResult find_savepoint(BTree *tree, const char *name, Savepoint **target)
{
    char key[SQLITE_SAVEPOINT_NAME_MAX + 1U];
    BTreeResult result = check_savepoint(tree, name, key);
    if (result != BTREE_OK) {
        return result;
    }
    for (Savepoint *frame = tree->savepoints; frame != NULL; frame = frame->older) {
        if (strcmp(frame->name, key) == 0) {
            *target = frame;
            return BTREE_OK;
        }
    }
    return BTREE_NO_SAVEPOINT;
}

BTreeResult btree_savepoint(BTree *tree, const char *name)
{
    char key[SQLITE_SAVEPOINT_NAME_MAX + 1U];
    BTreeResult result = check_savepoint(tree, name, key);
    if (result != BTREE_OK) {
        return result;
    }
    if (tree->needs_rollback) {
        return BTREE_IO_ERROR;
    }
    Savepoint *frame = malloc(sizeof(*frame));
    if (frame == NULL) {
        return BTREE_IO_ERROR;
    }
    memcpy(frame->name, key, strlen(key) + 1U);
    /* Page zero can lag behind the live fields until commit. */
    frame->root_page = tree->root_page;
    frame->row_count = tree->row_count;
    frame->freelist_head = tree->freelist_head;
    frame->freelist_count = tree->freelist_count;
    if (pager_snapshot_create(tree->pager, &frame->snapshot) != PAGER_OK) {
        free(frame);
        return BTREE_IO_ERROR;
    }
    frame->older = tree->savepoints;
    tree->savepoints = frame;
    return BTREE_OK;
}

BTreeResult btree_rollback_to(BTree *tree, const char *name)
{
    Savepoint *frame;
    BTreeResult result = find_savepoint(tree, name, &frame);
    if (result != BTREE_OK) {
        return result;
    }
    if (pager_snapshot_restore(tree->pager, frame->snapshot) != PAGER_OK) {
        return BTREE_IO_ERROR;
    }
    tree->root_page = frame->root_page;
    tree->row_count = frame->row_count;
    tree->freelist_head = frame->freelist_head;
    tree->freelist_count = frame->freelist_count;
    tree->needs_rollback = 0;
    ++tree->scan_generation;
    discard_savepoints(tree, frame);
    return BTREE_OK;
}

BTreeResult btree_release(BTree *tree, const char *name)
{
    Savepoint *frame;
    BTreeResult result = find_savepoint(tree, name, &frame);
    if (result != BTREE_OK) {
        return result;
    }
    if (tree->needs_rollback) {
        return BTREE_IO_ERROR;
    }
    discard_savepoints(tree, frame->older);
    return BTREE_OK;
}

BTreeResult btree_begin(BTree *tree)
{
    if (tree == NULL) {
        return BTREE_INVALID_ARGUMENT;
    }

    if (tree->txn_active) {
        return BTREE_NESTED_TRANSACTION;
    }

    /* BEGIN flushes prior edits. Include deferred metadata so that rolling
     * back or closing the transaction leaves a consistent file on disk. */
    BTreeResult metadata_result = sync_metadata_if_needed(tree);
    if (metadata_result != BTREE_OK) {
        return metadata_result;
    }
    if (pager_txn_begin(tree->pager) != PAGER_OK) {
        return BTREE_IO_ERROR;
    }

    tree->snap_root_page = tree->root_page;
    tree->snap_row_count = tree->row_count;
    tree->snap_freelist_head = tree->freelist_head;
    tree->snap_freelist_count = tree->freelist_count;
    tree->txn_active = 1;
    return BTREE_OK;
}

BTreeResult btree_commit(BTree *tree)
{
    if (tree == NULL) {
        return BTREE_INVALID_ARGUMENT;
    }

    if (!tree->txn_active) {
        return BTREE_NO_TRANSACTION;
    }

    BTreeResult metadata_result = sync_metadata_if_needed(tree);
    if (metadata_result != BTREE_OK) {
        return metadata_result;
    }

    int committed = pager_txn_finalize_journal(tree->pager) == PAGER_OK &&
                    pager_flush_dirty(tree->pager) == PAGER_OK &&
                    pager_txn_commit_finish(tree->pager) == PAGER_OK;
    /* A directory sync error can occur after the journal was removed. */
    tree->txn_active = pager_in_transaction(tree->pager);
    if (!tree->txn_active) {
        discard_savepoints(tree, NULL);
    }
    return committed ? BTREE_OK : BTREE_IO_ERROR;
}

BTreeResult btree_rollback(BTree *tree)
{
    if (tree == NULL) {
        return BTREE_INVALID_ARGUMENT;
    }

    if (!tree->txn_active) {
        return BTREE_NO_TRANSACTION;
    }

    PagerResult result = pager_txn_rollback(tree->pager);
    if (pager_in_transaction(tree->pager)) {
        return BTREE_IO_ERROR;
    }

    tree->root_page = tree->snap_root_page;
    tree->row_count = tree->snap_row_count;
    tree->freelist_head = tree->snap_freelist_head;
    tree->freelist_count = tree->snap_freelist_count;
    tree->txn_active = 0;
    tree->needs_rollback = 0;
    ++tree->scan_generation;
    discard_savepoints(tree, NULL);
    return result == PAGER_OK ? BTREE_OK : BTREE_IO_ERROR;
}

BTreeResult btree_close(BTree *tree)
{
    if (tree == NULL) {
        return BTREE_INVALID_ARGUMENT;
    }

    BTreeResult result = tree->txn_active ? btree_rollback(tree) : btree_flush(tree);
    /* Rollback may have failed before the transaction ended. */
    discard_savepoints(tree, NULL);
    free(tree);
    return result;
}

/* A valid internal node has at least two children. The page number width
 * bounds the number of levels addressable even at that minimum fanout. */
#define BTREE_MAX_DEPTH (sizeof(uint32_t) * CHAR_BIT)

/* Splits and occupancy repairs may have changed several pages by the time
 * a later access fails. Only a saved view or full rollback is safe then. */
static BTreeResult finish_structure_edit(BTree *tree, BTreeResult result)
{
    ++tree->scan_generation;
    if (result != BTREE_OK && tree->txn_active) {
        tree->needs_rollback = 1;
    }
    return result;
}

BTreeResult btree_insert(BTree *tree, const Row *row)
{
    if (tree == NULL || row == NULL || row->id <= 0) {
        return BTREE_INVALID_ARGUMENT;
    }

    BTreeResult result;
    uint32_t page_number = tree->root_page;
    uint32_t path[BTREE_MAX_DEPTH];
    uint32_t depth = 0;

    for (;;) {
        const unsigned char *page = const_page_for(tree, page_number, &result);
        if (page == NULL) {
            return result;
        }

        if (node_type(page) == NODE_LEAF) {
            uint32_t count = node_count(page);
            uint32_t index = leaf_find_index(page, row->id);

            if (index < count && leaf_key(page, index) == (uint32_t)row->id) {
                return BTREE_DUPLICATE_KEY;
            }

            if (count >= LEAF_MAX_CELLS) {
                result = reserve_split_pages(tree, path, depth);
                if (result != BTREE_OK) {
                    return result;
                }

                uint32_t new_page = 0;
                result = split_leaf_pages(tree, page_number, row->id, row, &new_page);
                if (result != BTREE_OK) {
                    /* Until a page is allocated, no rows or links have moved. */
                    return new_page == 0U ? result : finish_structure_edit(tree, result);
                }

                if (depth == 0U) {
                    result = create_root_from_split(tree, page_number, new_page);
                } else {
                    result = propagate_split(tree, path, depth, page_number, new_page);
                }

                if (result == BTREE_OK) {
                    ++tree->row_count;
                }
                return finish_structure_edit(tree, result);
            }

            unsigned char *writable = page_for(tree, page_number, &result);
            if (writable == NULL) {
                return result;
            }

            if (index < count) {
                memmove(leaf_cell(writable, index + 1U),
                        leaf_cell(writable, index),
                        (size_t)(count - index) * LEAF_CELL_SIZE);
            }

            serialize_row(leaf_cell(writable, index), row);
            set_node_count(writable, count + 1U);
            if (depth > 0U && index == count) {
                result = update_parent_separator(tree, page_number);
                if (result != BTREE_OK) {
                    return finish_structure_edit(tree, result);
                }
            }

            ++tree->row_count;
            return finish_structure_edit(tree, BTREE_OK);
        }

        if (depth >= BTREE_MAX_DEPTH) {
            return BTREE_CORRUPT;
        }
        path[depth++] = page_number;

        uint32_t index = internal_child_index(page, row->id);
        page_number = child_page_at(page, index);
    }
}

static BTreeResult locate_row(const BTree *tree, int id, const unsigned char **leaf,
                              uint32_t *number, uint32_t *index)
{
    BTreeResult result;
    *number = tree->root_page;
    for (;;) {
        const unsigned char *page = const_page_for(tree, *number, &result);
        if (page == NULL) {
            return result;
        }
        if (node_type(page) == NODE_LEAF) {
            *index = leaf_find_index(page, id);
            if (*index >= node_count(page) || leaf_key(page, *index) != (uint32_t)id) {
                return BTREE_ROW_NOT_FOUND;
            }
            *leaf = page;
            return BTREE_OK;
        }
        *number = child_page_at(page, internal_child_index(page, id));
    }
}

BTreeResult btree_prepare_batch(BTree *tree, const int *ids, size_t count)
{
    if (tree == NULL || !tree->txn_active || (count != 0U && ids == NULL)) {
        return BTREE_INVALID_ARGUMENT;
    }

    /* A short journal append on a later leaf must not leave the first
     * matches changed. The scan produced ordered IDs, so visit each
     * matching leaf once, before a delete can move any of the rows. */
    for (size_t i = 0; i < count;) {
        uint32_t number, index;
        const unsigned char *leaf;
        BTreeResult result = locate_row(tree, ids[i], &leaf, &number, &index);
        if (result != BTREE_OK) {
            return result;
        }
        if (pager_mark_write(tree->pager, number, leaf) != PAGER_OK) {
            return BTREE_IO_ERROR;
        }
        uint32_t last = leaf_key(leaf, node_count(leaf) - 1U);
        do {
            ++i;
        } while (i < count && (uint32_t)ids[i] <= last);
    }
    return BTREE_OK;
}

BTreeResult btree_find(const BTree *tree, int id, Row *row)
{
    if (tree == NULL || row == NULL || id <= 0) {
        return BTREE_INVALID_ARGUMENT;
    }

    uint32_t number, index;
    const unsigned char *leaf;
    BTreeResult result = locate_row(tree, id, &leaf, &number, &index);
    if (result == BTREE_OK) {
        deserialize_row(row, const_leaf_cell(leaf, index));
    }
    return result;
}

BTreeResult btree_update(BTree *tree, const Row *row, int set_username, int set_email)
{
    if (tree == NULL || row == NULL || row->id <= 0 || (!set_username && !set_email)) {
        return BTREE_INVALID_ARGUMENT;
    }

    uint32_t number, index;
    const unsigned char *leaf;
    BTreeResult result = locate_row(tree, row->id, &leaf, &number, &index);
    if (result != BTREE_OK) {
        return result;
    }
    unsigned char *writable = page_for(tree, number, &result);
    if (writable == NULL) {
        return result;
    }
    unsigned char *cell = leaf_cell(writable, index);
    if (set_username) {
        memcpy(cell + sizeof(uint32_t), row->username, SQLITE_USERNAME_MAX + 1U);
    }
    if (set_email) {
        memcpy(cell + sizeof(uint32_t) + SQLITE_USERNAME_MAX + 1U,
               row->email, SQLITE_EMAIL_MAX + 1U);
    }
    return BTREE_OK;
}

static BTreeResult free_page(BTree *tree, uint32_t page_number)
{
    BTreeResult result;
    unsigned char *page = page_for(tree, page_number, &result);
    if (page == NULL) {
        return result;
    }

    memset(page, 0, PAGE_SIZE);
    write_u32(page, tree->freelist_head);
    tree->freelist_head = page_number;
    tree->freelist_count += 1U;
    return write_metadata(tree);
}

static BTreeResult absorb_root(BTree *tree, uint32_t child_page_number)
{
    BTreeResult result;
    unsigned char *child = page_for(tree, child_page_number, &result);
    if (child == NULL) {
        return result;
    }

    if (node_type(child) == NODE_INTERNAL) {
        uint32_t count = node_count(child);
        for (uint32_t i = 0; i <= count; ++i) {
            unsigned char *grandchild =
                page_for(tree, child_page_at(child, i), &result);
            if (grandchild == NULL) {
                return result;
            }
            set_node_parent(grandchild, tree->root_page);
        }
    }

    unsigned char *root = page_for(tree, tree->root_page, &result);
    if (root == NULL) {
        return result;
    }

    memcpy(root, child, PAGE_SIZE);
    set_node_parent(root, 0);
    return free_page(tree, child_page_number);
}

static BTreeResult repair_internal_underflow(BTree *tree, const uint32_t *path,
                                             uint32_t level, uint32_t node_page);

static void collect_children(const unsigned char *page, uint32_t *children,
                             uint32_t *child_count)
{
    uint32_t count = node_count(page);
    uint32_t total = count + 1U;
    for (uint32_t i = 0; i < total; ++i) {
        children[i] = child_page_at(page, i);
    }
    *child_count = total;
}

static BTreeResult reparent_children(BTree *tree, const uint32_t *children,
                                     uint32_t child_count, uint32_t parent)
{
    BTreeResult result;
    for (uint32_t i = 0; i < child_count; ++i) {
        unsigned char *child = page_for(tree, children[i], &result);
        if (child == NULL) {
            return result;
        }
        set_node_parent(child, parent);
    }
    return BTREE_OK;
}

static BTreeResult redistribute_children_from_left(BTree *tree,
                                                   uint32_t left_page,
                                                   uint32_t node_page,
                                                   uint32_t move)
{
    BTreeResult result;
    unsigned char *left = page_for(tree, left_page, &result);
    if (left == NULL) {
        return result;
    }
    unsigned char *node = page_for(tree, node_page, &result);
    if (node == NULL) {
        return result;
    }

    uint32_t left_parent = node_parent(left);
    uint32_t node_parent_value = node_parent(node);

    uint32_t left_children[INTERNAL_MAX_CELLS + 1U];
    uint32_t left_total = 0;
    collect_children(left, left_children, &left_total);

    uint32_t node_children[INTERNAL_MAX_CELLS + 1U];
    uint32_t node_total = 0;
    collect_children(node, node_children, &node_total);

    uint32_t combined[INTERNAL_MAX_CELLS + 1U];
    memcpy(combined, left_children + (left_total - move),
           (size_t)move * sizeof(uint32_t));
    memcpy(combined + move, node_children, (size_t)node_total * sizeof(uint32_t));

    result = write_internal_node(tree, node_page, node_parent_value, combined,
                                 node_total + move);
    if (result != BTREE_OK) {
        return result;
    }

    result = write_internal_node(tree, left_page, left_parent, left_children,
                                 left_total - move);
    if (result != BTREE_OK) {
        return result;
    }

    result = reparent_children(tree, combined, move, node_page);
    if (result != BTREE_OK) {
        return result;
    }

    result = update_parent_separator(tree, left_page);
    if (result != BTREE_OK) {
        return result;
    }

    return update_parent_separator(tree, node_page);
}

static BTreeResult redistribute_children_from_right(BTree *tree,
                                                    uint32_t node_page,
                                                    uint32_t right_page,
                                                    uint32_t move)
{
    BTreeResult result;
    unsigned char *node = page_for(tree, node_page, &result);
    if (node == NULL) {
        return result;
    }
    unsigned char *right = page_for(tree, right_page, &result);
    if (right == NULL) {
        return result;
    }

    uint32_t node_parent_value = node_parent(node);
    uint32_t right_parent = node_parent(right);

    uint32_t node_children[INTERNAL_MAX_CELLS + 1U];
    uint32_t node_total = 0;
    collect_children(node, node_children, &node_total);

    uint32_t right_children[INTERNAL_MAX_CELLS + 1U];
    uint32_t right_total = 0;
    collect_children(right, right_children, &right_total);

    uint32_t combined[INTERNAL_MAX_CELLS + 1U];
    memcpy(combined, node_children, (size_t)node_total * sizeof(uint32_t));
    memcpy(combined + node_total, right_children,
           (size_t)move * sizeof(uint32_t));

    result = write_internal_node(tree, node_page, node_parent_value, combined,
                                 node_total + move);
    if (result != BTREE_OK) {
        return result;
    }

    result = write_internal_node(tree, right_page, right_parent,
                                 right_children + move, right_total - move);
    if (result != BTREE_OK) {
        return result;
    }

    result = reparent_children(tree, right_children, move, node_page);
    if (result != BTREE_OK) {
        return result;
    }

    return update_parent_separator(tree, node_page);
}

static BTreeResult remove_child(BTree *tree, const uint32_t *path, uint32_t depth,
                                uint32_t parent_page, uint32_t removed_child)
{
    BTreeResult result;
    unsigned char *parent = page_for(tree, parent_page, &result);
    if (parent == NULL) {
        return result;
    }

    uint32_t count = node_count(parent);
    uint32_t total = count + 1U;
    uint32_t removed_index = total;
    for (uint32_t i = 0; i < total; ++i) {
        if (child_page_at(parent, i) == removed_child) {
            removed_index = i;
            break;
        }
    }

    if (removed_index == total) {
        return BTREE_CORRUPT;
    }

    uint32_t kept = total - 1U;
    if (kept == 1U) {
        uint32_t kept_child_page = child_page_at(parent, removed_index == 0U ? 1U : 0U);
        if (parent_page == tree->root_page) {
            return absorb_root(tree, kept_child_page);
        }

        uint32_t grandparent_page = path[depth - 2U];
        unsigned char *grandparent = page_for(tree, grandparent_page, &result);
        if (grandparent == NULL) {
            return result;
        }

        uint32_t grandparent_parent = node_parent(grandparent);
        uint32_t grand_total = node_count(grandparent) + 1U;
        uint32_t swapped[INTERNAL_MAX_CELLS + 1U];
        for (uint32_t i = 0; i < grand_total; ++i) {
            uint32_t child = child_page_at(grandparent, i);
            swapped[i] = child == parent_page ? kept_child_page : child;
        }

        result = write_internal_node(tree, grandparent_page, grandparent_parent,
                                     swapped, grand_total);
        if (result != BTREE_OK) {
            return result;
        }

        unsigned char *kept_child = page_for(tree, kept_child_page, &result);
        if (kept_child == NULL) {
            return result;
        }
        set_node_parent(kept_child, grandparent_page);
        return free_page(tree, parent_page);
    }

    if (removed_index == count) {
        uint32_t new_right = internal_child(parent, count - 1U);
        memset(internal_cell(parent, count - 1U), 0, INTERNAL_CELL_SIZE);
        set_internal_right_child(parent, new_right);
        set_node_count(parent, count - 1U);

        result = update_parent_separator(tree, parent_page);
        if (result != BTREE_OK) {
            return result;
        }
    } else {
        uint32_t updated_left_separator = 0U;
        if (removed_index > 0U) {
            uint32_t left_sibling = internal_child(parent, removed_index - 1U);
            updated_left_separator = max_key(tree, left_sibling, &result);
            if (result != BTREE_OK) {
                return result;
            }
        }

        uint32_t tail_count = count - removed_index - 1U;
        if (tail_count > 0U) {
            memmove(internal_cell(parent, removed_index),
                    internal_cell(parent, removed_index + 1U),
                    (size_t)tail_count * INTERNAL_CELL_SIZE);
        }
        memset(internal_cell(parent, count - 1U), 0, INTERNAL_CELL_SIZE);

        if (removed_index > 0U) {
            write_u32(internal_cell(parent, removed_index - 1U) + 4U,
                      updated_left_separator);
        }
        set_node_count(parent, count - 1U);
    }

    if (parent_page != tree->root_page && kept < INTERNAL_MIN_CHILDREN) {
        return repair_internal_underflow(tree, path, depth - 1U, parent_page);
    }

    return BTREE_OK;
}

static BTreeResult merge_internal_nodes(BTree *tree, const uint32_t *path,
                                        uint32_t level, uint32_t parent_page,
                                        uint32_t left_page, uint32_t right_page)
{
    BTreeResult result;
    unsigned char *left = page_for(tree, left_page, &result);
    if (left == NULL) {
        return result;
    }
    unsigned char *right = page_for(tree, right_page, &result);
    if (right == NULL) {
        return result;
    }

    uint32_t left_parent = node_parent(left);

    uint32_t combined[INTERNAL_MAX_CELLS + 2U];
    uint32_t left_total = 0;
    collect_children(left, combined, &left_total);

    uint32_t right_children[INTERNAL_MAX_CELLS + 1U];
    uint32_t right_total = 0;
    collect_children(right, right_children, &right_total);

    if (left_total + right_total > INTERNAL_MAX_CELLS + 1U) {
        return BTREE_CORRUPT;
    }

    memcpy(combined + left_total, right_children,
           (size_t)right_total * sizeof(uint32_t));

    result = write_internal_node(tree, left_page, left_parent,
                                 combined, left_total + right_total);
    if (result != BTREE_OK) {
        return result;
    }

    result = reparent_children(tree, right_children, right_total, left_page);
    if (result != BTREE_OK) {
        return result;
    }

    result = free_page(tree, right_page);
    if (result != BTREE_OK) {
        return result;
    }

    return remove_child(tree, path, level, parent_page, right_page);
}

static BTreeResult repair_internal_underflow(BTree *tree, const uint32_t *path,
                                             uint32_t level, uint32_t node_page)
{
    if (level == 0U) {
        return BTREE_OK;
    }

    uint32_t parent_page = path[level - 1U];

    BTreeResult result;
    const unsigned char *parent = const_page_for(tree, parent_page, &result);
    if (parent == NULL) {
        return result;
    }
    const unsigned char *node = const_page_for(tree, node_page, &result);
    if (node == NULL) {
        return result;
    }

    uint32_t node_total = node_count(node) + 1U;
    uint32_t parent_total = node_count(parent) + 1U;

    uint32_t index = 0;
    while (index < parent_total && child_page_at(parent, index) != node_page) {
        ++index;
    }
    if (index == parent_total) {
        return BTREE_CORRUPT;
    }

    uint32_t needed = INTERNAL_MIN_CHILDREN - node_total;

    if (index > 0U) {
        uint32_t left_page = child_page_at(parent, index - 1U);
        const unsigned char *left = const_page_for(tree, left_page, &result);
        if (left == NULL) {
            return result;
        }
        uint32_t left_total = node_count(left) + 1U;
        if (left_total >= INTERNAL_MIN_CHILDREN &&
            left_total - INTERNAL_MIN_CHILDREN >= needed) {
            return redistribute_children_from_left(tree, left_page, node_page,
                                                   needed);
        }
    }

    if (index + 1U < parent_total) {
        uint32_t right_page = child_page_at(parent, index + 1U);
        const unsigned char *right = const_page_for(tree, right_page, &result);
        if (right == NULL) {
            return result;
        }
        uint32_t right_total = node_count(right) + 1U;
        if (right_total >= INTERNAL_MIN_CHILDREN &&
            right_total - INTERNAL_MIN_CHILDREN >= needed) {
            return redistribute_children_from_right(tree, node_page, right_page,
                                                    needed);
        }
    }

    if (index > 0U) {
        return merge_internal_nodes(tree, path, level, parent_page,
                                    child_page_at(parent, index - 1U), node_page);
    }

    return merge_internal_nodes(tree, path, level, parent_page, node_page,
                                child_page_at(parent, index + 1U));
}

static BTreeResult redistribute_from_left(BTree *tree, uint32_t left_page,
                                          uint32_t leaf_page, uint32_t move)
{
    BTreeResult result;
    unsigned char *left = page_for(tree, left_page, &result);
    if (left == NULL) {
        return result;
    }

    unsigned char *leaf = page_for(tree, leaf_page, &result);
    if (leaf == NULL) {
        return result;
    }

    uint32_t left_count = node_count(left);
    uint32_t leaf_count = node_count(leaf);

    memmove(leaf_cell(leaf, move), leaf_cell(leaf, 0),
            (size_t)leaf_count * LEAF_CELL_SIZE);
    memcpy(leaf_cell(leaf, 0), leaf_cell(left, left_count - move),
           (size_t)move * LEAF_CELL_SIZE);
    set_node_count(leaf, leaf_count + move);
    set_node_count(left, left_count - move);

    result = update_parent_separator(tree, left_page);
    if (result != BTREE_OK) {
        return result;
    }

    return update_parent_separator(tree, leaf_page);
}

static BTreeResult redistribute_from_right(BTree *tree, uint32_t leaf_page,
                                           uint32_t right_page, uint32_t move)
{
    BTreeResult result;
    unsigned char *leaf = page_for(tree, leaf_page, &result);
    if (leaf == NULL) {
        return result;
    }

    unsigned char *right = page_for(tree, right_page, &result);
    if (right == NULL) {
        return result;
    }

    uint32_t leaf_count = node_count(leaf);
    uint32_t right_count = node_count(right);

    memcpy(leaf_cell(leaf, leaf_count), leaf_cell(right, 0),
           (size_t)move * LEAF_CELL_SIZE);
    memmove(leaf_cell(right, 0), leaf_cell(right, move),
            (size_t)(right_count - move) * LEAF_CELL_SIZE);
    set_node_count(leaf, leaf_count + move);
    set_node_count(right, right_count - move);

    return update_parent_separator(tree, leaf_page);
}

static BTreeResult merge_leaves(BTree *tree, const uint32_t *path, uint32_t depth,
                                uint32_t parent_page, uint32_t left_page,
                                uint32_t right_page)
{
    BTreeResult result;
    unsigned char *left = page_for(tree, left_page, &result);
    if (left == NULL) {
        return result;
    }

    unsigned char *right = page_for(tree, right_page, &result);
    if (right == NULL) {
        return result;
    }

    uint32_t left_count = node_count(left);
    uint32_t right_count = node_count(right);
    memcpy(leaf_cell(left, left_count), leaf_cell(right, 0),
           (size_t)right_count * LEAF_CELL_SIZE);
    set_node_count(left, left_count + right_count);
    set_leaf_next(left, leaf_next(right));

    result = free_page(tree, right_page);
    if (result != BTREE_OK) {
        return result;
    }

    return remove_child(tree, path, depth, parent_page, right_page);
}

static BTreeResult repair_leaf_underflow(BTree *tree, const uint32_t *path,
                                         uint32_t depth, uint32_t leaf_page)
{
    uint32_t parent_page = path[depth - 1U];

    BTreeResult result;
    const unsigned char *parent = const_page_for(tree, parent_page, &result);
    if (parent == NULL) {
        return result;
    }

    const unsigned char *leaf = const_page_for(tree, leaf_page, &result);
    if (leaf == NULL) {
        return result;
    }

    uint32_t leaf_count = node_count(leaf);
    uint32_t total = node_count(parent) + 1U;

    uint32_t index = 0;
    while (index < total && child_page_at(parent, index) != leaf_page) {
        ++index;
    }
    if (index == total) {
        return BTREE_CORRUPT;
    }

    uint32_t needed = LEAF_MIN_CELLS - leaf_count;

    if (index > 0U) {
        uint32_t left_page = child_page_at(parent, index - 1U);
        const unsigned char *left = const_page_for(tree, left_page, &result);
        if (left == NULL) {
            return result;
        }
        uint32_t left_count = node_count(left);
        if (left_count >= LEAF_MIN_CELLS &&
            left_count - LEAF_MIN_CELLS >= needed) {
            return redistribute_from_left(tree, left_page, leaf_page, needed);
        }
    }

    if (index + 1U < total) {
        uint32_t right_page = child_page_at(parent, index + 1U);
        const unsigned char *right = const_page_for(tree, right_page, &result);
        if (right == NULL) {
            return result;
        }
        uint32_t right_count = node_count(right);
        if (right_count >= LEAF_MIN_CELLS &&
            right_count - LEAF_MIN_CELLS >= needed) {
            return redistribute_from_right(tree, leaf_page, right_page, needed);
        }
    }

    if (index > 0U) {
        return merge_leaves(tree, path, depth, parent_page,
                            child_page_at(parent, index - 1U), leaf_page);
    }

    return merge_leaves(tree, path, depth, parent_page, leaf_page,
                        child_page_at(parent, index + 1U));
}

BTreeResult btree_delete(BTree *tree, int id)
{
    if (tree == NULL || id <= 0) {
        return BTREE_INVALID_ARGUMENT;
    }

    BTreeResult result;
    uint32_t path[BTREE_MAX_DEPTH];
    uint32_t depth = 0;
    uint32_t page_number = tree->root_page;
    const unsigned char *leaf_ro = NULL;

    for (;;) {
        const unsigned char *page = const_page_for(tree, page_number, &result);
        if (page == NULL) {
            return result;
        }

        if (node_type(page) == NODE_LEAF) {
            leaf_ro = page;
            break;
        }

        if (depth >= BTREE_MAX_DEPTH) {
            return BTREE_CORRUPT;
        }

        path[depth++] = page_number;
        page_number = child_page_at(page, internal_child_index(page, id));
    }

    uint32_t count = node_count(leaf_ro);
    uint32_t index = leaf_find_index(leaf_ro, id);
    if (index >= count || leaf_key(leaf_ro, index) != (uint32_t)id) {
        return BTREE_ROW_NOT_FOUND;
    }

    unsigned char *leaf = page_for(tree, page_number, &result);
    if (leaf == NULL) {
        return result;
    }

    /* Restoring a clean snapshot may have evicted page zero. Acquire both
     * writable buffers before removing the row or changing the count. */
    unsigned char *meta = page_for(tree, 0U, &result);
    if (meta == NULL) {
        return result;
    }
    if (count - index - 1U > 0U) {
        memmove(leaf_cell(leaf, index), leaf_cell(leaf, index + 1U),
                (size_t)(count - index - 1U) * LEAF_CELL_SIZE);
    }
    set_node_count(leaf, count - 1U);
    tree->row_count -= 1U;

    store_metadata(tree, meta);
    if (depth > 0U) {
        if (count - 1U < LEAF_MIN_CELLS) {
            result = repair_leaf_underflow(tree, path, depth, page_number);
        } else if (index == count - 1U) {
            result = update_parent_separator(tree, page_number);
        }
    }
    return finish_structure_edit(tree, result);
}

struct BTreeCursor {
    const BTree *tree;
    size_t generation;
    uint32_t page_number;
    uint32_t index;
};

BTreeCursor *btree_scan_begin(const BTree *tree, BTreeResult *result)
{
    if (tree == NULL || result == NULL) {
        return NULL;
    }

    *result = BTREE_OK;

    BTreeCursor *cursor = calloc(1, sizeof(*cursor));
    if (cursor == NULL) {
        *result = BTREE_IO_ERROR;
        return NULL;
    }

    cursor->tree = tree;
    cursor->generation = tree->scan_generation;

    uint32_t page_number = tree->root_page;
    const unsigned char *page = const_page_for(tree, page_number, result);
    if (page == NULL) {
        free(cursor);
        return NULL;
    }

    while (node_type(page) == NODE_INTERNAL) {
        page_number = child_page_at(page, 0);
        page = const_page_for(tree, page_number, result);
        if (page == NULL) {
            free(cursor);
            return NULL;
        }
    }

    cursor->page_number = page_number;
    cursor->index = 0;
    return cursor;
}

BTreeResult btree_scan_next(BTreeCursor *cursor, Row *row)
{
    if (cursor == NULL || row == NULL) {
        return BTREE_INVALID_ARGUMENT;
    }
    if (cursor->generation != cursor->tree->scan_generation) {
        return BTREE_INVALID_ARGUMENT;
    }

    BTreeResult result;
    const unsigned char *page =
        const_page_for(cursor->tree, cursor->page_number, &result);
    if (page == NULL) {
        return result;
    }

    while (cursor->index >= node_count(page)) {
        uint32_t next = leaf_next(page);
        if (next == 0) {
            return BTREE_ROW_NOT_FOUND;
        }

        cursor->page_number = next;
        cursor->index = 0;
        page = const_page_for(cursor->tree, next, &result);
        if (page == NULL) {
            return result;
        }
    }

    deserialize_row(row, const_leaf_cell(page, cursor->index));
    ++cursor->index;
    return BTREE_OK;
}

void btree_scan_close(BTreeCursor *cursor)
{
    free(cursor);
}

size_t btree_size(const BTree *tree)
{
    return tree == NULL ? 0U : tree->row_count;
}

static void print_indent(unsigned int depth)
{
    for (unsigned int i = 0; i < depth; ++i) {
        fputs("  ", stdout);
    }
}

static BTreeResult print_node(const BTree *tree, uint32_t page_number, unsigned int depth)
{
    BTreeResult result;
    const unsigned char *page = const_page_for(tree, page_number, &result);
    if (page == NULL) {
        return result;
    }

    print_indent(depth);

    if (node_type(page) == NODE_LEAF) {
        printf("leaf (rows %u)\n", node_count(page));
        for (uint32_t i = 0; i < node_count(page); ++i) {
            print_indent(depth + 1U);
            printf("%u\n", leaf_key(page, i));
        }
        return BTREE_OK;
    }

    printf("internal (keys %u)\n", node_count(page));
    for (uint32_t i = 0; i < node_count(page); ++i) {
        result = print_node(tree, internal_child(page, i), depth + 1U);
        if (result != BTREE_OK) {
            return result;
        }
        print_indent(depth + 1U);
        printf("separator %u\n", internal_key(page, i));
    }
    return print_node(tree, internal_right_child(page), depth + 1U);
}

void btree_print(const BTree *tree)
{
    if (tree == NULL) {
        return;
    }

    puts("B tree:");
    BTreeResult result = print_node(tree, tree->root_page, 0);
    if (result != BTREE_OK) {
        printf("error: %s\n", btree_result_string(result));
    }
    fflush(stdout);
}

const char *btree_result_string(BTreeResult result)
{
    switch (result) {
    case BTREE_OK:
        return "ok";
    case BTREE_INVALID_ARGUMENT:
        return "invalid argument";
    case BTREE_IO_ERROR:
        return "database I/O error";
    case BTREE_DUPLICATE_KEY:
        return "id already exists";
    case BTREE_TABLE_FULL:
        return "database capacity reached";
    case BTREE_CORRUPT:
        return "database file is corrupt";
    case BTREE_ROW_NOT_FOUND:
        return "row not found";
    case BTREE_NESTED_TRANSACTION:
        return "cannot start a transaction within a transaction";
    case BTREE_NO_TRANSACTION:
        return "no transaction is active";
    case BTREE_INVALID_SAVEPOINT_NAME:
        return "invalid savepoint name";
    case BTREE_NO_SAVEPOINT:
        return "no such savepoint";
    default:
        return "unknown error";
    }
}
