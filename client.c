/* 啟動 client
  → 連接 server
  → 傳送 HELLO 使用者名稱
  → 建立 client_files/使用者名稱/
  → 等待輸入指令
       create / changemode / ls → 傳送指令並顯示回覆
       write → 讀本地檔案、等 READY、上傳、送 COMMIT
       read  → 收 DATA、下載到暫存檔、改成正式檔名、送 ACK
  → exit 或斷線時關閉檔案與 socket */
#include "common.h"
#include <sys/socket.h>
#include <sys/stat.h>
#include <netdb.h>
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <inttypes.h>

/* 解析主機名稱或 IP，逐一嘗試候選位址；失敗的 socket 立即關閉。
 * 回傳已連線 fd，全部失敗時回傳 -1；addrinfo 不論結果都要釋放。 */
static int connect_server(const char *host, const char *port) {
    struct addrinfo hints = {.ai_family = AF_UNSPEC, .ai_socktype = SOCK_STREAM}, *result;

    /* 將主機名稱或 IP、port 解析成可嘗試連線的位址清單。 */
    int rc = getaddrinfo(host, port, &hints, &result);
    if (rc) {
        fprintf(stderr, "%s\n", gai_strerror(rc));
        return -1;
    }
    int fd = -1;
    for (struct addrinfo *p = result; p; p = p->ai_next) {
        fd = socket(p->ai_family, p->ai_socktype, p->ai_protocol);

        /* connect 成功就保留這個 socket；失敗則關閉並嘗試下一個位址。 */
        if (fd >= 0 && !connect(fd, p->ai_addr, p->ai_addrlen))
            break;

        if (fd >= 0)
            close(fd);
        fd = -1;
    }
    freeaddrinfo(result);
    return fd;
}

/* 接收並顯示一行回覆。回傳 0 表示收訊成功，不代表內容一定是 OK；
 * 業務上的 ERR 仍可保留連線，由呼叫端依協定處理。 */
static int response(int fd, char *line) {
    if (recv_line(fd, line, LINE_LEN) != 1) {
        fprintf(stderr, "Connection closed or invalid response\n");
        return -1;
    }
    puts(line);
    return 0;
}

/* 驗證參數、HELLO 登入、建立使用者目錄，然後重複讀取 CLI 指令。 */
int main(int argc, char **argv) {
    if (argc != 4 || parse_port(argv[2]) < 0 || !valid_filename(argv[3]) || strlen(argv[3]) >= 32) {
        fprintf(stderr, "Usage: %s HOST PORT USER\n", argv[0]);
        return 1;
    }
    signal(SIGPIPE, SIG_IGN);
    int fd = connect_server(argv[1], argv[2]);
    if (fd < 0) {
        perror("connect");
        return 1;
    }
    char line[LINE_LEN], dir[128];
    int status = 0;

    /* 先用 HELLO 告訴 Server 本次連線代表哪位使用者。 */
    if (send_line(fd, "HELLO %s", argv[3]) || response(fd, line) || strncmp(line, "OK ", 3)) {
        close(fd);
        return 1;
    }
    /* 登入成功後才建立目錄；不同帳號下載同名檔不會彼此覆蓋。 */
    snprintf(dir, sizeof dir, "client_files/%s", argv[3]);

    // 為每位使用者建立本地目錄
    if ((mkdir("client_files", 0700) && errno != EEXIST) || (mkdir(dir, 0700) && errno != EEXIST)) {
        perror("mkdir");
        close(fd);
        return 1;
    }

    int root = open(dir, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (root < 0) {
        perror("local directory");
        close(fd);
        return 1;
    }
    puts(
        "Commands: create FILE MODE, read FILE, write FILE o/a, changemode FILE MODE, ls, whoami, help, exit");
    for (;;) {
        printf("%s> ", argv[3]);
        fflush(stdout);

        if (!fgets(line, sizeof line, stdin))
            break;
        size_t len = strlen(line);

        if (len && line[len - 1] == '\n')
            line[len - 1] = 0;

        /* 過長輸入先清掉該行剩餘內容，避免殘留片段變成下一條命令。 */
        else if (!feof(stdin)) {
            int c;
            while ((c = getchar()) != '\n' && c != EOF) {
            }
            puts("Input too long");
            continue;
        }

        /* 在副本上分詞，保留 line 原始文字供一般指令直接送往 Server。 */
        char command[LINE_LEN];
        snprintf(command, sizeof command, "%s", line);
        char *args[6], *save;
        int n = 0;
        for (char *t = strtok_r(command, " \t", &save); t && n < 6;
             t = strtok_r(NULL, " \t", &save))
            args[n++] = t;
        if (!n)
            continue;
        if (n > 1 && !valid_filename(args[1])) {
            puts("Invalid filename");
            continue;
        }
        /* CLI 只有 FILE 和 o/a；Client 自行讀取本地大小加入 wire command。
         * 只允許一般檔案，不追隨最後一段符號連結。 */
        if (!strcmp(args[0], "write")) {
            if (n != 3 || (strcmp(args[2], "o") && strcmp(args[2], "a"))) {
                puts("Usage: write FILE o/a");
                continue;
            }
            int in = openat(root, args[1], O_RDONLY | O_NOFOLLOW);
            struct stat st;
            FILE *f = NULL;
            if (in >= 0 && !fstat(in, &st) && S_ISREG(st.st_mode) && st.st_size >= 0 &&
                (uint64_t)st.st_size <= MAX_TRANSFER)
                f = fdopen(in, "rb");
            if (!f) {
                if (in >= 0)
                    close(in);
                puts("Cannot open local file (regular file, maximum 1 GiB)");
                continue;
            }

            // CLI 輸入 write FILE o/a；網路協定額外帶上檔案大小
            int rc =
                send_line(fd, "write %s %s %" PRIu64, args[1], args[2], (uint64_t)st.st_size) ||
                response(fd, line);

            /* READY 是開始傳送的門檻；ERR 時不送 payload，也不送 COMMIT。 */
            if (!rc && !strcmp(line, "READY"))
                rc = send_file(fd, f, (uint64_t)st.st_size, 0) || send_line(fd, "COMMIT") ||
                     response(fd, line);
            if (fclose(f))
                rc = -1;
            if (rc) {
                status = 1;
                break;
            }
            continue;
        }
        if (send_line(fd, "%s", line) || response(fd, line)) {
            status = 1;
            break;
        }

        /* 依 DATA 宣告精確接收 bytes；先寫唯一暫存檔，成功後才替換正式檔。 */
        if (!strncmp(line, "DATA ", 5)) {
            uint64_t size;
            if (n != 2 || strcmp(args[0], "read") || parse_size(line + 5, &size)) {
                status = 1;
                break;
            }

            // 先建立暫存檔，避免傳輸中斷時毀掉原有的本地檔案
            char temp[256];
            snprintf(temp, sizeof temp, "%s/.download-XXXXXX", dir);
            int out = mkstemp(temp);
            FILE *f = out < 0 ? NULL : fdopen(out, "wb");
            if (!f) {
                if (out >= 0)
                    close(out);
                unlink(temp);
                status = 1;
                break;
            }

            int rc = receive_file(fd, f, size, 0);
            if (fclose(f))
                rc = -1;
            if (!rc && renameat(root, strrchr(temp, '/') + 1, root, args[1]))
                rc = -1;
            unlink(temp);

            /* 完成本地 close/rename 才送 ACK，讓 Server 的 Read lock 涵蓋下載。
             * 接收失敗則斷線，避免半份下載覆蓋原本的本地檔案。 */
            if (rc || send_line(fd, "ACK") || response(fd, line)) {
                status = 1;
                break;
            }
            printf("Saved %s/%s (%" PRIu64 " bytes)\n", dir, args[1], size);

        } else if (!strncmp(line, "LIST ", 5)) {
            /* LIST N 後正好 N 行 metadata；依數量接收，不依空白行猜測結束。 */
            uint64_t count;
            if (parse_size(line + 5, &count) || count > MAX_FILES) {
                status = 1;
                break;
            }
            puts("Filename Owner Group Mode Bytes Created(epoch) Modified(epoch)");
            for (uint64_t i = 0; i < count; ++i)
                if (response(fd, line)) {
                    status = 1;
                    break;
                }
            if (status)
                break;
        }
        if (!strcmp(args[0], "exit") && n == 1)
            break;
    }
    /* stdin EOF、exit 或錯誤皆共用最後的資源回收路徑。 */
    close(root);
    close(fd);
    return status;
}
