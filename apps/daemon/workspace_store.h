#ifndef BLOODY_WORKSPACE_STORE_H
#define BLOODY_WORKSPACE_STORE_H

#include <sqlite3.h>
#include <stddef.h>

sqlite3 *workspace_open(const char *path);
int workspace_save(sqlite3 *db, const char *data, size_t size);
int workspace_load(sqlite3 *db, char *data, size_t capacity);

#endif
