#ifndef SYNCHRONIZATION_H
#define SYNCHRONIZATION_H
#include "common.h"
#include <pthread.h>
typedef struct {
    pthread_mutex_t mutex;
    pthread_cond_t changed;
    uint64_t next_ticket, serving;
    unsigned readers;
    int writer;
    const char *writer_name;
} FileLock;
int file_lock_init(FileLock *lock);
int file_lock_acquire(FileLock *lock, const char *file, const char *user, int write);
void file_lock_release(FileLock *lock, const char *file, const char *user, int write);
#endif
