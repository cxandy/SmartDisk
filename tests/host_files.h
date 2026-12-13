#pragma once
#ifdef _WIN32
#include <io.h>
#include <direct.h>
#include <process.h>
static inline int fsync(int fd) { return _commit(fd); }
#define write _write
#define read _read
#define chdir _chdir
#define rmdir _rmdir
#else
#include <unistd.h>
#endif
