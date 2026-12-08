/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Minimal binding to SQLite loaded at run time from Windows' own
 * C:\Windows\System32\winsqlite3.dll (present on Windows 10/11), or from a
 * sqlite3.dll placed next to the executable. No SQLite source needed. */
#ifndef SQLITE_DYN_H
#define SQLITE_DYN_H

#include <stdint.h>

typedef struct sqlite3 sqlite3;
typedef struct sqlite3_stmt sqlite3_stmt;

#define SQLITE_OK 0
#define SQLITE_ROW 100
#define SQLITE_DONE 101
#define SQLITE_INTEGER 1
#define SQLITE_FLOAT 2
#define SQLITE_TEXT 3
#define SQLITE_NULL 5
#define SQLITE_OPEN_READONLY 0x01
#define SQLITE_OPEN_READWRITE 0x02
#define SQLITE_OPEN_CREATE 0x04
#define SQLITE_OPEN_FULLMUTEX 0x00010000
#define SQLITE_TRANSIENT ((void (*)(void *))-1)

typedef struct {
    int (*open_v2)(const char *, sqlite3 **, int, const char *);
    int (*close)(sqlite3 *);
    int (*exec)(sqlite3 *, const char *, int (*)(void *, int, char **, char **), void *, char **);
    int (*prepare_v2)(sqlite3 *, const char *, int, sqlite3_stmt **, const char **);
    int (*step)(sqlite3_stmt *);
    int (*reset)(sqlite3_stmt *);
    int (*finalize)(sqlite3_stmt *);
    int (*bind_text)(sqlite3_stmt *, int, const char *, int, void (*)(void *));
    int (*bind_double)(sqlite3_stmt *, int, double);
    int (*bind_int64)(sqlite3_stmt *, int, int64_t);
    int (*bind_null)(sqlite3_stmt *, int);
    int (*column_count)(sqlite3_stmt *);
    int (*column_type)(sqlite3_stmt *, int);
    double (*column_double)(sqlite3_stmt *, int);
    int64_t (*column_int64)(sqlite3_stmt *, int);
    const unsigned char *(*column_text)(sqlite3_stmt *, int);
    const char *(*column_name)(sqlite3_stmt *, int);
    const char *(*errmsg)(sqlite3 *);
    int (*changes)(sqlite3 *);
    int (*busy_timeout)(sqlite3 *, int);
    void (*free)(void *);
    const char *(*libversion)(void);
} sqlite_api;

extern sqlite_api SQ;
/* Returns 0 on success; fills `where` with the DLL that was loaded. */
int sqlite_dyn_load(char *where, int where_len);

#endif
