/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Platform layer, see compat.h. */
#include "compat.h"

#include <stdlib.h>

#ifdef _WIN32

void pvs_mutex_init(pvs_mutex *m) { InitializeCriticalSection(m); }
void pvs_mutex_destroy(pvs_mutex *m) { DeleteCriticalSection(m); }
void pvs_mutex_lock(pvs_mutex *m) { EnterCriticalSection(m); }
void pvs_mutex_unlock(pvs_mutex *m) { LeaveCriticalSection(m); }

int pvs_event_init(pvs_event *e) { *e = CreateEventW(NULL, TRUE, FALSE, NULL); return *e ? 0 : -1; }
void pvs_event_destroy(pvs_event *e) { if (*e) CloseHandle(*e); *e = NULL; }
void pvs_event_set(pvs_event *e) { SetEvent(*e); }
void pvs_event_reset(pvs_event *e) { ResetEvent(*e); }
int pvs_event_wait(pvs_event *e, int ms)
{
    return WaitForSingleObject(*e, ms < 0 ? INFINITE : (DWORD)ms) == WAIT_OBJECT_0;
}

typedef struct { pvs_thread_fn fn; void *arg; } tramp_arg;
static DWORD WINAPI tramp(LPVOID p)
{
    tramp_arg a = *(tramp_arg *)p;
    free(p);
    a.fn(a.arg);
    return 0;
}
int pvs_thread_start(pvs_thread *t, pvs_thread_fn fn, void *arg)
{
    tramp_arg *a = malloc(sizeof *a);
    if (!a) return -1;
    a->fn = fn;
    a->arg = arg;
    *t = CreateThread(NULL, 0, tramp, a, 0, NULL);
    if (!*t) { free(a); return -1; }
    return 0;
}
int pvs_thread_start_detached(pvs_thread_fn fn, void *arg)
{
    pvs_thread t;
    if (pvs_thread_start(&t, fn, arg)) return -1;
    CloseHandle(t);
    return 0;
}
void pvs_thread_join(pvs_thread *t) { WaitForSingleObject(*t, INFINITE); CloseHandle(*t); *t = NULL; }
void pvs_thread_detach(pvs_thread *t) { CloseHandle(*t); *t = NULL; }

void pvs_sleep_ms(long ms) { Sleep((DWORD)ms); }
double pvs_monotonic_s(void)
{
    static LARGE_INTEGER freq;
    LARGE_INTEGER c;
    if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart / (double)freq.QuadPart;
}
void pvs_gmtime(time_t t, struct tm *out) { gmtime_s(out, &t); }
void pvs_localtime(time_t t, struct tm *out) { localtime_s(out, &t); }

#else /* POSIX */

#include <errno.h>

void pvs_mutex_init(pvs_mutex *m)
{
    pthread_mutexattr_t a;
    pthread_mutexattr_init(&a);
    pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(m, &a);
    pthread_mutexattr_destroy(&a);
}
void pvs_mutex_destroy(pvs_mutex *m) { pthread_mutex_destroy(m); }
void pvs_mutex_lock(pvs_mutex *m) { pthread_mutex_lock(m); }
void pvs_mutex_unlock(pvs_mutex *m) { pthread_mutex_unlock(m); }

struct pvs_event_s { pthread_mutex_t m; pthread_cond_t c; int set; };

int pvs_event_init(pvs_event *e)
{
    struct pvs_event_s *ev = calloc(1, sizeof *ev);
    if (!ev) return -1;
#ifdef __APPLE__
    pthread_cond_init(&ev->c, NULL);   /* macOS has no pthread_condattr_setclock; see pvs_event_wait */
#else
    pthread_condattr_t ca;
    pthread_condattr_init(&ca);
    pthread_condattr_setclock(&ca, CLOCK_MONOTONIC);   /* waits are not affected by clock changes */
    pthread_cond_init(&ev->c, &ca);
    pthread_condattr_destroy(&ca);
#endif
    pthread_mutex_init(&ev->m, NULL);
    *e = ev;
    return 0;
}
void pvs_event_destroy(pvs_event *e)
{
    if (!*e) return;
    pthread_cond_destroy(&(*e)->c);
    pthread_mutex_destroy(&(*e)->m);
    free(*e);
    *e = NULL;
}
void pvs_event_set(pvs_event *e)
{
    pthread_mutex_lock(&(*e)->m);
    (*e)->set = 1;
    pthread_cond_broadcast(&(*e)->c);
    pthread_mutex_unlock(&(*e)->m);
}
void pvs_event_reset(pvs_event *e)
{
    pthread_mutex_lock(&(*e)->m);
    (*e)->set = 0;
    pthread_mutex_unlock(&(*e)->m);
}
#ifdef __APPLE__
/* macOS: wait a relative time, recomputed from the monotonic clock after every wake-up,
   so changing the wall clock can't stretch or cut short a wait (the same effect as
   CLOCK_MONOTONIC on Linux). */
int pvs_event_wait(pvs_event *e, int ms)
{
    struct pvs_event_s *ev = *e;
    double end = pvs_monotonic_s() + ms / 1000.0;
    pthread_mutex_lock(&ev->m);
    while (!ev->set) {
        if (ms < 0) { pthread_cond_wait(&ev->c, &ev->m); continue; }
        double left = end - pvs_monotonic_s();
        if (left <= 0) break;
        struct timespec rel;
        rel.tv_sec = (time_t)left;
        rel.tv_nsec = (long)((left - (double)rel.tv_sec) * 1e9);
        pthread_cond_timedwait_relative_np(&ev->c, &ev->m, &rel);
    }
    int set = ev->set;
    pthread_mutex_unlock(&ev->m);
    return set;
}
#else
int pvs_event_wait(pvs_event *e, int ms)
{
    struct pvs_event_s *ev = *e;
    struct timespec until;
    clock_gettime(CLOCK_MONOTONIC, &until);
    if (ms >= 0) {
        until.tv_sec += ms / 1000;
        until.tv_nsec += (long)(ms % 1000) * 1000000L;
        if (until.tv_nsec >= 1000000000L) { until.tv_sec++; until.tv_nsec -= 1000000000L; }
    }
    pthread_mutex_lock(&ev->m);
    int rc = 0;
    while (!ev->set && rc != ETIMEDOUT)
        rc = ms < 0 ? pthread_cond_wait(&ev->c, &ev->m) : pthread_cond_timedwait(&ev->c, &ev->m, &until);
    int set = ev->set;
    pthread_mutex_unlock(&ev->m);
    return set;
}
#endif

int pvs_thread_start(pvs_thread *t, pvs_thread_fn fn, void *arg) { return pthread_create(t, NULL, fn, arg) ? -1 : 0; }
int pvs_thread_start_detached(pvs_thread_fn fn, void *arg)
{
    pthread_t t;
    if (pthread_create(&t, NULL, fn, arg)) return -1;
    pthread_detach(t);
    return 0;
}
void pvs_thread_join(pvs_thread *t) { pthread_join(*t, NULL); }
void pvs_thread_detach(pvs_thread *t) { pthread_detach(*t); }

void pvs_sleep_ms(long ms)
{
    struct timespec ts = { ms / 1000, (ms % 1000) * 1000000L };
    while (nanosleep(&ts, &ts) == -1 && errno == EINTR) {}
}
double pvs_monotonic_s(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}
void pvs_gmtime(time_t t, struct tm *out) { gmtime_r(&t, out); }
void pvs_localtime(time_t t, struct tm *out) { localtime_r(&t, out); }

#endif
