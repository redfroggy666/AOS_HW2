#include "synchronization.h"
#include <stdlib.h>

int file_lock_init(FileLock *l) {
    l->next_ticket = l->serving = 0; l->readers = 0; l->writer = 0; l->writer_name = "none";
    int rc = pthread_mutex_init(&l->mutex, NULL);
    if (rc) return rc;
    rc = pthread_cond_init(&l->changed, NULL);
    if (rc) pthread_mutex_destroy(&l->mutex);
    return rc;
}
static void state(FileLock *l, const char *event, const char *f, const char *u, int w, uint64_t ticket) {
    log_event("[LOCK] %s file=%s user=%s mode=%s ticket=%llu readers=%u writer=%s", event, f, u,
              w ? "WRITE" : "READ", (unsigned long long)ticket, l->readers, l->writer_name);
}
int file_lock_acquire(FileLock *l, const char *f, const char *u, int w) {
    pthread_mutex_lock(&l->mutex);
    uint64_t ticket = l->next_ticket++;
    state(l, "REQUEST", f, u, w, ticket);
    int waiting = 0;
    /* FIFO admission: adjacent readers overlap; readers arriving after a writer
       cannot bypass it. No metadata mutex is held while waiting here. */
    while (ticket != l->serving || l->writer || (w && l->readers)) {
        if (!waiting) { state(l, "WAITING", f, u, w, ticket); waiting = 1; }
        int rc = pthread_cond_wait(&l->changed, &l->mutex);
        if (rc) { /* A broken pthread primitive cannot safely preserve the queue. */
            log_event("[FATAL] pthread_cond_wait=%d", rc);
            _Exit(1);
        }
    }
    ++l->serving;
    if (w) { l->writer = 1; l->writer_name = u; } else ++l->readers;
    state(l, "ACQUIRED", f, u, w, ticket);
    pthread_cond_broadcast(&l->changed);
    pthread_mutex_unlock(&l->mutex);
    return 0;
}
void file_lock_release(FileLock *l, const char *f, const char *u, int w) {
    pthread_mutex_lock(&l->mutex);
    if (w) { l->writer = 0; l->writer_name = "none"; } else --l->readers;
    state(l, "RELEASED", f, u, w, 0);
    pthread_cond_broadcast(&l->changed);
    pthread_mutex_unlock(&l->mutex);
}
