// Host test for main/shortcuts.c with an in-memory stand-in for NVS.
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "shortcuts.h"
#include "store.h"

static uint8_t flash[SHORTCUTS_BLOB_MAX];
static size_t flash_len;

esp_err_t store_get_shortcuts_blob(uint8_t *buf, size_t buf_size, size_t *out_len)
{
    if (flash_len == 0) return ESP_ERR_NVS_NOT_FOUND;
    assert(flash_len <= buf_size);
    memcpy(buf, flash, flash_len);
    *out_len = flash_len;
    return ESP_OK;
}

esp_err_t store_set_shortcuts_blob(const uint8_t *buf, size_t len)
{
    assert(len <= sizeof(flash));
    memcpy(flash, buf, len);
    flash_len = len;
    return ESP_OK;
}

int main(void)
{
    AppShortcuts in = AppShortcuts_init_zero, out;

    // A list saved before the color field existed must survive the update.
    static const uint8_t old[] = "\x01\x0a\x0a\x0a\x03" "TV4" "\x12\x03" "x:/";
    memcpy(flash, old, sizeof(old) - 1);
    flash_len = sizeof(old) - 1;
    shortcuts_load(&out);
    assert(out.items_count == 1);
    assert(strcmp(out.items[0].label, "TV4") == 0);
    assert(strcmp(out.items[0].app_id, "x:/") == 0);
    assert(out.items[0].color[0] == '\0');

    // The largest possible list fits the blob and round-trips.
    in.items_count = SHORTCUTS_MAX;
    for (int i = 0; i < SHORTCUTS_MAX; i++) {
        memset(in.items[i].label, 'L', sizeof(in.items[i].label) - 1);
        memset(in.items[i].app_id, 'A', sizeof(in.items[i].app_id) - 1);
        strcpy(in.items[i].color, "#00aAfF");
    }
    assert(shortcuts_save(&in) == ESP_OK);
    shortcuts_load(&out);
    assert(out.items_count == SHORTCUTS_MAX);
    assert(strcmp(out.items[SHORTCUTS_MAX - 1].color, "#00aAfF") == 0);

    // Bad colors never reach flash.
    static const char *const bad[] = {"red", "#fff", "#12345g", "1234567", "#"};
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        memset(in.items[0].color, 0, sizeof(in.items[0].color));
        strcpy(in.items[0].color, bad[i]);
        assert(shortcuts_save(&in) == ESP_ERR_INVALID_ARG);
    }
    in.items[0].color[0] = '\0';
    assert(shortcuts_save(&in) == ESP_OK);

    puts("all shortcut tests passed");
    return 0;
}
