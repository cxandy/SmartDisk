#include <assert.h>
#include <errno.h>
#include <stdio.h>
typedef int DIR;
typedef int FRESULT;
#define FR_OK 0
#define ESP_LOGD(...) ((void)0)
typedef struct {int lock;} vfs_fat_ctx_t;
typedef struct {long offset; int ffdir; int filinfo;} vfs_fat_dir_t;
static int fail_rewind,fail_read;
static void _lock_acquire(int *lock){assert(!*lock);++*lock;}
static void _lock_release(int *lock){assert(*lock==1);--*lock;}
static int fresult_to_errno(int r){return r;}
static int f_rewinddir(int *p){(void)p;return fail_rewind;}
static int f_readdir(int *p,int *q){(void)p;(void)q;return fail_read;}
/* FUNCTION */
int main(void){
 vfs_fat_ctx_t ctx={0};vfs_fat_dir_t dir={1,0,0};fail_rewind=1;
 vfs_fat_seekdir(&ctx,(DIR*)&dir,0);assert(!ctx.lock);
 dir.offset=0;fail_rewind=0;fail_read=1;
 vfs_fat_seekdir(&ctx,(DIR*)&dir,1);assert(!ctx.lock);
 fail_read=0;vfs_fat_seekdir(&ctx,(DIR*)&dir,1);assert(!ctx.lock&&dir.offset==1);
 puts("FatFs seekdir fault paths release lock: PASS");return 0;
}
