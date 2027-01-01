#ifndef TEST_PATHS_H
#define TEST_PATHS_H

#include "build_paths.h"
#include "pager.h"

#ifndef TEST_DB_DIR
#define TEST_DB_DIR SQLITE_C_BUILD_DIR
#endif

#define TEST_DB(name) TEST_DB_DIR "/" name ".db"
#define TEST_JOURNAL(name) TEST_DB(name) PAGER_JOURNAL_SUFFIX

#endif
