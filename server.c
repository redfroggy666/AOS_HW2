/* 遠端檔案管理 Server：每條 TCP 連線由獨立 pthread 處理。
 * metadata Mutex 保護檔案資訊與使用者能力；每檔 FileLock 保護完整傳輸。
 * 權限與 metadata 僅存記憶體，啟動時不自動收編磁碟上的既有檔案。 */
#include "common.h"
#include "capability.h"
#include "synchronization.h"
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <netinet/in.h>
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <inttypes.h>
#include <time.h>

/* 檔案表元素建立後不移動或刪除，其他 threads 可安全保留其位址。
 * owner 是 users 的索引，群組由該使用者的固定 group 推得。 */
typedef struct {
    char name[NAME_LEN], mode[7];
    int owner;
    uint64_t size;
    time_t created, modified; /* Unix 時間；寫入成功與改權限時更新 modified。 */
    FileLock lock;
} ManagedFile;
static ManagedFile files[MAX_FILES];
static size_t file_count;
/* 涵蓋 files/file_count 及 users 的 entries/count，確保權限更新為一致快照。 */
static pthread_mutex_t metadata = PTHREAD_MUTEX_INITIALIZER;
static int demo, directory_fd;
/* Lock ordering: lookup/check under metadata, RELEASE metadata, acquire file
   lock, then briefly acquire metadata to recheck/commit. changemode only takes
   metadata. No network IO or file-lock waits while holding metadata. File table
   entries never move or disappear, so pointers remain valid for all threads.
   Authorization linearizes at the post-lock capability check; transfers already
   admitted finish with their original grant even if changemode follows. */
/* 鎖順序：metadata 初查 → 釋放 metadata → 等 file lock → metadata 重查。
 * 不可持有 metadata 等 file lock 或傳輸網路資料；changemode 只取 metadata。
 * 重查通過即為授權生效時點，後續改權限不會中斷已獲准的傳輸。
 * 查詢檔案表時，呼叫端必須已持有 metadata Mutex。 */
static ManagedFile *lookup(const char *name) {
    for (size_t i = 0; i < file_count; ++i)
        if (!strcmp(files[i].name, name))
            return &files[i];
    return NULL;
}

/* 統一記錄拒絕原因並回覆 ERR；回傳值沿用 send_line 的 0/-1。 */
static int denied(int fd, int u, const char *reason) {
    log_event("[DENIED] user=%s Reason: %s", users[u].username, reason);
    return send_line(fd, "ERR %s", reason);
}

/* 初查減少不必要排隊；取得鎖後重查以處理等待期間的權限撤銷。
 * 成功回傳已持有對應讀／寫鎖的檔案；呼叫者須負責釋鎖。
 * 失敗回覆 ERR 並回傳 NULL，若已取得 file lock 則先釋放。 */
static ManagedFile *authorize(int fd, int u, const char *name, int write) {
    pthread_mutex_lock(&metadata);
    ManagedFile *f = lookup(name);
    int allowed = f && capability_check(u, name, write);
    log_event("[CAPABILITY] user=%s file=%s query=%s result=%s stage=initial",
              users[u].username,
              name,
              write ? "WRITE" : "READ",
              allowed ? "granted" : "denied");
    pthread_mutex_unlock(&metadata);
    if (!allowed) {
        denied(
            fd, u, f ? (write ? "No WRITE capability" : "No READ capability") : "File not found");
        return NULL;
    }
    file_lock_acquire(&f->lock, name, users[u].username, write);
    pthread_mutex_lock(&metadata);
    allowed = capability_check(u, name, write);
    log_event("[CAPABILITY] user=%s file=%s query=%s result=%s stage=recheck",
              users[u].username,
              name,
              write ? "WRITE" : "READ",
              allowed ? "granted" : "denied");
    capability_snapshot("QUERY");
    pthread_mutex_unlock(&metadata);
    if (!allowed) {
        file_lock_release(&f->lock, name, users[u].username, write);
        denied(fd, u, "Capability revoked while waiting");
        return NULL;
    }
    return f;
}

/* 建立空檔、初始化獨立鎖及所有人的能力清單。
 * O_EXCL 避免覆蓋磁碟既有檔；初始化失敗時刪除剛建立的檔案。
 * 發布 file_count 前完成初始化，其他 threads 不會看見半成品。 */
static int create_file(int fd, int u, const char *name, const char *mode) {
    if (!valid_mode(mode))
        return denied(fd, u, "Invalid permission format");
    pthread_mutex_lock(&metadata);
    int result;
    if (lookup(name)) {
        pthread_mutex_unlock(&metadata);
        return denied(fd, u, "File already exists");
    }
    if (file_count == MAX_FILES) {
        pthread_mutex_unlock(&metadata);
        return denied(fd, u, "File table full");
    }
    int out = openat(directory_fd, name, O_CREAT | O_EXCL | O_WRONLY | O_NOFOLLOW, 0600);
    if (out < 0) {
        pthread_mutex_unlock(&metadata);
        return denied(fd, u, "Cannot create file (exists or IO error)");
    }
    if (close(out)) {
        unlinkat(directory_fd, name, 0);
        pthread_mutex_unlock(&metadata);
        return denied(fd, u, "Close failed");
    }
    ManagedFile *f = &files[file_count];
    result = file_lock_init(&f->lock);
    if (result) {
        unlinkat(directory_fd, name, 0);
        pthread_mutex_unlock(&metadata);
        return denied(fd, u, "Lock initialization failed");
    }
    snprintf(f->name, sizeof f->name, "%s", name);
    snprintf(f->mode, sizeof f->mode, "%s", mode);
    f->owner = u;
    f->created = f->modified = time(NULL);
    f->size = 0;
    ++file_count;
    capability_update(name, u, mode);
    capability_snapshot("CREATE");
    pthread_mutex_unlock(&metadata);
    return send_line(fd, "OK Created %s", name);
}

/* Owner 才能改權限；即使 Owner 自己沒有讀寫能力，仍保有此管理權。
 * BEFORE、mode 更新與六人 entries 更新共用同一 critical section。
 * 不等待 file lock，讓新權限能立即影響後續授權重查。 */
static int change_mode(int fd, int u, const char *name, const char *mode) {
    if (!valid_mode(mode))
        return denied(fd, u, "Invalid permission format");
    pthread_mutex_lock(&metadata);
    ManagedFile *f = lookup(name);
    if (!f || f->owner != u) {
        pthread_mutex_unlock(&metadata);
        return denied(fd, u, f ? "Only owner may change mode" : "File not found");
    }
    capability_snapshot("BEFORE");
    snprintf(f->mode, sizeof f->mode, "%s", mode);
    f->modified = time(NULL);
    capability_update(name, u, mode);
    capability_snapshot("AFTER");
    pthread_mutex_unlock(&metadata);
    return send_line(fd, "OK Mode changed");
}

/* READ 協定：DATA size → 精確 size bytes → Client ACK → OK。
 * Read lock 一直持有到收到 ACK 或發生錯誤，避免傳輸中被 Writer 改寫。
 * fdopen 成功後由 fclose 關閉底層 fd，失敗時則自行 close。 */
static int read_file(int fd, int u, const char *name) {
    ManagedFile *f = authorize(fd, u, name, 0);
    if (!f)
        return 0;
    int in = openat(directory_fd, name, O_RDONLY | O_NOFOLLOW), result = -1, completed = 0;
    struct stat st;
    FILE *stream = NULL;
    if (in >= 0 && !fstat(in, &st) && S_ISREG(st.st_mode))
        stream = fdopen(in, "rb");
    if (!stream) {
        if (in >= 0)
            close(in);
        result = send_line(fd, "ERR Cannot open file");
    } else {
        char ack[LINE_LEN];
        if (!send_line(fd, "DATA %" PRIu64, (uint64_t)st.st_size) &&
            !send_file(fd, stream, (uint64_t)st.st_size, demo) &&
            recv_line(fd, ack, sizeof ack) == 1 && !strcmp(ack, "ACK")) {
            result = send_line(fd, "OK Read complete");
            completed = result == 0;
        }
        if (fclose(stream))
            result = -1;
    }
    log_event("[TRANSFER] file=%s user=%s READ %s",
              name,
              users[u].username,
              completed ? "COMPLETE" : "FAILED");
    file_lock_release(&f->lock, name, users[u].username, 0);
    return result;
}

/* Append 的準備步驟：分塊複製舊內容到 staging 檔，不修改原檔。
 * 回傳 0 表示複製到 EOF，-1 表示讀寫失敗；不負責關閉兩個 FILE。 */
static int copy_existing(FILE *in, FILE *out) {
    unsigned char buf[CHUNK];
    for (;;) {
        size_t n = fread(buf, 1, sizeof buf, in);
        if (n && fwrite(buf, 1, n, out) != n)
            return -1;
        /* A short fread can indicate EOF or an error; do not reuse a stream
           whose position became indeterminate after a failed read. */
        if (n < sizeof buf)
            return ferror(in) ? -1 : 0;
    }
}

/* WRITE 協定：READY → size bytes → COMMIT → 原子替換 → OK。
 * o 從空暫存檔開始；a 先複製原檔再接收新內容，兩者皆持獨占鎖。
 * 所有已取得鎖的路徑最後都進入 done，確保失敗或斷線不留下永久鎖定。 */
static int write_file(int fd, int u, const char *name, char mode, uint64_t size) {
    ManagedFile *f = authorize(fd, u, name, 1);
    if (!f)
        return 0;
    /* 同目錄唯一暫存名稱可避免多 Client 碰撞，並支援同檔案系統 rename。 */
    char temp[] = "server_files/.upload-XXXXXX";
    int out = mkstemp(temp), result = -1, committed = 0;
    FILE *stream = out < 0 ? NULL : fdopen(out, "wb");
    if (!stream && out >= 0)
        close(out);
    if (!stream) {
        result = send_line(fd, "ERR Cannot stage upload");
        goto done;
    }
    if (mode == 'a') {
        int in = openat(directory_fd, name, O_RDONLY | O_NOFOLLOW);
        FILE *old = in < 0 ? NULL : fdopen(in, "rb");
        if (!old) {
            if (in >= 0)
                close(in);
            goto failure;
        }
        struct stat original;
        if (fstat(in, &original) || !S_ISREG(original.st_mode) || original.st_size < 0 ||
            (uint64_t)original.st_size > MAX_TRANSFER - size) {
            fclose(old);
            fclose(stream);
            stream = NULL;
            result = send_line(fd, "ERR Resulting file exceeds 1 GiB or invalid source");
            goto done;
        }
        int rc = copy_existing(old, stream);
        if (fclose(old))
            rc = -1;
        if (rc)
            goto failure;
    }
    /* 準備完成才允許 Client 傳 payload；拒絕授權時不會到達此處。 */
    if (send_line(fd, "READY"))
        goto failure;
    char commit[LINE_LEN];
    if (receive_file(fd, stream, size, demo) || recv_line(fd, commit, sizeof commit) != 1 ||
        strcmp(commit, "COMMIT"))
        goto failure;
    if (fflush(stream))
        goto failure;
    if (fclose(stream)) {
        stream = NULL;
        goto failure;
    }
    stream = NULL;
    /* rename is atomic: failures leave the original file intact, including append. */
    if (renameat(directory_fd, strrchr(temp, '/') + 1, directory_fd, name))
        goto failure;
    /* rename 後資料已提交；即使稍後 OK 回覆失敗，也不能當成未提交重試。
     * 此為原子替換，不包含 fsync 所提供的斷電持久性保證。 */
    committed = 1;
    struct stat st;
    pthread_mutex_lock(&metadata);
    if (!fstatat(directory_fd, name, &st, AT_SYMLINK_NOFOLLOW))
        f->size = (uint64_t)st.st_size;
    f->modified = time(NULL);
    pthread_mutex_unlock(&metadata);
    result = send_line(fd, "OK Write complete");
    goto done;
failure:
    if (stream)
        fclose(stream);
    /* On protocol/IO failure close the connection; byte boundaries are no longer reliable. */
    result = -1;
done:
    /* rename 成功後原暫存名稱已不存在；失敗時則清除未提交的內容。 */
    if (out >= 0)
        unlink(temp);
    log_event("[TRANSFER] file=%s user=%s WRITE %s",
              name,
              users[u].username,
              committed ? "COMMITTED" : "FAILED");
    file_lock_release(&f->lock, name, users[u].username, 1);
    return result;
}

/* 先複製 metadata 成固定文字快照，再釋放 mutex 逐行傳送。
 * LIST 宣告行數；列出 metadata 不代表使用者擁有內容讀取權。 */
static int list_files(int fd) {
    /* Snapshot before networking; a slow client cannot monopolize metadata. */
    char rows[MAX_FILES][512];
    size_t n;
    pthread_mutex_lock(&metadata);
    n = file_count;
    for (size_t i = 0; i < n; ++i) {
        ManagedFile *f = &files[i];
        snprintf(rows[i],
                 sizeof rows[i],
                 "%s %s %s %s %" PRIu64 " %lld %lld",
                 f->name,
                 users[f->owner].username,
                 users[f->owner].group,
                 f->mode,
                 f->size,
                 (long long)f->created,
                 (long long)f->modified);
    }
    pthread_mutex_unlock(&metadata);
    if (send_line(fd, "LIST %zu", n))
        return -1;
    for (size_t i = 0; i < n; ++i)
        if (send_line(fd, "%s", rows[i]))
            return -1;
    return 0;
}

/* 一條連線一個 session：接管並釋放 accept 端配置的 fd 參數。
 * 先 HELLO 登入，接著逐行處理指令；傳輸錯誤時結束 session 並關閉 socket。 */
static void *session(void *arg) {
    int fd = *(int *)arg;
    free(arg);
    struct timeval timeout = {30, 0};
    if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout) ||
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof timeout)) {
        close(fd);
        return NULL;
    }
    char line[LINE_LEN], *save, *args[6];
    int u = -1;
    if (recv_line(fd, line, sizeof line) != 1)
        goto end;
    char username[32], extra;
    /* 額外的 %c 用來拒絕多餘參數（例如 Client 自行宣告群組）。
     * 這只是帳號名稱辨識，沒有密碼驗證，不提供防冒名登入能力。 */
    if (sscanf(line, "HELLO %31s %c", username, &extra) != 1 || strncmp(line, "HELLO ", 6) ||
        (u = user_index(username)) < 0) {
        send_line(fd, "ERR Unknown user or invalid login");
        goto end;
    }
    log_event("[LOGIN] user=%s group=%s fd=%d", users[u].username, users[u].group, fd);
    if (send_line(fd, "OK %s %s", users[u].username, users[u].group))
        goto end;
    for (;;) {
        /* Interactive users may remain idle indefinitely. Only login and file
           transfer IO have a 30s no-progress timeout, not the CLI prompt. */
        struct timeval idle = {0, 0};
        if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &idle, sizeof idle))
            break;
        int rc = recv_line(fd, line, sizeof line);
        if (rc != 1) {
            if (rc == -2)
                send_line(fd, "ERR Invalid or overlong input");
            break;
        }
        if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout))
            break;
        /* strtok_r 的解析狀態存在本 thread 的 save，避免 threads 互相干擾。
         * 指令只交給下列函式處理，不會呼叫 shell 執行使用者輸入。 */
        int count = 0;
        for (char *t = strtok_r(line, " \t", &save); t && count < 6;
             t = strtok_r(NULL, " \t", &save))
            args[count++] = t;
        pthread_mutex_lock(&metadata);
        log_event("[COMMAND] user=%s command=%s file=%s",
                  users[u].username,
                  count ? args[0] : "(empty)",
                  count > 1 ? args[1] : "-");
        capability_snapshot("OPERATION");
        pthread_mutex_unlock(&metadata);
        if (!count)
            rc = denied(fd, u, "Empty command");
        else if (!strcmp(args[0], "exit") && count == 1) {
            send_line(fd, "OK Bye");
            break;
        } else if (!strcmp(args[0], "whoami") && count == 1)
            rc = send_line(fd, "OK %s %s", users[u].username, users[u].group);
        else if (!strcmp(args[0], "help") && count == 1)
            rc = send_line(
                fd, "OK create FILE MODE | read FILE | write FILE o/a | changemode FILE MODE | ls | whoami | help | exit");
        else if (!strcmp(args[0], "ls") && count == 1)
            rc = list_files(fd);
        else if (count > 1 && !valid_filename(args[1]))
            rc = denied(fd, u, "Invalid filename");
        else if (count == 3 && !strcmp(args[0], "create"))
            rc = create_file(fd, u, args[1], args[2]);
        else if (count == 3 && !strcmp(args[0], "changemode"))
            rc = change_mode(fd, u, args[1], args[2]);
        else if (count == 2 && !strcmp(args[0], "read"))
            rc = read_file(fd, u, args[1]);
        else if (count == 4 && !strcmp(args[0], "write") &&
                 (!strcmp(args[2], "o") || !strcmp(args[2], "a"))) {
            uint64_t size;
            rc = parse_size(args[3], &size) ? denied(fd, u, "Invalid size (maximum 1 GiB)")
                                            : write_file(fd, u, args[1], args[2][0], size);
        } else
            rc = denied(fd, u, "Invalid command or arguments");
        if (rc < 0)
            break;
    }
end:
    log_event("[DISCONNECT] user=%s fd=%d", u < 0 ? "unknown" : users[u].username, fd);
    close(fd);
    return NULL;
}

/* 建立 IPv4 listener（所有本機介面），accept 後將 socket 移交新 thread。
 * --demo 加 chunk 延遲；--demo-clean 另精簡日誌，兩者同步機制相同。 */
int main(int argc, char **argv) {
    if ((argc != 2 && argc != 3) || parse_port(argv[1]) < 0 ||
        (argc == 3 && strcmp(argv[2], "--demo") && strcmp(argv[2], "--demo-clean"))) {
        fprintf(stderr, "Usage: %s PORT [--demo | --demo-clean]\n", argv[0]);
        return 1;
    }
    demo = argc == 3;
    if (demo && !strcmp(argv[2], "--demo-clean"))
        log_use_clean_output();
    /* 對端斷線時讓 send 回傳錯誤，避免 SIGPIPE 終止整個 Server。 */
    signal(SIGPIPE, SIG_IGN);
    if (mkdir("server_files", 0700) && errno != EEXIST) {
        perror("mkdir");
        return 1;
    }
    /* 以 directory fd 作為 openat/renameat 的基準，配合安全 basename。
     * O_NOFOLLOW 拒絕最後一段為符號連結；不取代對本機檔案系統的信任。 */
    directory_fd = open("server_files", O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (directory_fd < 0) {
        perror("server_files");
        return 1;
    }
    int fd = socket(AF_INET, SOCK_STREAM, 0), yes = 1;
    if (fd < 0) {
        perror("socket");
        close(directory_fd);
        return 1;
    }
    if (setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes)) {
        perror("setsockopt");
        close(fd);
        close(directory_fd);
        return 1;
    }
    struct sockaddr_in addr = {.sin_family = AF_INET,
                               .sin_port = htons((unsigned short)parse_port(argv[1])),
                               .sin_addr = {.s_addr = htonl(INADDR_ANY)}};
    if (bind(fd, (struct sockaddr *)&addr, sizeof addr) || listen(fd, 64)) {
        perror("bind/listen");
        close(fd);
        close(directory_fd);
        return 1;
    }
    log_event("[SERVER] listening port=%s demo=%d metadata=in-memory", argv[1], demo);
    for (;;) {
        int client = accept(fd, NULL, NULL);
        if (client < 0) {
            if (errno == EINTR)
                continue;
            perror("accept");
            continue;
        }
        /* 每條連線配置獨立參數，避免傳遞迴圈區域變數位址造成競態。
         * thread 建立成功後由 session free；建立失敗由這裡回收。 */
        int *arg = malloc(sizeof *arg);
        if (!arg) {
            close(client);
            continue;
        }
        *arg = client;
        pthread_t thread;
        int rc = pthread_create(&thread, NULL, session, arg);
        if (rc) {
            free(arg);
            close(client);
            log_event("[ERROR] pthread_create=%d", rc);
        }
        /* detached thread 結束時自動回收執行緒資源，不需要逐一 join。 */
        else if ((rc = pthread_detach(thread))) {
            log_event("[FATAL] pthread_detach=%d", rc);
            return 1;
        }
    }
}
