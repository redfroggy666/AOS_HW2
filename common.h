/* Client/Server 共用協定與工具。控制訊息以 LF 結尾，檔案以事先宣告的
 * byte 數量分界；二進位內容不使用換行或 NUL 作為結束標記。 */
#ifndef COMMON_H
#define COMMON_H

/* 必須在系統標頭前啟用 POSIX API；macOS 另由 Makefile 啟用 Darwin 巨集。 */
#define _POSIX_C_SOURCE 200809L
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>

/* 字串容量包含結尾 NUL；MAX_FILES 同時限制檔案表與每人能力清單。 */
#define NAME_LEN 256
#define LINE_LEN 1024
#define MAX_FILES 256
#define USER_COUNT 6
#define CHUNK 4096
/* 最大傳輸／管理檔案大小為 1 GiB；使用寬整數避免大小運算溢位。 */
#define MAX_TRANSFER (1024ULL * 1024 * 1024)
/* 完整處理 len bytes；成功回傳 0，網路錯誤或提前 EOF 回傳 -1。 */
int send_all(int fd, const void *buf, size_t len);
int recv_all(int fd, void *buf, size_t len);
/* 1: complete line, 0: EOF, -1: IO error, -2: invalid/overlong line. */
int recv_line(int fd, char *buf, size_t cap);
/* 格式化並附加 LF；呼叫端 fmt 本身不需加換行。回傳 0 或 -1。 */
int send_line(int fd, const char *fmt, ...);
/* 從 FILE 的目前位置傳送／接收 size bytes；不負責關閉 FILE 或 socket。
 * size=0 合法；demo 非零時每個 chunk 加入延遲。成功 0，失敗 -1。 */
int send_file(int fd, FILE *file, uint64_t size, int demo);
int receive_file(int fd, FILE *file, uint64_t size, int demo);
/* 驗證成功為 1，失敗為 0；檔名僅限安全 basename，mode 嚴格為六字元。 */
int valid_filename(const char *name);
int valid_mode(const char *mode);
/* 純十進位大小，不允許正負號；成功寫入 *size 並回傳 0，失敗 -1。 */
int parse_size(const char *s, uint64_t *size);
/* 成功回傳 1..65535，無效輸入回傳 -1。 */
int parse_port(const char *s);
/* 僅在建立 threads 前啟用精簡日誌；不改變傳輸與同步行為。 */
void log_use_clean_output(void);
/* 以 mutex 保證一筆日誌完整輸出，避免多 thread 的文字片段交錯。 */
void log_event(const char *fmt, ...);

#endif
