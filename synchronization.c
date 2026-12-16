/* FIFO 入場避免後到 Reader 不斷插隊；連續的 Reader 仍可共享持鎖。
 * 公平性假設持鎖操作最終結束，且等待 thread 能獲得 CPU 排程。 */
#include "synchronization.h"
#include <stdlib.h>

/* 若 condition 初始化失敗，回收已建立的 mutex，避免留下半初始化鎖。 */
int file_lock_init(FileLock *l) {
    l->next_ticket = l->serving = 0;
    l->readers = 0;
    l->writer = 0;
    l->writer_name = "none";
    int rc = pthread_mutex_init(&l->mutex, NULL);
    if (rc)
        return rc;
    rc = pthread_cond_init(&l->changed, NULL);
    if (rc)
        pthread_mutex_destroy(&l->mutex);
    return rc;
}

/* 呼叫者持有 l->mutex；日誌中的計數因此對應此事件的確切鎖狀態。 */
static void
state(FileLock *l, const char *event, const char *f, const char *u, int w, uint64_t ticket) {
    log_event("[LOCK] %s file=%s user=%s mode=%s ticket=%llu readers=%u writer=%s",
              event,
              f,
              u,
              w ? "WRITE" : "READ",
              (unsigned long long)ticket,
              l->readers,
              l->writer_name);
}

/* 取票及判斷入場條件必須在同一 critical section，防止重複票號或競態。 */
int file_lock_acquire(FileLock *l, const char *f, const char *u, int w) {
    pthread_mutex_lock(&l->mutex);
    uint64_t ticket = l->next_ticket++;
    state(l, "REQUEST", f, u, w, ticket);
    int waiting = 0;
    /* FIFO admission: adjacent readers overlap; readers arriving after a writer
       cannot bypass it. No metadata mutex is held while waiting here. */
    while (ticket != l->serving || l->writer || (w && l->readers)) {
        if (!waiting) {
            state(l, "WAITING", f, u, w, ticket);
            waiting = 1;
        }
        /* wait 會原子釋放 mutex；醒來時重新取得，並用 while 防範虛假喚醒。 */
        int rc = pthread_cond_wait(&l->changed, &l->mutex);
        if (rc) { /* A broken pthread primitive cannot safely preserve the queue. */
            log_event("[FATAL] pthread_cond_wait=%d", rc);
            _Exit(1);
        }
    }
    /* 入場即推進票號：下一位若也是 Reader，可在本 Reader 尚未釋放時入場。 */
    ++l->serving;
    if (w) {
        l->writer = 1;
        l->writer_name = u;
    } else
        ++l->readers;
    state(l, "ACQUIRED", f, u, w, ticket);
    pthread_cond_broadcast(&l->changed);
    pthread_mutex_unlock(&l->mutex);
    return 0;
}

/* 先更新狀態再喚醒所有等待者；只有票號及讀寫條件均符合者能繼續。 */
void file_lock_release(FileLock *l, const char *f, const char *u, int w) {
    pthread_mutex_lock(&l->mutex);
    if (w) {
        l->writer = 0;
        l->writer_name = "none";
    } else
        --l->readers;
    /* RELEASED 的 ticket=0 僅為日誌佔位值，不代表釋放者原本的票號。 */
    state(l, "RELEASED", f, u, w, 0);
    pthread_cond_broadcast(&l->changed);
    pthread_mutex_unlock(&l->mutex);
}
