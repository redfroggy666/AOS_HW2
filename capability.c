#include "capability.h"
#include <string.h>
CapabilityList users[USER_COUNT] = {
    {.username="Ken", .group="AOS-students"}, {.username="Barbie", .group="AOS-students"},
    {.username="Alice", .group="AOS-students"}, {.username="Bob", .group="CSE-students"},
    {.username="David", .group="CSE-students"}, {.username="Carol", .group="CSE-students"}
};
int user_index(const char *name) {
    for (int i = 0; i < USER_COUNT; ++i) if (!strcmp(users[i].username, name)) return i;
    return -1;
}
int capability_check(int u, const char *name, int writing) {
    for (size_t j = 0; j < users[u].count; ++j)
        if (!strcmp(users[u].entries[j].filename, name))
            return writing ? users[u].entries[j].can_write : users[u].entries[j].can_read;
    return 0;
}
void capability_update(const char *name, int owner, const char *mode) {
    for (int u = 0; u < USER_COUNT; ++u) {
        CapabilityList *list = &users[u]; size_t j;
        for (j = 0; j < list->count; ++j) if (!strcmp(list->entries[j].filename, name)) break;
        int offset = u == owner ? 0 : (!strcmp(list->group, users[owner].group) ? 2 : 4);
        int r = mode[offset] == 'r', w = mode[offset + 1] == 'w';
        if (!r && !w) {
            if (j < list->count) list->entries[j] = list->entries[--list->count];
        } else {
            if (j == list->count) ++list->count;
            snprintf(list->entries[j].filename, NAME_LEN, "%s", name);
            list->entries[j].can_read = r; list->entries[j].can_write = w;
        }
    }
}
void capability_snapshot(const char *context) {
    /* One complete line per user avoids interleaved fragments in threaded logs. */
    for (int u = 0; u < USER_COUNT; ++u) {
        char line[MAX_FILES * (NAME_LEN + 8) + 128];
        size_t used = (size_t)snprintf(line, sizeof line, "[CAPABILITY][%s] %s:", context, users[u].username);
        if (!users[u].count) snprintf(line + used, sizeof line - used, " Empty");
        for (size_t j = 0; j < users[u].count; ++j) {
            Capability *c = &users[u].entries[j];
            used += (size_t)snprintf(line + used, sizeof line - used, " %s:%c%c", c->filename,
                                     c->can_read ? 'r' : '-', c->can_write ? 'w' : '-');
        }
        log_event("%s", line);
    }
}
