/* 每檔案獨立的公平讀寫鎖；使用 pthread Mutex + Condition Variable。 */
#ifndef SYNCHRONIZATION_H
#define SYNCHRONIZATION_H

#include "common.h"
#include <pthread.h>
typedef struct {
    /* 只保護排隊與狀態更新，不在完整網路傳輸期間持有此內部 mutex。 */
    pthread_mutex_t mutex;
    pthread_cond_t changed;
    uint64_t next_ticket, serving; /* 下一張票號、目前允許入場的票號。 */
    unsigned readers;              /* 正在持有共享鎖的 Reader 數量。 */
    int writer;
    const char *writer_name; /* 指向固定帳號字串，供日誌顯示，不負責釋放。 */
} FileLock;
/* 初始化一次；成功回傳 0，失敗回傳 pthread 錯誤碼。 */
int file_lock_init(FileLock *lock);
/* 阻塞直到可入場；write 非零為獨占寫入。呼叫時不可持有 metadata Mutex。 */
int file_lock_acquire(FileLock *lock, const char *file, const char *user, int write);
/* 每次成功 acquire 都必須配對 release，包含傳輸失敗路徑。 */
void file_lock_release(FileLock *lock, const char *file, const char *user, int write);

#endif
