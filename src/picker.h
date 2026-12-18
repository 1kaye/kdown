#ifndef KDOWN_PICKER_H
#define KDOWN_PICKER_H

#include "kdown.h"
#include <stdbool.h>
#include <stddef.h>
#include <sys/types.h>

typedef struct {
    int pipe_fd;
    pid_t pid;
    char buf[KDOWN_MAX_PATH + 128];
    size_t len;
} kdown_picker_t;

void picker_init(kdown_picker_t *pk);
bool picker_open_dir(kdown_picker_t *pk, const char *initial_dir);
/* Returns true if picker finished; sets out_dir (non-empty) when user chose a folder. */
bool picker_poll(kdown_picker_t *pk, char *out_dir, size_t out_cap);
void picker_cancel(kdown_picker_t *pk);

/* Pure URI/path decoder (testable without portal/fork) */
bool picker_decode_uri(const char *uri, char *out, size_t cap);

#endif /* KDOWN_PICKER_H */
