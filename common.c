/* 共用實作：TCP 完整收送、輸入驗證、Demo 節流與 thread-safe 日誌。 */
#include "common.h"
#include <sys/socket.h>
#include <errno.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>
#include <pthread.h>
#include <time.h>
#include <ctype.h>
#include <inttypes.h>
static pthread_mutex_t log_mutex = PTHREAD_MUTEX_INITIALIZER;
static int clean_output;

/* 啟動階段選定輸出模式；之後 threads 只讀 clean_output，無須動態切換。 */
void log_use_clean_output(void) {
    /* Called once by the server before any client threads are started. */
    clean_output = 1;
}

/* 精簡模式省略 chunk 進度與初次授權訊息，保留重要操作及重查結果。 */
static int hide_clean_event(const char *fmt) {
    /* Detailed mode still emits these records for automated acceptance tests. */
    return !strcmp(fmt, "[TRANSFER] fd=%d bytes=%" PRIu64 "/%" PRIu64) ||
           !strcmp(fmt, "[CAPABILITY] user=%s file=%s query=%s result=%s stage=initial");
}

/* 過濾重複快照／REQUEST；僅移除日誌中的票號，並不影響真正的 FIFO 排隊。
 * memmove 支援重疊區域，適合將後半段字串向前搬移。 */
static int clean_line_visible(char *line) {
    if (!strncmp(line, "[CAPABILITY][OPERATION]", sizeof "[CAPABILITY][OPERATION]" - 1) ||
        !strncmp(line, "[CAPABILITY][QUERY]", sizeof "[CAPABILITY][QUERY]" - 1) ||
        !strncmp(line, "[LOCK] REQUEST ", sizeof "[LOCK] REQUEST " - 1))
        return 0;
    if (!strncmp(line, "[LOCK] ", sizeof "[LOCK] " - 1)) {
        char *ticket = strstr(line, " ticket=");
        char *readers = ticket ? strstr(ticket, " readers=") : NULL;
        if (readers)
            memmove(ticket, readers, strlen(readers) + 1);
    }
    return 1;
}

/* 詳細模式使用 epoch 奈秒時間戳，精簡模式使用本地時分秒及毫秒。
 * log_mutex 只保護輸出，不反向取得 metadata 或 FileLock，避免鎖順序循環。 */
void log_event(const char *fmt, ...) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    va_list ap;
    va_start(ap, fmt);
    if (clean_output) {
        if (hide_clean_event(fmt)) {
            va_end(ap);
            return;
        }
        /* Full capability snapshots can contain MAX_FILES long file names. */
        char line[MAX_FILES * (NAME_LEN + 8) + 128];
        vsnprintf(line, sizeof line, fmt, ap);
        va_end(ap);
        if (!clean_line_visible(line))
            return;
        char stamp[16] = "--:--:--";
        struct tm local;
        if (localtime_r(&ts.tv_sec, &local))
            strftime(stamp, sizeof stamp, "%H:%M:%S", &local);
        pthread_mutex_lock(&log_mutex);
        fprintf(stdout, "[%s.%03ld] %s\n", stamp, ts.tv_nsec / 1000000L, line);
    } else {
        pthread_mutex_lock(&log_mutex);
        fprintf(stdout, "[%lld.%09ld] ", (long long)ts.tv_sec, ts.tv_nsec);
        vfprintf(stdout, fmt, ap);
        va_end(ap);
        fputc('\n', stdout);
    }
    fflush(stdout);
    pthread_mutex_unlock(&log_mutex);
}

/* TCP 可能只送出部分 bytes；每次依實際送出的長度推進指標。
 * EINTR 可重試，其他錯誤交由 session 清理；SIGPIPE 由 main 統一忽略。 */
int send_all(int fd, const void *data, size_t len) {
    const unsigned char *p = data;
    while (len) {
        ssize_t n = send(fd, p, len, 0);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return -1;
        p += n;
        len -= (size_t)n;
    }
    return 0;
}

/* 精確接收指定長度；recv=0 表示對端關閉，尚未收齊時視為失敗。 */
int recv_all(int fd, void *data, size_t len) {
    unsigned char *p = data;
    while (len) {
        ssize_t n = recv(fd, p, len, 0);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return -1;
        p += n;
        len -= (size_t)n;
    }
    return 0;
}

/* 逐 byte 讀到 LF，避免多讀到接續的 binary payload；成功時移除 LF 並補 NUL。
 * 過長、CR、NUL 或半行 EOF 都是無效訊息，呼叫端應關閉連線而非繼續解析。 */
int recv_line(int fd, char *buf, size_t cap) {
    size_t used = 0;
    while (used + 1 < cap) {
        unsigned char c;
        ssize_t n = recv(fd, &c, 1, 0);
        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0)
            return -1;
        if (!n)
            return used ? -2 : 0;
        if (c == '\n') {
            buf[used] = 0;
            return 1;
        }
        if (c == 0 || c == '\r')
            return -2;
        buf[used++] = (char)c;
    }
    return -2;
}

/* 預留換行空間；vsnprintf 截斷時拒絕送出，避免傳送不完整的控制訊息。 */
int send_line(int fd, const char *fmt, ...) {
    char buf[LINE_LEN];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n < 0 || (size_t)n >= sizeof buf - 1)
        return -1;
    buf[n++] = '\n';
    return send_all(fd, buf, (size_t)n);
}

/* sending 決定 FILE→socket 或 socket→FILE。記憶體僅使用一個 CHUNK buffer；
 * 只傳宣告的 size bytes，保留後續 ACK/COMMIT 的協定邊界。 */
static int transfer(int fd, FILE *file, uint64_t size, int demo, int sending) {
    unsigned char buf[CHUNK];
    uint64_t done = 0, next = 1024 * 1024;
    while (done < size) {
        size_t n = size - done > CHUNK ? CHUNK : (size_t)(size - done);
        if (sending) {
            if (fread(buf, 1, n, file) != n || send_all(fd, buf, n))
                return -1;
        } else if (recv_all(fd, buf, n) || fwrite(buf, 1, n, file) != n)
            return -1;
        done += n;
        /* 延遲僅用於可觀察性，真正的讀寫互斥由 Server 的 FileLock 保證。 */
        if (demo) {
            struct timespec delay = {0, 5000000};
            while (nanosleep(&delay, &delay) && errno == EINTR) {
            }
            if (done >= next || done == size) {
                log_event("[TRANSFER] fd=%d bytes=%" PRIu64 "/%" PRIu64, fd, done, size);
                next += 1024 * 1024;
            }
        }
    }
    return 0;
}

/* 傳送端薄包裝：不在此加入額外 header，大小由呼叫端的協定訊息宣告。 */
int send_file(int fd, FILE *f, uint64_t size, int demo) {
    return transfer(fd, f, size, demo, 1);
}

/* 接收成功只代表 bytes 已寫入 stdio；呼叫端仍須檢查 flush/close 結果。 */
int receive_file(int fd, FILE *f, uint64_t size, int demo) {
    return transfer(fd, f, size, demo, 0);
}

/* 白名單限制單層 ASCII 檔名，拒絕路徑分隔符、隱藏檔與 .. 跳脫。
 * 呼叫端另搭配 O_NOFOLLOW，避免追隨最後一段的符號連結。 */
int valid_filename(const char *s) {
    size_t n = strlen(s);
    if (!n || n >= NAME_LEN || s[0] == '.' || strstr(s, ".."))
        return 0;
    for (size_t i = 0; i < n; ++i)
        if (!((s[i] >= 'a' && s[i] <= 'z') || (s[i] >= 'A' && s[i] <= 'Z') ||
              (s[i] >= '0' && s[i] <= '9') || s[i] == '_' || s[i] == '-' || s[i] == '.'))
            return 0;
    return 1;
}

/* owner/group/others 各佔兩格：偶數索引是 r 或 -，奇數索引是 w 或 -。 */
int valid_mode(const char *s) {
    if (strlen(s) != 6)
        return 0;
    for (int i = 0; i < 6; ++i)
        if (s[i] != '-' && s[i] != (i % 2 ? 'w' : 'r'))
            return 0;
    return 1;
}

/* 先排除空字串與非數字，再檢查 strtoull 溢位及協定的 1 GiB 上限。 */
int parse_size(const char *s, uint64_t *size) {
    if (!*s)
        return -1;
    for (const char *p = s; *p; ++p)
        if (*p < '0' || *p > '9')
            return -1;
    errno = 0;
    char *end;
    unsigned long long n = strtoull(s, &end, 10);
    if (errno || *end || n > MAX_TRANSFER)
        return -1;
    *size = (uint64_t)n;
    return 0;
}

/* 重用十進位解析，再縮限至 TCP 可用的非零 16-bit port 範圍。 */
int parse_port(const char *s) {
    uint64_t n;
    return parse_size(s, &n) || !n || n > 65535 ? -1 : (int)n;
}
