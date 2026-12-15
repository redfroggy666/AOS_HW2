#ifndef CAPABILITY_H
#define CAPABILITY_H
#include "common.h"
typedef struct { char filename[NAME_LEN]; int can_read, can_write; } Capability;
typedef struct { const char *username, *group; Capability entries[MAX_FILES]; size_t count; } CapabilityList;
extern CapabilityList users[USER_COUNT];
/* Caller holds the server metadata mutex for all capability access. */
int user_index(const char *name);
int capability_check(int user, const char *filename, int writing);
void capability_update(const char *filename, int owner, const char *mode);
void capability_snapshot(const char *context);
#endif
