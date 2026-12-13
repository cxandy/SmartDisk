/* Local reader patch: invoke all operations under the MSC critical section. */
#pragma once
#include <stdbool.h>
#include <stdint.h>
typedef struct { bool enabled, failed, retiring; uint32_t inflight; } msc_owner_guard_t;
static inline bool msc_guard_acquire(msc_owner_guard_t *g, bool usb_owner) {
    if (!g->enabled || g->failed || g->retiring || !usb_owner) return false;
    ++g->inflight; return true;
}
static inline void msc_guard_release(msc_owner_guard_t *g) { if (g->inflight) --g->inflight; }
static inline void msc_guard_close(msc_owner_guard_t *g) { g->enabled = false; }
static inline bool msc_guard_open(msc_owner_guard_t *g, bool usb_owner) {
    if (g->inflight || g->failed || g->retiring || !usb_owner) return false;
    g->enabled = true; return true;
}
static inline bool msc_guard_eject(msc_owner_guard_t *g) {
    if (g->inflight || g->failed || g->retiring) return false;
    g->enabled = false; return true;
}
static inline bool msc_guard_retire(msc_owner_guard_t *g) {
    if (g->enabled || g->inflight || g->retiring) return false;
    g->retiring = true; return true;
}
