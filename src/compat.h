/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Platform layer for the shared library: locks, threads, events, sleep, time.
 *
 * The library code in src/ uses only these names, so the same files build on
 * Windows (windows/build.bat), Linux (linux/Makefile) and macOS (macos/Makefile).
 * Each platform supplies its own network transport (windows/http_win.c,
 * linux/http_curl.c, macos/http_curl.c). */
#ifndef PVS_COMPAT_H
#define PVS_COMPAT_H

#include <time.h>

#ifdef _WIN32
#include <windows.h>
typedef CRITICAL_SECTION pvs_mutex;         /* re-entrant, like the POSIX one below */
typedef HANDLE pvs_event;
typedef HANDLE pvs_thread;
#define pvs_stricmp _stricmp
#define pvs_strnicmp _strnicmp
#else
#include <pthread.h>
#include <strings.h>
typedef pthread_mutex_t pvs_mutex;
typedef struct pvs_event_s *pvs_event;
typedef pthread_t pvs_thread;
#define pvs_stricmp strcasecmp
#define pvs_strnicmp strncasecmp
#endif

void pvs_mutex_init(pvs_mutex *m);          /* recursive */
void pvs_mutex_destroy(pvs_mutex *m);
void pvs_mutex_lock(pvs_mutex *m);
void pvs_mutex_unlock(pvs_mutex *m);

/* manual-reset event: stays set until pvs_event_reset */
int  pvs_event_init(pvs_event *e);          /* 0 on success */
void pvs_event_destroy(pvs_event *e);
void pvs_event_set(pvs_event *e);
void pvs_event_reset(pvs_event *e);
int  pvs_event_wait(pvs_event *e, int ms);  /* 1 = set, 0 = timed out; ms < 0 = forever */

typedef void *(*pvs_thread_fn)(void *arg);
int  pvs_thread_start(pvs_thread *t, pvs_thread_fn fn, void *arg);  /* 0 on success; join or detach it later */
int  pvs_thread_start_detached(pvs_thread_fn fn, void *arg);         /* 0 on success */
void pvs_thread_join(pvs_thread *t);
void pvs_thread_detach(pvs_thread *t);

void pvs_sleep_ms(long ms);
double pvs_monotonic_s(void);                /* seconds from an arbitrary start, never goes back */
void pvs_gmtime(time_t t, struct tm *out);
void pvs_localtime(time_t t, struct tm *out);

#endif
