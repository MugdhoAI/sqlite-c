#ifndef SAVEPOINT_NAME_H
#define SAVEPOINT_NAME_H

#include "sqlite.h"

/* A token span need not be NUL terminated. Keep C and SQL independent of locale. */
static inline int savepoint_name_valid(const char *name, size_t length)
{
    if (name == NULL || length == 0U || length > SQLITE_SAVEPOINT_NAME_MAX) {
        return 0;
    }
    for (size_t i = 0; i < length; ++i) {
        char c = name[i];
        if (c != '_' && !(c >= 'A' && c <= 'Z') && !(c >= 'a' && c <= 'z') &&
            !(i != 0U && c >= '0' && c <= '9')) {
            return 0;
        }
    }
    return 1;
}

static inline int savepoint_name_copy(char dest[SQLITE_SAVEPOINT_NAME_MAX + 1U],
                                      const char *name)
{
    if (name == NULL) {
        return 0;
    }
    size_t length = 0;
    while (length <= SQLITE_SAVEPOINT_NAME_MAX && name[length] != '\0') {
        ++length;
    }
    if (!savepoint_name_valid(name, length)) {
        return 0;
    }
    for (size_t i = 0; i < length; ++i) {
        char c = name[i];
        dest[i] = (c >= 'A' && c <= 'Z') ? (char)(c + ('a' - 'A')) : c;
    }
    dest[length] = '\0';
    return 1;
}

#endif
