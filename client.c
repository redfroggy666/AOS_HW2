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
static int connect_server(const char *host, const char *port) {
    struct addrinfo hints = {.ai_family=AF_UNSPEC, .ai_socktype=SOCK_STREAM}, *result;
    int rc = getaddrinfo(host, port, &hints, &result);
    if (rc) { fprintf(stderr, "%s\n", gai_strerror(rc)); return -1; }
    int fd = -1;
    for (struct addrinfo *p = result; p; p = p->ai_next) {
        fd = socket(p->ai_family, p->ai_socktype, p->ai_protocol);
        if (fd >= 0 && !connect(fd, p->ai_addr, p->ai_addrlen)) break;
        if (fd >= 0) close(fd);
        fd = -1;
    }
    freeaddrinfo(result); return fd;
}
static int response(int fd, char *line) {
    if (recv_line(fd, line, LINE_LEN) != 1) { fprintf(stderr, "Connection closed or invalid response\n"); return -1; }
    puts(line); return 0;
}
int main(int argc, char **argv) {
    if (argc != 4 || parse_port(argv[2]) < 0 || !valid_filename(argv[3]) || strlen(argv[3]) >= 32) {
        fprintf(stderr, "Usage: %s HOST PORT USER\n", argv[0]); return 1;
    }
    signal(SIGPIPE, SIG_IGN);
    int fd = connect_server(argv[1], argv[2]);
    if (fd < 0) { perror("connect"); return 1; }
    char line[LINE_LEN], dir[128]; int status = 0;
    if (send_line(fd, "HELLO %s", argv[3]) || response(fd, line) || strncmp(line, "OK ", 3)) { close(fd); return 1; }
    snprintf(dir, sizeof dir, "client_files/%s", argv[3]);
    if ((mkdir("client_files", 0700) && errno != EEXIST) || (mkdir(dir, 0700) && errno != EEXIST)) { perror("mkdir"); close(fd); return 1; }
    int root = open(dir, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (root < 0) { perror("local directory"); close(fd); return 1; }
    puts("Commands: create FILE MODE, read FILE, write FILE o/a, changemode FILE MODE, ls, whoami, help, exit");
    for (;;) {
        printf("%s> ", argv[3]); fflush(stdout);
        if (!fgets(line, sizeof line, stdin)) break;
        size_t len = strlen(line);
        if (len && line[len-1] == '\n') line[len-1] = 0;
        else if (!feof(stdin)) { int c; while ((c = getchar()) != '\n' && c != EOF) {} puts("Input too long"); continue; }
        char command[LINE_LEN]; snprintf(command, sizeof command, "%s", line);
        char *args[6], *save; int n = 0;
        for (char *t = strtok_r(command, " \t", &save); t && n < 6; t = strtok_r(NULL, " \t", &save)) args[n++] = t;
        if (!n) continue;
        if (n > 1 && !valid_filename(args[1])) { puts("Invalid filename"); continue; }
        if (!strcmp(args[0], "write")) {
            if (n != 3 || (strcmp(args[2], "o") && strcmp(args[2], "a"))) { puts("Usage: write FILE o/a"); continue; }
            int in = openat(root, args[1], O_RDONLY | O_NOFOLLOW); struct stat st;
            FILE *f = NULL;
            if (in >= 0 && !fstat(in, &st) && S_ISREG(st.st_mode) && st.st_size >= 0 && (uint64_t)st.st_size <= MAX_TRANSFER) f = fdopen(in, "rb");
            if (!f) { if (in >= 0) close(in); puts("Cannot open local file (regular file, maximum 1 GiB)"); continue; }
            int rc = send_line(fd, "write %s %s %" PRIu64, args[1], args[2], (uint64_t)st.st_size) || response(fd, line);
            if (!rc && !strcmp(line, "READY")) rc = send_file(fd, f, (uint64_t)st.st_size, 0) || send_line(fd, "COMMIT") || response(fd, line);
            if (fclose(f)) rc = -1;
            if (rc) { status = 1; break; }
            continue;
        }
        if (send_line(fd, "%s", line) || response(fd, line)) { status = 1; break; }
        if (!strncmp(line, "DATA ", 5)) {
            uint64_t size;
            if (n != 2 || strcmp(args[0], "read") || parse_size(line + 5, &size)) { status = 1; break; }
            char temp[256]; snprintf(temp, sizeof temp, "%s/.download-XXXXXX", dir);
            int out = mkstemp(temp); FILE *f = out < 0 ? NULL : fdopen(out, "wb");
            if (!f) { if (out >= 0) close(out); unlink(temp); status = 1; break; }
            int rc = receive_file(fd, f, size, 0);
            if (fclose(f)) rc = -1;
            if (!rc && renameat(root, strrchr(temp, '/') + 1, root, args[1])) rc = -1;
            unlink(temp);
            if (rc || send_line(fd, "ACK") || response(fd, line)) { status = 1; break; }
            printf("Saved %s/%s (%" PRIu64 " bytes)\n", dir, args[1], size);
        } else if (!strncmp(line, "LIST ", 5)) {
            uint64_t count;
            if (parse_size(line + 5, &count) || count > MAX_FILES) { status = 1; break; }
            puts("Filename Owner Group Mode Bytes Created(epoch) Modified(epoch)");
            for (uint64_t i = 0; i < count; ++i) if (response(fd, line)) { status = 1; break; }
            if (status) break;
        }
        if (!strcmp(args[0], "exit") && n == 1) break;
    }
    close(root); close(fd); return status;
}
