/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include "sqlite_dyn.h"

#include <stdio.h>
#include <string.h>
#include <windows.h>

sqlite_api SQ;

#define LOAD(field, name)                                         \
    do {                                                          \
        SQ.field = (__typeof__(SQ.field))(void (*)(void))GetProcAddress(h, name);          \
        if (!SQ.field) { FreeLibrary(h); h = NULL; goto next; }   \
    } while (0)

int sqlite_dyn_load(char *where, int where_len)
{
    char exe_dir[MAX_PATH], cand[2][MAX_PATH];
    GetModuleFileNameA(NULL, exe_dir, MAX_PATH);
    char *sl = strrchr(exe_dir, '\\');
    if (sl) *sl = 0;
    snprintf(cand[0], MAX_PATH, "%s\\sqlite3.dll", exe_dir);
    snprintf(cand[1], MAX_PATH, "winsqlite3.dll");
    for (int i = 0; i < 2; i++) {
        HMODULE h = i == 0 ? LoadLibraryExA(cand[i], NULL, LOAD_WITH_ALTERED_SEARCH_PATH)
                           : LoadLibraryExA(cand[i], NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!h) continue;
        LOAD(open_v2, "sqlite3_open_v2");
        LOAD(close, "sqlite3_close");
        LOAD(exec, "sqlite3_exec");
        LOAD(prepare_v2, "sqlite3_prepare_v2");
        LOAD(step, "sqlite3_step");
        LOAD(reset, "sqlite3_reset");
        LOAD(finalize, "sqlite3_finalize");
        LOAD(bind_text, "sqlite3_bind_text");
        LOAD(bind_double, "sqlite3_bind_double");
        LOAD(bind_int64, "sqlite3_bind_int64");
        LOAD(bind_null, "sqlite3_bind_null");
        LOAD(column_count, "sqlite3_column_count");
        LOAD(column_type, "sqlite3_column_type");
        LOAD(column_double, "sqlite3_column_double");
        LOAD(column_int64, "sqlite3_column_int64");
        LOAD(column_text, "sqlite3_column_text");
        LOAD(column_name, "sqlite3_column_name");
        LOAD(errmsg, "sqlite3_errmsg");
        LOAD(changes, "sqlite3_changes");
        LOAD(busy_timeout, "sqlite3_busy_timeout");
        LOAD(free, "sqlite3_free");
        LOAD(libversion, "sqlite3_libversion");
        snprintf(where, (size_t)where_len, "%s (SQLite %s)", i == 0 ? cand[0] : "C:\\Windows\\System32\\winsqlite3.dll",
                 SQ.libversion());
        return 0;
    next:;
    }
    return -1;
}
