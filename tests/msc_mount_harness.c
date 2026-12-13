/* Surround the actual vendored mount/unmount functions with a fault-injectable FAT/VFS backend. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef int esp_err_t;
typedef uint8_t BYTE;
typedef struct { int unused; } FATFS;
typedef struct { const char *base_path, *fat_drive; int max_files; } esp_vfs_fat_conf_t;
enum { ESP_OK, ESP_FAIL, ESP_ERR_NOT_FOUND, ESP_ERR_NOT_SUPPORTED, ESP_ERR_TIMEOUT };
enum { TINYUSB_MSC_STORAGE_MOUNT_USB, TINYUSB_MSC_STORAGE_MOUNT_APP };
enum { TINYUSB_MSC_EVENT_MOUNT_START, TINYUSB_MSC_EVENT_MOUNT_FAILED,
       TINYUSB_MSC_EVENT_FORMAT_REQUIRED, TINYUSB_MSC_EVENT_MOUNT_COMPLETE,
       TINYUSB_MSC_EVENT_FORMAT_FAILED };
typedef struct { esp_err_t (*mount)(BYTE); esp_err_t (*unmount)(void); } medium_t;
typedef struct {
    int mount_point, mux_lock;
    medium_t *medium;
    struct { const char *base_path; int max_files; bool do_not_format; BYTE format_flags; } fat_fs;
} msc_storage_obj_t;
typedef msc_storage_obj_t *tinyusb_msc_storage_handle_t;
static int host_error, media_mount_error, media_unmount_error, register_error, fat_error, unregister_error;
static int mount_calls, unmount_calls, format_calls, register_calls, unregister_calls, mutex_depth;
static FATFS fake_fs;
#define portMAX_DELAY 0
#define ESP_IDF_VERSION_VAL(a,b,c) ((a)*10000+(b)*100+(c))
#define ESP_IDF_VERSION ESP_IDF_VERSION_VAL(5,5,5)
#define MSC_ENTER_CRITICAL() ((void)0)
#define MSC_EXIT_CRITICAL() ((void)0)
#define ESP_LOGE(...) ((void)0)
#define ESP_LOGW(...) ((void)0)
#define ESP_LOGD(...) ((void)0)
#define ESP_RETURN_ON_ERROR(expr,...) do { int code=(expr); if(code!=ESP_OK) return code; } while(0)
#define ESP_GOTO_ON_ERROR(expr,label,...) do { ret=(expr); if(ret!=ESP_OK) goto label; } while(0)
static void xSemaphoreTake(int unused, int wait) { (void)unused; (void)wait; ++mutex_depth; }
static void xSemaphoreGive(int unused) { (void)unused; --mutex_depth; assert(mutex_depth >= 0); }
static void tinyusb_event_cb(msc_storage_obj_t *s, int event) { (void)s; (void)event; }
static int tinyusb_msc_wait_host_idle(tinyusb_msc_storage_handle_t s, int ms) { (void)s; (void)ms; return host_error; }
static int ff_diskio_get_drive(BYTE *p) { *p=0; return ESP_OK; }
static int media_mount(BYTE p) { (void)p; ++mount_calls; return media_mount_error; }
static int media_unmount(void) { ++unmount_calls; return media_unmount_error; }
static int esp_vfs_fat_register_cfg(const esp_vfs_fat_conf_t *c, FATFS **f) {
    (void)c; ++register_calls; if(!register_error) *f=&fake_fs; return register_error;
}
static int esp_vfs_fat_unregister_path(const char *p) { (void)p; ++unregister_calls; return unregister_error; }
static int vfs_fat_mount(const char *drive, FATFS *fs, bool first) { (void)drive; (void)fs; (void)first; return fat_error; }
static int vfs_fat_format(BYTE flags) { (void)flags; ++format_calls; return ESP_OK; }

/* INSERT_ACTUAL_VENDOR_FUNCTIONS */

static msc_storage_obj_t fresh(void) {
    static medium_t medium = {media_mount, media_unmount};
    host_error=media_mount_error=media_unmount_error=register_error=fat_error=unregister_error=0;
    mount_calls=unmount_calls=format_calls=register_calls=unregister_calls=mutex_depth=0;
    msc_storage_obj_t s={0}; s.medium=&medium;
    s.fat_fs.base_path="/sdcard"; s.fat_fs.max_files=8; s.fat_fs.do_not_format=true;
    return s;
}
int main(void) {
    msc_storage_obj_t s=fresh(); host_error=ESP_ERR_TIMEOUT;
    assert(msc_storage_mount(&s)==ESP_ERR_TIMEOUT && mount_calls==0 && s.mount_point==0);
    s=fresh(); media_mount_error=ESP_FAIL;
    assert(msc_storage_mount(&s)==ESP_FAIL && register_calls==0 && s.mount_point==0 && mutex_depth==0);
    s=fresh(); register_error=ESP_FAIL;
    assert(msc_storage_mount(&s)==ESP_FAIL && unmount_calls==1 && s.mount_point==0 && mutex_depth==0);
    s=fresh(); fat_error=ESP_ERR_NOT_FOUND;
    assert(msc_storage_mount(&s)==ESP_ERR_NOT_SUPPORTED && format_calls==0 && unregister_calls==1 && s.mount_point==0 && mutex_depth==0);
    s=fresh(); fat_error=ESP_FAIL;
    assert(msc_storage_mount(&s)==ESP_FAIL && format_calls==0 && unmount_calls==1 && s.mount_point==0 && mutex_depth==0);
    s=fresh(); assert(msc_storage_mount(&s)==ESP_OK && s.mount_point==1 && mutex_depth==0);
    assert(msc_storage_mount(&s)==ESP_OK && mount_calls==1);
    assert(msc_storage_unmount(&s)==ESP_OK && s.mount_point==0 && unregister_calls==1 && mutex_depth==0);
    assert(msc_storage_unmount(&s)==ESP_OK && unmount_calls==1);
    s=fresh(); assert(msc_storage_mount(&s)==ESP_OK); media_unmount_error=ESP_FAIL;
    assert(msc_storage_unmount(&s)==ESP_FAIL && s.mount_point==1 && unregister_calls==0 && mutex_depth==0);
    s=fresh(); assert(msc_storage_mount(&s)==ESP_OK); unregister_error=ESP_FAIL;
    assert(msc_storage_unmount(&s)==ESP_FAIL && s.mount_point==1 && mutex_depth==0);
    puts("Actual MSC mount/unmount: drain refusal, FAT/mount errors, no formatting, ownership on success/failure: PASS");
    return 0;
}
