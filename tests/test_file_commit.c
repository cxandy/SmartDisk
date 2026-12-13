#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "host_files.h"

static unsigned rename_calls, fail_renames;
static bool fail_sync, fail_close, fail_backup_delete;
static int checked_sync(int fd) {
    if (fail_sync) { errno = EIO; return -1; }
    return fsync(fd);
}
static int checked_close(int fd) {
    int result = close(fd);
    if (fail_close) { errno = EIO; return -1; }
    return result;
}
static int checked_rename(const char *from, const char *to) {
    if (fail_renames & (1u << ++rename_calls)) { errno = EIO; return -1; }
    return rename(from, to);
}
static int checked_unlink(const char *path) {
    if (fail_backup_delete && strcmp(path, "old.bak") == 0) { errno = EIO; return -1; }
    return unlink(path);
}
#define fsync checked_sync
#define close checked_close
#define rename checked_rename
#define unlink checked_unlink
#include "../main/file_commit.h"
#undef fsync
#undef close
#undef rename
#undef unlink

static int prepare(bool existed) {
    unlink("file"); unlink("upload.part"); unlink("old.bak");
    rename_calls = fail_renames = 0;
    fail_sync = fail_close = fail_backup_delete = false;
    if (existed) {
        int fd = open("file", O_CREAT | O_EXCL | O_WRONLY, 0600);
        assert(fd >= 0 && write(fd, "OLD", 3) == 3 && close(fd) == 0);
    }
    int fd = open("upload.part", O_CREAT | O_EXCL | O_WRONLY, 0600);
    assert(fd >= 0 && write(fd, "NEW", 3) == 3);
    return fd;
}
static void content(const char *name, const char *expected) {
    int fd = open(name, O_RDONLY);
    if (!expected) { assert(fd < 0 && errno == ENOENT); return; }
    char text[8] = {0};
    assert(fd >= 0 && read(fd, text, sizeof(text)) == 3 && close(fd) == 0);
    assert(strcmp(text, expected) == 0);
}
static file_commit_result_t finish(int fd, bool existed, bool complete, bool failed) {
    return file_commit_upload(fd, "upload.part", "file", "old.bak", existed, complete, failed);
}
int main(void) {
    #ifdef _WIN32
    char directory[64]; snprintf(directory,sizeof(directory),"reader-files-%d",_getpid());
    assert(_mkdir(directory)==0 && chdir(directory)==0);
#else
    char directory[] = "/tmp/reader-files-XXXXXX";
    assert(mkdtemp(directory) && chdir(directory) == 0);
#endif
    int fd = prepare(false);
    assert(finish(fd, false, true, false).success); content("file", "NEW");
    fd = prepare(false);
    assert(!finish(fd, false, false, false).success); content("file", NULL); content("upload.part", NULL);
    fd = prepare(true);
    assert(!finish(fd, true, false, false).success); content("file", "OLD"); content("upload.part", NULL);
    fd = prepare(true);
    assert(!finish(fd, true, true, true).success); content("file", "OLD");
    fd = prepare(true); fail_sync = true;
    file_commit_result_t r = finish(fd, true, true, false);
    assert(!r.success && r.physical_error); content("file", "OLD");
    fd = prepare(true); fail_close = true;
    r = finish(fd, true, true, false);
    assert(!r.success && r.physical_error); content("file", "OLD");
    fd = prepare(true); fail_renames = 1u << 1;
    assert(!finish(fd, true, true, false).success); content("file", "OLD");
    fd = prepare(true); fail_renames = 1u << 2;
    assert(!finish(fd, true, true, false).success); content("file", "OLD"); content("old.bak", NULL);
    fd = prepare(true); fail_renames = (1u << 2) | (1u << 3);
    r = finish(fd, true, true, false);
    assert(!r.success && r.backup_retained && r.physical_error);
    content("file", NULL); content("old.bak", "OLD"); content("upload.part", NULL);
    fd = prepare(true); fail_backup_delete = true;
    r = finish(fd, true, true, false);
    assert(r.success && r.backup_retained && r.physical_error);
    content("file", "NEW"); content("old.bak", "OLD");
    fd = prepare(true);
    assert(finish(fd, true, true, false).success);
    content("file", "NEW"); content("old.bak", NULL); content("upload.part", NULL);
    unlink("file"); assert(chdir("..") == 0 && rmdir(directory) == 0);
    puts("Upload commit: 11 real-filesystem cases including interruption, sync/close failures and rollback: PASS");
    return 0;
}
