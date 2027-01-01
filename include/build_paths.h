#ifndef SQLITE_C_BUILD_PATHS_H
#define SQLITE_C_BUILD_PATHS_H

/* Make supplies BUILD_DIR. Keep direct compiler builds usable as well. */
#ifndef SQLITE_C_BUILD_DIR
#define SQLITE_C_BUILD_DIR "build"
#endif

#define SQLITE_C_BUILD_PATH(file) SQLITE_C_BUILD_DIR "/" file

#endif
