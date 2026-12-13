#include "../components/esp_tinyusb/include_private/msc_owner_guard.h"
#define CHECK(c,n) do { if (!(c)) return (n); } while (0)
/* Executes the exact production gate helpers, without FreeRTOS/media mocks. */
__declspec(dllexport) int storage_guard_tests(void)
{
    msc_owner_guard_t g = {0};
    CHECK(!msc_guard_acquire(&g, true), 1); /* defaults deny */
    CHECK(!msc_guard_open(&g, false), 2);   /* APP cannot expose raw sectors */
    CHECK(msc_guard_open(&g, true), 3);
    CHECK(msc_guard_acquire(&g, true), 4);
    CHECK(g.inflight == 1, 5);
    CHECK(!msc_guard_eject(&g), 6);         /* no successful eject with pending WRITE */
    msc_guard_close(&g);
    CHECK(!msc_guard_acquire(&g, true), 7); /* no new IO after handoff begins */
    CHECK(g.inflight == 1, 8);              /* queued write remains counted */
    CHECK(!msc_guard_open(&g, true), 9);
    msc_guard_release(&g);                 /* only media completion releases lease */
    CHECK(msc_guard_eject(&g), 10);
    CHECK(!g.enabled && g.inflight == 0, 11);
    CHECK(!msc_guard_acquire(&g, false), 12);
    CHECK(msc_guard_open(&g, true), 13);
    CHECK(!msc_guard_acquire(&g, false), 14);
    g.failed = true; msc_guard_close(&g);
    CHECK(!msc_guard_open(&g, true), 15);   /* sticky IO error requires new medium */
    CHECK(!msc_guard_eject(&g), 16);
    CHECK(!msc_guard_acquire(&g, true), 17);
    g = (msc_owner_guard_t){0};
    CHECK(msc_guard_open(&g, true), 24);
    CHECK(!msc_guard_retire(&g), 25);       /* exposed medium cannot be deleted */
    CHECK(msc_guard_acquire(&g, true), 26);
    msc_guard_close(&g);
    CHECK(!msc_guard_retire(&g), 27);       /* callback reference prevents free */
    msc_guard_release(&g);
    CHECK(msc_guard_retire(&g), 28);
    CHECK(!msc_guard_eject(&g), 29);        /* delete check/unmap window cannot repin */
    CHECK(!msc_guard_open(&g, true), 30);
    CHECK(!msc_guard_acquire(&g, true), 31);
    for (unsigned count = 1; count <= 32; ++count) {
        g = (msc_owner_guard_t){0};
        CHECK(msc_guard_open(&g, true), 18);
        for (unsigned i = 0; i < count; ++i) CHECK(msc_guard_acquire(&g, true), 19);
        msc_guard_close(&g);
        for (unsigned i = count; i > 0; --i) {
            CHECK(g.inflight == i, 20);
            CHECK(!msc_guard_eject(&g), 21);
            CHECK(!msc_guard_acquire(&g, true), 22);
            msc_guard_release(&g);
        }
        CHECK(msc_guard_eject(&g), 23);
    }
    return 0;
}
