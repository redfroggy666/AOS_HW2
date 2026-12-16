/* 以使用者為中心的能力清單：建立／改權限時更新，讀寫時只查清單。
 * 所有可變 entries/count 都由呼叫端持有的 metadata Mutex 保護。 */
#include "capability.h"
#include <string.h>

/* 帳號與群組由 Server 固定維護；省略的 entries/count 由靜態初始化清零。 */
CapabilityList users[USER_COUNT] = {{.username = "Ken", .group = "AOS-students"},
                                    {.username = "Barbie", .group = "AOS-students"},
                                    {.username = "Alice", .group = "AOS-students"},
                                    {.username = "Bob", .group = "CSE-students"},
                                    {.username = "David", .group = "CSE-students"},
                                    {.username = "Carol", .group = "CSE-students"}};
/* 將登入名稱轉成陣列索引；未知帳號回傳 -1。名稱本身啟動後不變。 */
int user_index(const char *name) {
    for (int i = 0; i < USER_COUNT; ++i)
        if (!strcmp(users[i].username, name))
            return i;
    return -1;
}

/* writing 非零查 WRITE，否則查 READ；找不到 entry 即拒絕。
 * 此處不依 owner/group/mode 推算權限，確保授權真正來自使用者清單。 */
int capability_check(int u, const char *name, int writing) {
    for (size_t j = 0; j < users[u].count; ++j)
        if (!strcmp(users[u].entries[j].filename, name))
            return writing ? users[u].entries[j].can_write : users[u].entries[j].can_read;
    return 0;
}

/* 呼叫端已驗證六字元 mode 與 owner 索引。同步重建此檔對六人的能力；
 * 每人最多一筆同名 entry，容量由 Server 的 MAX_FILES 檔案表上限保證。 */
void capability_update(const char *name, int owner, const char *mode) {
    for (int u = 0; u < USER_COUNT; ++u) {
        CapabilityList *list = &users[u];
        size_t j;
        for (j = 0; j < list->count; ++j)
            if (!strcmp(list->entries[j].filename, name))
                break;
        /* Owner 優先，其次同群組，最後 Others；對應 mode 的三組 rw。 */
        int offset = u == owner ? 0 : (!strcmp(list->group, users[owner].group) ? 2 : 4);
        int r = mode[offset] == 'r', w = mode[offset + 1] == 'w';
        if (!r && !w) {
            /* 以最後一筆補上被移除的位置，無須保持 entries 排序。 */
            if (j < list->count)
                list->entries[j] = list->entries[--list->count];
        } else {
            /* 未找到時新增；已存在時直接更新，避免重複 entry。 */
            if (j == list->count)
                ++list->count;
            snprintf(list->entries[j].filename, NAME_LEN, "%s", name);
            list->entries[j].can_read = r;
            list->entries[j].can_write = w;
        }
    }
}

/* context 標示 CREATE、BEFORE、AFTER 或查詢階段；只輸出、不改變能力。
 * 持有 metadata Mutex 可確保六人的內容來自同一個權限狀態。 */
void capability_snapshot(const char *context) {
    /* One complete line per user avoids interleaved fragments in threaded logs. */
    for (int u = 0; u < USER_COUNT; ++u) {
        char line[MAX_FILES * (NAME_LEN + 8) + 128];
        size_t used =
            (size_t)snprintf(line, sizeof line, "[CAPABILITY][%s] %s:", context, users[u].username);
        if (!users[u].count)
            snprintf(line + used, sizeof line - used, " Empty");
        for (size_t j = 0; j < users[u].count; ++j) {
            Capability *c = &users[u].entries[j];
            used += (size_t)snprintf(line + used,
                                     sizeof line - used,
                                     " %s:%c%c",
                                     c->filename,
                                     c->can_read ? 'r' : '-',
                                     c->can_write ? 'w' : '-');
        }
        log_event("%s", line);
    }
}
