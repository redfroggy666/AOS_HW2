#ifndef COMMON_H
#define COMMON_H
#define _POSIX_C_SOURCE 200809L
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#define NAME_LEN 256
#define LINE_LEN 1024
#define MAX_FILES 256
#define USER_COUNT 6
#define CHUNK 4096
#define MAX_TRANSFER (1024ULL * 1024 * 1024)
int send_all(int fd, const void *buf, size_t len);
int recv_all(int fd, void *buf, size_t len);
/* 1: complete line, 0: EOF, -1: IO error, -2: invalid/overlong line. */
int recv_line(int fd, char *buf, size_t cap);
int send_line(int fd, const char *fmt, ...);
int send_file(int fd, FILE *file, uint64_t size, int demo);
int receive_file(int fd, FILE *file, uint64_t size, int demo);
int valid_filename(const char *name);
int valid_mode(const char *mode);
int parse_size(const char *s, uint64_t *size);
int parse_port(const char *s);
void log_use_clean_output(void);
void log_event(const char *fmt, ...);
#endif
