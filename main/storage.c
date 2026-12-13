/* Final-board SDMMC and USB owner arbitration. All media transitions run here. */
#include "reader.h"
#include "board.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/event_groups.h"
#include "driver/sdmmc_host.h"
#include "sdmmc_cmd.h"
#include "ff.h"
#include "diskio_sdmmc.h"
#include "esp_vfs_fat.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_system.h"
#include "tinyusb.h"
#include "tinyusb_default_config.h"
#include "tinyusb_msc.h"
#include "usb_net.h"
#if CONFIG_TINYUSB_CDC_ENABLED
#include "tinyusb_cdc_acm.h"
#endif

static const char *TAG = "storage";
typedef enum { CMD_SCAN, CMD_WIFI, CMD_USB, CMD_EJECT, CMD_RESTART, CMD_CAPACITY } command_id_t;
typedef struct { command_id_t id; bool adapter; } command_t;
enum { EV_EJECT = BIT0, EV_IO_ERROR = BIT1 };
static SemaphoreHandle_t s_lock;
static SemaphoreHandle_t s_transition;
static QueueHandle_t s_commands;
static EventGroupHandle_t s_events;
static storage_status_t s_status;
static tinyusb_msc_storage_handle_t s_medium;
static sdmmc_card_t *s_card;
static bool s_host_initialized, s_accept_files, s_host_exposed, s_ejected, s_ever_configured;
static bool s_host_gate_intent;
static bool s_adapter_override;
static command_id_t s_after_eject = CMD_WIFI;
static char s_serial[18];

static void lock(void) { xSemaphoreTake(s_lock, portMAX_DELAY); }
static void unlock(void) { xSemaphoreGive(s_lock); }
static void card_message(const char *message)
{
    lock(); snprintf(s_status.card_state, sizeof(s_status.card_state), "%s", message); unlock();
}
static void report_error(const char *operation, esp_err_t err)
{
    char text[80]; snprintf(text, sizeof(text), "%s: %s", operation, esp_err_to_name(err));
    card_message(text); ESP_LOGE(TAG, "%s", text);
}
static void set_mode(reader_mode_t mode)
{
    lock(); s_status.mode = mode; s_status.busy = mode == READER_SWITCHING;
    s_status.awaiting_eject = mode == READER_WAIT_EJECT; unlock();
    app_on_storage_mode(mode);
}
void storage_get_status(storage_status_t *out)
{
    if (!out) return;
    if (!s_lock) { memset(out, 0, sizeof(*out)); return; }
    lock(); *out = s_status; unlock();
}

/* Callbacks only update metadata/notify. No FAT operations or networking here. */
static void msc_event(tinyusb_msc_storage_handle_t handle, tinyusb_msc_event_t *event, void *arg)
{
    (void)handle; (void)arg;
    if (event->id == TINYUSB_MSC_EVENT_EJECT_REQUEST) {
        /* Publish the completed eject before waking the worker, including during drain. */
        lock(); s_host_exposed = false; s_ejected = true; s_host_gate_intent = false; unlock();
        xEventGroupSetBits(s_events, EV_EJECT);
    }
    if (event->id == TINYUSB_MSC_EVENT_IO_ERROR) xEventGroupSetBits(s_events, EV_IO_ERROR);
}
static void usb_event(tinyusb_event_t *event, void *arg)
{
    (void)arg;
    lock();
    switch (event->id) {
    case TINYUSB_EVENT_ATTACHED:
        s_ever_configured = true;
        s_status.usb_configured = true; s_status.usb_suspended = false;
        /* Exposure depends on the raw-block gate, including during a transition. */
        if (s_status.card_present && s_host_gate_intent) s_host_exposed = true;
        break;
    case TINYUSB_EVENT_DETACHED:
        s_status.usb_configured = false; s_status.usb_suspended = false;
        /* Detach/reset is NOT evidence that the host flushed its filesystem. */
        break;
    case TINYUSB_EVENT_SUSPENDED: s_status.usb_suspended = true; break;
    case TINYUSB_EVENT_RESUMED: s_status.usb_suspended = false; break;
    default: break;
    }
    bool configured = s_status.usb_configured, suspended = s_status.usb_suspended;
    unlock(); app_on_usb_state(configured, suspended);
}
#if CONFIG_TINYUSB_CDC_ENABLED
static void cdc_rx(int port, cdcacm_event_t *event)
{
    (void)event;
    uint8_t data[128]; size_t count = 0;
    /* Bound callback work; the receiver owns a bounded diagnostic command queue. */
    for (unsigned i = 0; i < 4; ++i) {
        if (tinyusb_cdcacm_read(port, data, sizeof(data), &count) != ESP_OK || !count) break;
        diagnostics_console_receive(data, count);
    }
}
#endif

size_t usb_console_write(const char *data, size_t len)
{
#if CONFIG_TINYUSB_CDC_ENABLED
    if (!data || !len || !tinyusb_cdcacm_initialized(TINYUSB_CDC_ACM_0) ||
        !tud_cdc_n_connected(0) || tud_suspended()) return 0;
    size_t written = tinyusb_cdcacm_write_queue(TINYUSB_CDC_ACM_0, (const uint8_t *)data, len);
    (void)tinyusb_cdcacm_write_flush(TINYUSB_CDC_ACM_0, 0);
    return written;
#else
    (void)data; (void)len;
    return 0;
#endif
}

#if CONFIG_TINYUSB_CDC_ENABLED
#error "Smart Disk NCM+MSC descriptor expects CDC disabled"
#endif
#if !CONFIG_TINYUSB_MSC_ENABLED || !CONFIG_TINYUSB_NET_MODE_NCM
#error "Smart Disk USB descriptor expects MSC and NCM enabled"
#endif

static const tusb_desc_device_t s_device = {
    .bLength = sizeof(tusb_desc_device_t), .bDescriptorType = TUSB_DESC_DEVICE,
    .bcdUSB = 0x0200, .bDeviceClass = TUSB_CLASS_MISC,
    .bDeviceSubClass = MISC_SUBCLASS_COMMON, .bDeviceProtocol = MISC_PROTOCOL_IAD,
    .bMaxPacketSize0 = 64, .idVendor = 0x303A, .idProduct = 0x4010,
    .bcdDevice = 0x0100, .iManufacturer = 1, .iProduct = 2,
    .iSerialNumber = 3, .bNumConfigurations = 1,
};
/* MSC interface 0, NCM control interface 1, NCM data interface 2.
 * Endpoints: MSC 0x01/0x81, NCM notification 0x82, NCM data 0x03/0x83. */
static const uint8_t s_usb_config[] = {
    TUD_CONFIG_DESCRIPTOR(1, 3, 0,
        TUD_CONFIG_DESC_LEN + TUD_MSC_DESC_LEN + TUD_CDC_NCM_DESC_LEN, 0, 500),
    TUD_MSC_DESCRIPTOR(0, 4, 0x01, 0x81, 64),
    TUD_CDC_NCM_DESCRIPTOR(1, 5, 6, 0x82, 64, 0x03, 0x83, 64, CFG_TUD_NET_MTU),
};
/* String 6 is the NCM MAC address. Seed it before tinyusb_driver_install()
 * so the host never enumerates an empty MAC string; tinyusb_net_init()
 * overwrites it with the same value later. */
static char s_mac_string[18];
static const char *s_strings[] = { (const char[]){0x09, 0x04},
    "SmartDisk", "SmartDisk Wireless Drive", s_serial, "SmartDisk Storage",
    "USB Network", s_mac_string };

static esp_err_t close_host(void)
{
    if (!s_medium) return ESP_OK;
    esp_err_t err = tinyusb_msc_set_host_access(s_medium, false);
    if (err == ESP_OK) {
        lock(); s_host_gate_intent = false; unlock();
        err = tinyusb_msc_wait_host_idle(s_medium, 5000);
    }
    return err;
}
static esp_err_t open_host(void)
{
    if (!s_medium) return ESP_OK;
    /* Publish intent before opening. An ATTACHED callback cannot miss exposure. */
    lock(); s_host_gate_intent = true; s_ejected = false;
    if (s_status.usb_configured) s_host_exposed = true;
    unlock();
    esp_err_t err = tinyusb_msc_set_host_access(s_medium, true);
    if (err != ESP_OK) { lock(); s_host_gate_intent = false; unlock(); }
    return err;
}
static esp_err_t drain_files(uint32_t timeout_ms)
{
    lock(); s_accept_files = false; unlock();
    // Eject/rescan/restart may drain without changing the public mode first.
    // Stop the long-lived SMB lease before waiting for ordinary HTTP leases.
    esp_err_t smb_err=reader_smb_stop();
    if(smb_err!=ESP_OK)return smb_err;
    TickType_t start = xTaskGetTickCount();
    do {
        lock(); unsigned count = s_status.file_leases; unlock();
        if (!count) return ESP_OK;
        vTaskDelay(pdMS_TO_TICKS(20));
    } while (xTaskGetTickCount() - start < pdMS_TO_TICKS(timeout_ms));
    return ESP_ERR_TIMEOUT; /* Caller must not unmount while a lease exists. */
}
static esp_err_t unmount_app(void)
{
    if (!s_medium) return ESP_OK;
    esp_err_t err = tinyusb_msc_set_storage_mount_point(s_medium, TINYUSB_MSC_STORAGE_MOUNT_USB);
    if (err == ESP_OK) { lock(); s_status.fs_mounted = false; s_status.free_bytes = 0; unlock(); }
    return err;
}
static void identify_filesystem(void)
{
    uint8_t *sector = heap_caps_malloc(512, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (!sector) return;
    const char *name = "unknown";
    if (sdmmc_read_sectors(s_card, sector, 0, 1) == ESP_OK) {
        uint32_t lba = (uint32_t)sector[454] | ((uint32_t)sector[455] << 8) |
                       ((uint32_t)sector[456] << 16) | ((uint32_t)sector[457] << 24);
        if (memcmp(sector + 3, "EXFAT   ", 8) && memcmp(sector + 82, "FAT32   ", 8) &&
            sector[510] == 0x55 && sector[511] == 0xAA && lba && lba < s_card->csd.capacity) {
            if (sdmmc_read_sectors(s_card, sector, lba, 1) != ESP_OK) memset(sector, 0, 512);
        }
        if (!memcmp(sector + 3, "EXFAT   ", 8)) name = "exFAT";
        else if (!memcmp(sector + 82, "FAT32   ", 8)) name = "FAT32";
    }
    lock(); snprintf(s_status.filesystem, sizeof(s_status.filesystem), "%s", name); unlock();
    free(sector);
}
static esp_err_t probe_card(void)
{
    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.max_freq_khz = 20000;
    sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
    slot.width = 4; slot.clk = PIN_SD_CLK; slot.cmd = PIN_SD_CMD;
    slot.d0 = PIN_SD_D0; slot.d1 = PIN_SD_D1; slot.d2 = PIN_SD_D2; slot.d3 = PIN_SD_D3;
    slot.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;
    esp_err_t err = sdmmc_host_init();
    if (err != ESP_OK) return err;
    s_host_initialized = true;
    if ((err = sdmmc_host_init_slot(host.slot, &slot)) != ESP_OK) goto fail;
    s_card = calloc(1, sizeof(*s_card));
    if (!s_card) { err = ESP_ERR_NO_MEM; goto fail; }
    if ((err = sdmmc_card_init(&host, s_card)) != ESP_OK) goto fail;
    tinyusb_msc_storage_config_t config = {
        .medium.card = s_card, .mount_point = TINYUSB_MSC_STORAGE_MOUNT_USB,
        .fat_fs = { .base_path = READER_MOUNT, .config = { .max_files = 8,
            .format_if_mount_failed = false }, .do_not_format = true },
    };
    if ((err = tinyusb_msc_new_storage_sdmmc(&config, &s_medium)) != ESP_OK) goto fail;
    identify_filesystem();
    lock(); s_status.card_present = true;
    s_status.capacity_bytes = (uint64_t)s_card->csd.capacity * s_card->csd.sector_size;
    s_ejected = false; unlock();
    card_message("Card ready; SDMMC 4-bit 20 MHz");
    return ESP_OK;
fail:
    free(s_card); s_card = NULL;
    if (s_host_initialized) { (void)sdmmc_host_deinit(); s_host_initialized = false; }
    return err;
}
static esp_err_t remove_medium(void)
{
    esp_err_t err = close_host();
    if (err != ESP_OK) return err;
    if ((err = drain_files(15000)) != ESP_OK) return err;
    if (s_medium) {
        if ((err = tinyusb_msc_delete_storage(s_medium)) != ESP_OK) return err;
        s_medium = NULL;
    }
    if (s_host_initialized) {
        err = sdmmc_host_deinit();
        if (err != ESP_OK) return err;
        s_host_initialized = false;
    }
    free(s_card); s_card = NULL;
    lock(); s_status.card_present = false; s_status.fs_mounted = false;
    s_status.capacity_bytes = s_status.free_bytes = 0;
    s_status.filesystem[0] = 0; s_host_exposed = false; unlock();
    return ESP_OK;
}

static void capacity_now(void)
{
    if (storage_acquire() != ESP_OK) return;
    uint64_t total = 0, free_bytes = 0;
    esp_err_t err = esp_vfs_fat_info(READER_MOUNT, &total, &free_bytes);
    if (err == ESP_OK) { lock(); s_status.free_bytes = free_bytes; unlock(); }
    storage_release(err != ESP_OK);
}
static void wifi_now(void)
{
    set_mode(READER_SWITCHING);
    esp_err_t err = close_host();
    if (err != ESP_OK) { report_error("USB drain", err); set_mode(READER_USB); return; }
    lock(); s_host_exposed = false; s_ejected = true; s_accept_files = false; unlock();
    if (s_medium) {
        err = tinyusb_msc_set_storage_mount_point(s_medium, TINYUSB_MSC_STORAGE_MOUNT_APP);
        if (err == ESP_OK) {
            BYTE drive = ff_diskio_get_pdrv_card(s_card); FATFS *fat = NULL; DWORD clusters;
            char path[6]; snprintf(path, sizeof(path), "%u:", (unsigned)drive);
            if (drive == 0xFF || f_getfree(path, &clusters, &fat) != FR_OK || !fat ||
                (fat->fs_type != FS_FAT32 && fat->fs_type != FS_EXFAT)) {
                err = ESP_ERR_NOT_SUPPORTED;
                (void)unmount_app();
            }
        }
        lock(); s_status.fs_mounted = err == ESP_OK; s_accept_files = err == ESP_OK; unlock();
        if (err != ESP_OK) report_error("FAT32/exFAT mount (USB can access other formats)", err);
        else { identify_filesystem();card_message("Card mounted for WiFi / SMB"); }
    } else card_message("No card; insert card then rescan");
    set_mode(READER_WIFI); /* Settings/OTA/logs remain available without a supported card. */
    capacity_now();
}
static void usb_now(void)
{
    set_mode(READER_SWITCHING);
    esp_err_t err = drain_files(15000);
    if (err != ESP_OK) {
        report_error("Close files before USB", err);
        lock(); s_accept_files = s_status.fs_mounted && !s_status.ota_active; unlock();
        set_mode(READER_WIFI); return;
    }
    err = unmount_app();
    if (err == ESP_OK) err = open_host();
    if (err != ESP_OK) { report_error("USB handoff", err); set_mode(READER_WIFI); return; }
    lock(); s_ejected = false;
    s_host_exposed = s_host_exposed || (s_medium && s_status.usb_configured); unlock();
    card_message(s_medium ? "Card owned by USB host" : "USB ready; no card");
    set_mode(READER_USB);
}
static void request_leave_usb(command_id_t after, bool adapter)
{
    lock(); bool exposed = s_host_exposed && !s_ejected;
    bool valid_adapter = adapter && !s_status.usb_configured && !s_ever_configured;
    bool powered = (s_status.usb_configured && !s_status.usb_suspended) || valid_adapter;
    s_after_eject = after; s_adapter_override = valid_adapter; unlock();
    if (after == CMD_WIFI && !powered) { card_message("USB not configured; confirm adapter power to use WiFi"); return; }
    if (exposed) { card_message("Eject TF disk on computer first"); set_mode(READER_WAIT_EJECT); return; }
    /* Stop admission, drain, then recheck: enumeration may race the first snapshot. */
    esp_err_t closed = close_host();
    if (closed != ESP_OK) { report_error("USB drain", closed); return; }
    lock(); exposed = s_host_exposed && !s_ejected;
    valid_adapter = adapter && !s_status.usb_configured && !s_ever_configured;
    powered = (s_status.usb_configured && !s_status.usb_suspended) || valid_adapter;
    s_adapter_override = valid_adapter; unlock();
    if (exposed) {
        esp_err_t reopened = open_host();
        if (reopened != ESP_OK) report_error("USB fault; power cycle required", reopened);
        else card_message("Eject TF disk on computer first");
        set_mode(READER_WAIT_EJECT); return;
    }
    if (after == CMD_WIFI && !powered) {
        (void)open_host();
        card_message("USB power state changed; request WiFi again"); return;
    }
    if (after == CMD_WIFI) wifi_now();
    else {
        esp_err_t err = close_host();
        if (err == ESP_OK) err = drain_files(15000);
        if (err == ESP_OK) err = unmount_app();
        if (err != ESP_OK) { report_error("Safe eject", err); return; }
        lock(); s_ejected = true; s_host_exposed = false; unlock();
        card_message("Card safely ejected; remove or rescan");
        if (after == CMD_RESTART) esp_restart();
    }
}
static void scan_now(void)
{
    esp_err_t err = close_host();
    if (err != ESP_OK) { report_error("USB drain", err); return; }
    lock(); bool safe = !s_host_exposed || s_ejected;
    bool wifi = s_status.mode == READER_WIFI; unlock();
    if (!safe) {
        if (open_host() != ESP_OK) card_message("USB SD fault; power off before reinserting card");
        else card_message("Eject TF disk before rescanning");
        return;
    }
    err = remove_medium();
    if (err == ESP_OK) err = probe_card();
    if (err != ESP_OK) {
        report_error("No card / SD initialization", err);
        return;
    }
    if (wifi) wifi_now(); else usb_now();
}
static void worker(void *arg)
{
    (void)arg;
    xSemaphoreTake(s_transition, portMAX_DELAY);
    scan_now();
    xSemaphoreGive(s_transition);
    for (;;) {
        EventBits_t bits = xEventGroupClearBits(s_events, EV_EJECT | EV_IO_ERROR);
        if (bits & EV_IO_ERROR) {
            (void)close_host();
            lock(); s_accept_files = false; s_status.fs_mounted = false; unlock();
            lock(); bool usb_fault = s_host_exposed && !s_ejected; unlock();
            card_message(usb_fault ? "USB SD fault; power off before reinserting card" :
                                     "SD I/O error; stop transfers and safely rescan");
        }
        if (bits & EV_EJECT) {
            lock();
            command_id_t after = s_after_eject; bool adapter = s_adapter_override;
            bool ejected = s_ejected;
            bool waiting = ejected && s_status.mode == READER_WAIT_EJECT; unlock();
            if (waiting && xSemaphoreTake(s_transition, 0) == pdTRUE) {
                request_leave_usb(after, adapter);
                xSemaphoreGive(s_transition);
            }
            else if (ejected) card_message("Computer ejected card; MODE opens WiFi");
        }
        command_t cmd;
        if (xQueueReceive(s_commands, &cmd, pdMS_TO_TICKS(50)) != pdTRUE) continue;
        lock(); bool ota = s_status.ota_active; reader_mode_t mode = s_status.mode; unlock();
        if (ota) { card_message("OTA owns transition lock"); continue; }
        if (xSemaphoreTake(s_transition, 0) != pdTRUE) continue;
        switch (cmd.id) {
        case CMD_WIFI:
            if (mode != READER_WIFI) request_leave_usb(CMD_WIFI, cmd.adapter);
            break;
        case CMD_USB:
            lock(); bool already_usb = !s_ejected && (mode == READER_USB || mode == READER_WAIT_EJECT); unlock();
            if (already_usb) { set_mode(READER_USB); card_message("Card owned by USB host"); }
            else usb_now();
            break;
        case CMD_SCAN: scan_now(); break;
        case CMD_EJECT: case CMD_RESTART:
            request_leave_usb(cmd.id, cmd.adapter); break;
        case CMD_CAPACITY: capacity_now(); break;
        }
        xSemaphoreGive(s_transition);
    }
}
static esp_err_t enqueue(command_id_t id, bool adapter)
{
    if (!s_commands) return ESP_ERR_INVALID_STATE;
    lock(); bool ota = s_status.ota_active; unlock();
    if (ota) return ESP_ERR_INVALID_STATE;
    command_t cmd = {id, adapter};
    return xQueueSend(s_commands, &cmd, 0) == pdTRUE ? ESP_OK : ESP_ERR_TIMEOUT;
}
esp_err_t storage_request_wifi(bool adapter_override) { return enqueue(CMD_WIFI, adapter_override); }
esp_err_t storage_request_usb(void) { return enqueue(CMD_USB, false); }
esp_err_t storage_request_rescan(void) { return enqueue(CMD_SCAN, false); }
esp_err_t storage_request_eject(void) { return enqueue(CMD_EJECT, false); }
esp_err_t storage_request_restart(void) { return enqueue(CMD_RESTART, false); }
void storage_refresh_capacity(void) { (void)enqueue(CMD_CAPACITY, false); }
esp_err_t storage_acquire(void)
{
    if (!s_lock) return ESP_ERR_INVALID_STATE;
    lock(); bool ok = s_accept_files && s_status.mode == READER_WIFI &&
                     s_status.fs_mounted && !s_status.ota_active;
    if (ok) s_status.file_leases++;
    unlock(); return ok ? ESP_OK : ESP_ERR_INVALID_STATE;
}

int storage_fatfs_drive(void)
{
    if (!s_card || !s_lock) return -1;
    lock(); bool mounted = s_status.fs_mounted; unlock();
    if (!mounted) return -1;
    BYTE drive = ff_diskio_get_pdrv_card(s_card);
    return drive == 0xFF ? -1 : (int)drive;
}
void storage_release(bool io_error)
{
    lock(); if (s_status.file_leases) s_status.file_leases--;
    if (io_error) s_accept_files = false;
    unlock(); if (io_error) xEventGroupSetBits(s_events, EV_IO_ERROR);
}
esp_err_t storage_begin_ota(uint32_t timeout_ms)
{
    if (!s_lock) return ESP_ERR_INVALID_STATE;
    if (xSemaphoreTake(s_transition, pdMS_TO_TICKS(timeout_ms)) != pdTRUE) return ESP_ERR_TIMEOUT;
    lock();
    if (s_status.mode != READER_WIFI || s_status.ota_active || s_status.busy) {
        unlock(); xSemaphoreGive(s_transition); return ESP_ERR_INVALID_STATE;
    }
    s_status.ota_active = true; s_accept_files = false; unlock();
    esp_err_t err = drain_files(timeout_ms);
    if (err != ESP_OK) storage_end_ota();
    return err;
}
void storage_end_ota(void)
{
    lock(); bool was_active = s_status.ota_active; s_status.ota_active = false;
    s_accept_files = s_status.mode == READER_WIFI && s_status.fs_mounted; unlock();
    if (was_active) xSemaphoreGive(s_transition);
}
esp_err_t storage_init(void)
{
    if (s_lock) return ESP_ERR_INVALID_STATE;
    s_lock = xSemaphoreCreateMutex(); s_transition = xSemaphoreCreateBinary();
    s_commands = xQueueCreate(8, sizeof(command_t));
    s_events = xEventGroupCreate();
    if (!s_lock || !s_transition || !s_commands || !s_events) return ESP_ERR_NO_MEM;
    xSemaphoreGive(s_transition);
    s_status.mode = READER_USB;
    snprintf(s_status.card_state, sizeof(s_status.card_state), "Initializing SD card");
    uint8_t mac[6]; esp_err_t err = esp_read_mac(mac, ESP_MAC_WIFI_STA);
    if (err != ESP_OK) return err;
    snprintf(s_serial, sizeof(s_serial), "%02X%02X%02X%02X%02X%02X", mac[0],mac[1],mac[2],mac[3],mac[4],mac[5]);
    usb_net_mac_string(s_mac_string);
    tinyusb_msc_driver_config_t msc = { .user_flags.auto_mount_off = 1, .callback = msc_event };
    if ((err = tinyusb_msc_install_driver(&msc)) != ESP_OK) return err;
    tinyusb_config_t usb = TINYUSB_DEFAULT_CONFIG(usb_event);
    usb.descriptor.device = &s_device; usb.descriptor.full_speed_config = s_usb_config;
    usb.descriptor.string = s_strings; usb.descriptor.string_count = sizeof(s_strings)/sizeof(s_strings[0]);
    usb.phy.self_powered = false;
    if ((err = tinyusb_driver_install(&usb)) != ESP_OK) return err;
    if ((err = usb_net_start()) != ESP_OK) return err;
#if CONFIG_TINYUSB_CDC_ENABLED
    tinyusb_config_cdcacm_t cdc = { .cdc_port = TINYUSB_CDC_ACM_0, .callback_rx = cdc_rx };
    if ((err = tinyusb_cdcacm_init(&cdc)) != ESP_OK) return err;
#endif
    return xTaskCreate(worker, "storage", 6144, NULL, 5, NULL) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}
