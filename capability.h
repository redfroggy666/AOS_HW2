/* Server 端能力清單介面；Client 不直接持有或修改這些權限資料。 */
#ifndef CAPABILITY_H
#define CAPABILITY_H

#include "common.h"

/* 一筆能力代表「此使用者對此檔案」的讀／寫授權。 */
typedef struct {
    char filename[NAME_LEN];
    int can_read, can_write;
} Capability;
/* count 以前為有效 entries；沒有任何能力的檔案不保留空 entry。 */
typedef struct {
    const char *username, *group;
    Capability entries[MAX_FILES];
    size_t count;
} CapabilityList;
extern CapabilityList users[USER_COUNT];
/* Caller holds the server metadata mutex for all capability access. */
/* 找不到使用者回傳 -1；其餘函式要求有效使用者索引。 */
int user_index(const char *name);
/* writing=0 查讀，非零查寫；回傳 1 允許、0 拒絕。 */
int capability_check(int user, const char *filename, int writing);
/* 根據已驗證的 mode 更新所有使用者對此檔的能力。 */
void capability_update(const char *filename, int owner, const char *mode);
/* 印出六人的狀態快照；不改動 entries。 */
void capability_snapshot(const char *context);

#endif
