// Sticky Vault - LVGL on the e-paper screen and GT911 touch. See ui_display.h.
#include "ui_display.h"

#include <algorithm>
#include <atomic>
#include <cstring>

#include "bsp_sticky.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_rom_crc.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "gt911.h"
#include "lvgl.h"
#include "ui_internal.h"
#include "ui_theme.h"

namespace {

constexpr char kTag[] = "ui_display";

// Panel: 800 x 480, 1 bit per pixel, MSB first, 1 = white (Seeed's format).
constexpr int kPanelW = BSP_EPD_WIDTH;
constexpr int kPanelH = BSP_EPD_HEIGHT;
constexpr int kMonoStride = kPanelW / 8;
constexpr size_t kMonoBytes = kMonoStride * kPanelH;

constexpr unsigned kFullRefreshEvery = 20;     // partial refreshes between full ones
constexpr int64_t kSettleUs = 25 * 1000;       // frame quiet this long before sending
constexpr int64_t kMaxSettleUs = 150 * 1000;   // ...but no longer than this
constexpr int kTapQueueLen = 32;               // taps waiting for LVGL
constexpr int kNearKeyPx = 30;                 // a key reaches this far into empty space
constexpr TickType_t kStandbyAfter = pdMS_TO_TICKS(3000);
constexpr TickType_t kTouchPoll = pdMS_TO_TICKS(10);

// 4x4 Bayer matrix: a grey level g (0..16 of 16 white) lights the cells < g.
constexpr uint8_t kBayer[4][4] = {
    {0, 8, 2, 10},
    {12, 4, 14, 6},
    {3, 11, 1, 9},
    {15, 7, 13, 5},
};

ui_orientation_t s_orientation = UI_PORTRAIT;
int s_width = 480;   // logical (LVGL) size
int s_height = 800;

lv_display_t *s_display = nullptr;
uint8_t *s_draw_buf = nullptr;  // LVGL's L8 full-screen buffer
uint32_t s_draw_stride = 0;

uint8_t *s_pending = nullptr;    // newest converted frame
uint8_t *s_sending = nullptr;    // frame being sent to the panel
uint8_t *s_on_panel = nullptr;   // last frame the panel shows
SemaphoreHandle_t s_frame_mutex = nullptr;
TaskHandle_t s_refresh_task = nullptr;
std::atomic<int64_t> s_last_frame_us{0};
std::atomic<bool> s_full_requested{true};
std::atomic<bool> s_has_page{false};  // false: only LVGL's own empty screen so far

// What the panel shows during deep sleep (RTC memory: kept through deep sleep only, zero
// after any other start). 0 = not known.
RTC_DATA_ATTR uint32_t s_sleep_screen_crc;
std::atomic<bool> s_from_sleep{false};  // s_on_panel holds that screen, the controller doesn't
std::atomic<bool> s_page_drawn{false};

GT911 s_touch;
portMUX_TYPE s_touch_mux = portMUX_INITIALIZER_UNLOCKED;
std::atomic<bool> s_touch_down{false};
std::atomic<bool> s_touch_suspended{false};
std::atomic<int64_t> s_last_touch_us{0};
// Taps waiting for LVGL (guarded by s_touch_mux). A tap is queued the moment
// the finger lands, so fast typing is never lost, whatever the panel is doing.
lv_point_t s_taps[kTapQueueLen];
bool s_tap_again[kTapQueueLen];  // ...landed right after another tap on the same spot
// A second tap this soon and this close to the one before is a double tap
// (20 px is about 2 mm). By place, not by key: on an entry in the list the second
// tap meets the page that just opened, where a typing key may be.
constexpr int64_t kDoubleTapUs = 1000 * 1000;
constexpr int kDoubleTapPx = 60;
std::atomic<bool> s_double_tap{false};  // the tap LVGL is handling is one
bool s_tap_held[kTapQueueLen];
std::atomic<bool> s_held{false};
constexpr int64_t kHoldUs = 500 * 1000;
std::atomic<int> s_hold_above{0};  // ui_display_hold_above()
std::atomic<unsigned> s_hold_page{0};  // counts pages: a finger down on the last one is ignored
int s_tap_head = 0;
int s_tap_count = 0;
bool s_release_next = false;  // LVGL saw a queued press; report its release next
lv_point_t s_last_tap = {0, 0};
std::atomic<bool> s_frozen{false};  // final (lock) screen is on the panel
// Dirty area since the last conversion (logical coordinates, inclusive).
int s_dirty_x1 = 0, s_dirty_y1 = 0, s_dirty_x2 = -1, s_dirty_y2 = -1;

int64_t now_us() { return esp_timer_get_time(); }

// Landscape screen position (dx, dy), as Seeed's dashboard shows it, for a
// logical (LVGL) position.
inline void logical_to_landscape(int lx, int ly, int &dx, int &dy)
{
    switch (s_orientation) {
    case UI_LANDSCAPE: dx = lx; dy = ly; break;
    case UI_PORTRAIT: dx = ly; dy = kPanelH - 1 - lx; break;
    case UI_LANDSCAPE_FLIPPED: dx = kPanelW - 1 - lx; dy = kPanelH - 1 - ly; break;
    case UI_PORTRAIT_FLIPPED: dx = kPanelW - 1 - ly; dy = lx; break;
    }
}

inline void landscape_to_logical(int dx, int dy, int &lx, int &ly)
{
    switch (s_orientation) {
    case UI_LANDSCAPE: lx = dx; ly = dy; break;
    case UI_PORTRAIT: lx = kPanelH - 1 - dy; ly = dx; break;
    case UI_LANDSCAPE_FLIPPED: lx = kPanelW - 1 - dx; ly = kPanelH - 1 - dy; break;
    case UI_PORTRAIT_FLIPPED: lx = dy; ly = kPanelW - 1 - dx; break;
    }
}

inline uint8_t px(int lx, int ly)
{
    if (lx < 0) lx = 0;
    if (ly < 0) ly = 0;
    if (lx >= s_width) lx = s_width - 1;
    if (ly >= s_height) ly = s_height - 1;
    return s_draw_buf[ly * s_draw_stride + lx];
}

// Is the logical pixel white on the panel? (fx, fy) = panel pixel, for the dither.
inline bool white_at(int lx, int ly, int fx, int fy)
{
    const uint8_t v = px(lx, ly);
    if (v == UI_DARK_GREY || v == UI_LIGHT_GREY) {
        // An even patch of an accent grey becomes its dot pattern. A grey
        // pixel next to anything else (a letter's soft edge) turns solid.
        if (px(lx - 1, ly) == v && px(lx + 1, ly) == v && px(lx, ly - 1) == v &&
            px(lx, ly + 1) == v) {
            const uint8_t level = v == UI_LIGHT_GREY ? 11 : 5;  // of 16 white
            return kBayer[fy & 3][fx & 3] < level;
        }
    }
    return v >= 0x80;
}

// LVGL's frame -> the panel's 1-bit frame, for one logical rectangle (only
// what changed). The panel buffer is the landscape screen turned 180 degrees
// (Seeed's dashboard does the same with mirror_x).
void convert_area(uint8_t *mono, int x1, int y1, int x2, int y2)
{
    for (int ly = y1; ly <= y2; ly++) {
        for (int lx = x1; lx <= x2; lx++) {
            int dx = 0, dy = 0;
            logical_to_landscape(lx, ly, dx, dy);
            const int fx = kPanelW - 1 - dx;
            const int fy = kPanelH - 1 - dy;
            uint8_t &byte = mono[fy * kMonoStride + fx / 8];
            const uint8_t bit = static_cast<uint8_t>(0x80 >> (fx & 7));
            if (white_at(lx, ly, fx, fy)) {
                byte |= bit;
            } else {
                byte &= static_cast<uint8_t>(~bit);
            }
        }
    }
}

void flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px_map)
{
    (void)px_map;
    // Direct mode: the whole frame is in s_draw_buf. Collect the changed
    // areas and convert them once per frame (+1 px: a grey's dot pattern
    // depends on its neighbours).
    if (s_dirty_x2 < s_dirty_x1) {
        s_dirty_x1 = area->x1; s_dirty_y1 = area->y1;
        s_dirty_x2 = area->x2; s_dirty_y2 = area->y2;
    } else {
        s_dirty_x1 = std::min<int>(s_dirty_x1, area->x1);
        s_dirty_y1 = std::min<int>(s_dirty_y1, area->y1);
        s_dirty_x2 = std::max<int>(s_dirty_x2, area->x2);
        s_dirty_y2 = std::max<int>(s_dirty_y2, area->y2);
    }
    if (lv_display_flush_is_last(disp)) {
        const int x1 = std::max(0, s_dirty_x1 - 1), y1 = std::max(0, s_dirty_y1 - 1);
        const int x2 = std::min(s_width - 1, s_dirty_x2 + 1);
        const int y2 = std::min(s_height - 1, s_dirty_y2 + 1);
        s_dirty_x2 = s_dirty_x1 - 1;  // empty
        xSemaphoreTake(s_frame_mutex, portMAX_DELAY);
        convert_area(s_pending, x1, y1, x2, y2);
        xSemaphoreGive(s_frame_mutex);
        s_last_frame_us = now_us();
        xTaskNotifyGive(s_refresh_task);
    }
    lv_display_flush_ready(disp);
}

// Wait until LVGL has stopped drawing for a moment (and no tap is still
// waiting to be handled), so several quick changes go out as one refresh.
void wait_for_settled_frame()
{
    const int64_t start = now_us();
    while (true) {
        const int64_t now = now_us();
        bool taps_waiting;
        portENTER_CRITICAL(&s_touch_mux);
        taps_waiting = s_tap_count > 0 || s_release_next;
        portEXIT_CRITICAL(&s_touch_mux);
        if ((!taps_waiting && now - s_last_frame_us >= kSettleUs) || now - start >= kMaxSettleUs) {
            return;
        }
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}

void refresh_task(void *)
{
    seeed_epaper_panel_handle_t panel = bsp_display_panel();
    const seeed_epaper_area_t whole = {0, 0, kPanelW, kPanelH};
    unsigned partial_count = 0;
    bool standby_pending = false;
    bool have_panel_frame = false;

    while (true) {
        if (ulTaskNotifyTake(pdTRUE, kStandbyAfter) == 0) {
            if (standby_pending && bsp_spi_lock(pdMS_TO_TICKS(1000)) == ESP_OK) {
                seeed_epaper_panel_standby(panel);
                bsp_spi_unlock();
                standby_pending = false;
            }
            continue;
        }
        // At the start LVGL draws an empty screen before the first page is there: that
        // cost 1.7 s of every wake-up.
        if (!s_has_page) continue;
        wait_for_settled_frame();

        xSemaphoreTake(s_frame_mutex, portMAX_DELAY);
        ulTaskNotifyTake(pdTRUE, 0);  // this copy covers every frame so far
        memcpy(s_sending, s_pending, kMonoBytes);
        xSemaphoreGive(s_frame_mutex);

        const bool after_sleep = s_from_sleep.exchange(false);
        const bool full = (s_full_requested.exchange(false) || !have_panel_frame ||
                           partial_count >= kFullRefreshEvery) && !after_sleep;
        if (!full && memcmp(s_sending, s_on_panel, kMonoBytes) == 0) {
            continue;  // nothing visible changed
        }
        if (bsp_spi_lock(pdMS_TO_TICKS(10000)) != ESP_OK) {
            ESP_LOGW(kTag, "SPI bus busy; frame skipped");
            s_full_requested = true;  // (after a sleep too: the quick way was a bonus)
            continue;
        }
        if (s_frozen) {  // the lock screen is up: never draw over it
            bsp_spi_unlock();
            continue;
        }
        const int64_t t0 = now_us();
        esp_err_t err;
        if (after_sleep) {
            seeed_epaper_panel_assume_baseline(panel);
            err = seeed_epaper_panel_write_bitmap_diff(panel, &whole, s_on_panel, s_sending, kMonoStride,
                                                       SEEED_EPAPER_PIXEL_FORMAT_MONO1_MSB,
                                                       SEEED_EPAPER_REFRESH_PARTIAL);
            if (err == ESP_OK) err = seeed_epaper_panel_commit(panel, &whole, SEEED_EPAPER_REFRESH_PARTIAL);
        } else {
            err = seeed_epaper_panel_refresh_area(
                panel, &whole, s_sending, kMonoStride, SEEED_EPAPER_PIXEL_FORMAT_MONO1_MSB,
                full ? SEEED_EPAPER_REFRESH_FULL : SEEED_EPAPER_REFRESH_PARTIAL);
        }
        bsp_spi_unlock();
        if (err != ESP_OK) {
            ESP_LOGE(kTag, "refresh failed: %s; next one is full", esp_err_to_name(err));
            s_full_requested = true;
            if (after_sleep) xTaskNotifyGive(s_refresh_task);  // the page isn't up: draw it in full now
            continue;
        }
        // How long a page takes. Never each quick redraw: that would count the PIN's digits.
        if (full) ESP_LOGI(kTag, "page drawn in %u ms", static_cast<unsigned>((now_us() - t0) / 1000));
        if (!s_page_drawn.exchange(true)) {
            ESP_LOGI(kTag, "first page %u ms after the start%s", static_cast<unsigned>(now_us() / 1000),
                     after_sleep ? " (quick redraw)" : "");
        }
        std::swap(s_sending, s_on_panel);
        have_panel_frame = true;
        partial_count = full ? 0 : partial_count + 1;
        standby_pending = true;
    }
}

// GT911 reports x 0..800 along the panel's short side and y 0..480 along the
// long side (Seeed's dashboard maps it this way). -> logical position.
void touch_to_logical(uint16_t tx, uint16_t ty, int &lx, int &ly)
{
    if (tx > kPanelW) tx = kPanelW;
    if (ty > kPanelH) ty = kPanelH;
    const int dx = static_cast<int>((static_cast<uint32_t>(kPanelH - ty) * (kPanelW - 1) +
                                     kPanelH / 2) / kPanelH);
    const int dy = kPanelH - 1 -
                   static_cast<int>((static_cast<uint32_t>(tx) * (kPanelH - 1) + kPanelW / 2) /
                                    kPanelW);
    landscape_to_logical(dx, dy, lx, ly);
}

void queue_tap(int lx, int ly, bool again, bool held)
{
    portENTER_CRITICAL(&s_touch_mux);
    if (s_tap_count < kTapQueueLen) {
        const int at = (s_tap_head + s_tap_count) % kTapQueueLen;
        s_tap_again[at] = again;
        s_tap_held[at] = held;
        s_taps[at] = {static_cast<int32_t>(lx), static_cast<int32_t>(ly)};
        s_tap_count++;
    }
    portEXIT_CRITICAL(&s_touch_mux);
}

void touch_task(void *)
{
    // A finger that is down where a hold counts: its tap waits.
    bool waiting = false, wait_again = false;
    int wait_x = 0, wait_y = 0;
    unsigned wait_page = 0;
    int64_t wait_since = 0;
    TickType_t next = xTaskGetTickCount();
    while (true) {
        vTaskDelayUntil(&next, kTouchPoll);
        if (s_touch_suspended) {
            continue;
        }
        if (waiting && s_hold_page != wait_page) waiting = false;
        if (waiting && now_us() - wait_since >= kHoldUs) {
            waiting = false;
            ui_key_click();  // a second click: the hold counted
            queue_tap(wait_x, wait_y, wait_again, true);
        }
        GTPoint point = {};
        const int8_t count = s_touch.read_points(&point, 1);
        if (count == GT911::kNoUpdate) {
            continue;  // no new report is not a release
        }
        if (count > 0) {
            int lx = 0, ly = 0;
            touch_to_logical(point.x, point.y, lx, ly);
            if (!s_touch_down) {
                // Every tap clicks, the moment the finger lands (Tom,
                // 2026-12-17: "Every tap needs to provide feedback" - the
                // password page's keys made no sound). Here, not in each
                // screen's handler, so no key can miss it and a busy redraw
                // can't delay it.
                ui_key_click();
                static int64_t last_us = -kDoubleTapUs;
                static int last_x = 0, last_y = 0;
                const int64_t now = now_us();
                const int dx = lx - last_x, dy = ly - last_y;
                const bool again = now - last_us < kDoubleTapUs &&
                                   dx * dx + dy * dy <= kDoubleTapPx * kDoubleTapPx;
                last_us = now;
                last_x = lx;
                last_y = ly;
                // A new tap: queue it where the finger landed.
                if (ly < s_hold_above) {
                    waiting = true;
                    wait_again = again;
                    wait_x = lx;
                    wait_y = ly;
                    wait_page = s_hold_page;
                    wait_since = now;
                } else {
                    queue_tap(lx, ly, again, false);
                }
            }
            s_touch_down = true;
            s_last_touch_us = now_us();
        } else if (s_touch_down) {  // count == 0 (released) or a read error
            s_touch_down = false;
            if (waiting) queue_tap(wait_x, wait_y, wait_again, false);
            waiting = false;
        }
    }
}

bool is_key(lv_obj_t *o)
{
    return lv_obj_is_clickable(o) && !lv_obj_has_state(o, LV_STATE_DISABLED) &&
           lv_obj_get_event_count(o) > 0;
}

// The key under `o` closest to p: the distance (squared) goes in `best`, the closest
// point inside that key in `to`.
void find_near_key(lv_obj_t *o, const lv_point_t &p, int &best, lv_point_t &to)
{
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) {
        lv_obj_t *c = lv_obj_get_child(o, static_cast<int32_t>(i));
        if (lv_obj_is_hidden(c)) continue;
        if (is_key(c)) {
            lv_area_t a;
            lv_obj_get_coords(c, &a);
            // A little inside the edge: the corners are round.
            const lv_point_t in = {std::clamp<int32_t>(p.x, a.x1 + 6, std::max(a.x1 + 6, a.x2 - 6)),
                                   std::clamp<int32_t>(p.y, a.y1 + 6, std::max(a.y1 + 6, a.y2 - 6))};
            const int dx = std::max<int>({0, static_cast<int>(a.x1 - p.x), static_cast<int>(p.x - a.x2)});
            const int dy = std::max<int>({0, static_cast<int>(a.y1 - p.y), static_cast<int>(p.y - a.y2)});
            const int d = dx * dx + dy * dy;  // straight line: a tie at a corner picked the wrong key
            if (d < best) {
                best = d;
                to = in;
            }
        }
        find_near_key(c, p, best, to);
    }
}

// A tap in the gap between keys, or just beside one, goes to the nearest key, so
// neighbours meet halfway (Tom, 2026-12-31) and a tap on a key is always its own.
// Key grids (lv_buttonmatrix: PIN pad, keyboard) do the same inside. Before, it clicked and then did nothing (Tom, 2026-12-31; measured: 5 of 59 taps, all
// 1 to 11 px outside a key).
lv_point_t aim(lv_point_t p)
{
    lv_obj_t *scr = lv_screen_active();
    if (scr == nullptr) return p;
    lv_obj_update_layout(scr);  // a page shown this moment has no positions yet
    lv_point_t at = p;
    lv_obj_t *hit = lv_indev_search_obj(scr, &at);
    if (hit != nullptr && hit != scr && (is_key(hit) || lv_obj_check_type(hit, &lv_textarea_class))) return p;
    int best = kNearKeyPx * kNearKeyPx + 1;
    lv_point_t to = p;
    find_near_key(scr, p, best, to);
    return to;
}

// LVGL sees each queued tap as a press and an immediate release at the point
// where the finger landed: a key acts at once, without waiting for the lift.
// (No drags. A long press only where a page asks for it: ui_display_hold_above.)
void touch_read_cb(lv_indev_t *, lv_indev_data_t *data)
{
    bool pressed = false;
    portENTER_CRITICAL(&s_touch_mux);
    if (s_release_next) {
        s_release_next = false;
        data->point = s_last_tap;
        data->state = LV_INDEV_STATE_RELEASED;
    } else if (s_tap_count > 0) {
        s_last_tap = s_taps[s_tap_head];
        s_double_tap = s_tap_again[s_tap_head];
        s_held = s_tap_held[s_tap_head];
        s_tap_head = (s_tap_head + 1) % kTapQueueLen;
        s_tap_count--;
        s_release_next = true;
        pressed = true;
        data->point = s_last_tap;
        data->state = LV_INDEV_STATE_PRESSED;
    } else {
        data->point = s_last_tap;
        data->state = LV_INDEV_STATE_RELEASED;
    }
    data->continue_reading = s_tap_count > 0 || s_release_next;
    portEXIT_CRITICAL(&s_touch_mux);
    if (pressed) {
        // s_last_tap is only used here, in LVGL's task; the release follows it.
        s_last_tap = aim(s_last_tap);
        data->point = s_last_tap;
    }
}

uint32_t tick_ms() { return static_cast<uint32_t>(esp_timer_get_time() / 1000); }

void lvgl_task(void *)
{
    while (true) {
        uint32_t wait = lv_timer_handler();  // takes LVGL's lock itself
        if (wait < 5) wait = 5;
        if (wait > 50) wait = 50;
        vTaskDelay(pdMS_TO_TICKS(wait));
    }
}

esp_err_t touch_start_chip()
{
    ESP_RETURN_ON_ERROR(bsp_touch_power(true), kTag, "touch power");
    vTaskDelay(pdMS_TO_TICKS(250));  // as Seeed's dashboard
    if (!s_touch.begin(BSP_PIN_TOUCH_INT, BSP_PIN_TOUCH_RST, kPanelW, kPanelH,
                       bsp_i2c_touch_bus())) {
        return ESP_FAIL;
    }
    ESP_LOGI(kTag, "GT911 ready at 0x%02X", s_touch.address());
    return ESP_OK;
}

// The touch chip needs 0.8 s to start: that happens while the first page is drawn.
void touch_start_task(void *arg)
{
    const esp_err_t err = touch_start_chip();
    if (err == ESP_OK) touch_task(arg);
    ESP_LOGE(kTag, "touch not available: %s", esp_err_to_name(err));
    vTaskDelete(nullptr);
}

esp_err_t touch_start()
{
    // Core 1 (v0.18.6): core 0 runs Bluetooth (radio + NimBLE host at high
    // priority), and a busy radio there could hold off the 10 ms touch poll
    // long enough to miss a quick tap (Tom, v0.18.4: taps "often
    // unresponsive"). Above LVGL (3) on core 1, so a long redraw can't either.
    return xTaskCreatePinnedToCore(touch_start_task, "touch", 4096, nullptr, 6, nullptr, 1) == pdPASS
               ? ESP_OK
               : ESP_ERR_NO_MEM;
}

void *psram_alloc(size_t size)
{
    return heap_caps_aligned_alloc(64, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

}  // namespace

extern "C" esp_err_t ui_display_start(ui_orientation_t orientation)
{
    ESP_RETURN_ON_FALSE(s_display == nullptr, ESP_ERR_INVALID_STATE, kTag, "already started");
    ESP_RETURN_ON_FALSE(bsp_display_panel() != nullptr, ESP_ERR_INVALID_STATE, kTag,
                        "bsp_display_init first");
    s_orientation = orientation;
    const bool portrait = orientation == UI_PORTRAIT || orientation == UI_PORTRAIT_FLIPPED;
    s_width = portrait ? kPanelH : kPanelW;
    s_height = portrait ? kPanelW : kPanelH;

    s_pending = static_cast<uint8_t *>(psram_alloc(kMonoBytes));
    s_sending = static_cast<uint8_t *>(psram_alloc(kMonoBytes));
    s_on_panel = static_cast<uint8_t *>(psram_alloc(kMonoBytes));
    s_frame_mutex = xSemaphoreCreateMutex();
    ESP_RETURN_ON_FALSE(s_pending && s_sending && s_on_panel && s_frame_mutex, ESP_ERR_NO_MEM,
                        kTag, "frame buffers");

    lv_init();
    lv_tick_set_cb(tick_ms);
    s_display = lv_display_create(s_width, s_height);
    lv_display_set_color_format(s_display, LV_COLOR_FORMAT_L8);
    s_draw_stride = lv_draw_buf_width_to_stride(s_width, LV_COLOR_FORMAT_L8);
    const size_t draw_bytes = s_draw_stride * s_height;
    s_draw_buf = static_cast<uint8_t *>(psram_alloc(draw_bytes));
    ESP_RETURN_ON_FALSE(s_draw_buf, ESP_ERR_NO_MEM, kTag, "draw buffer");
    memset(s_draw_buf, 0xFF, draw_bytes);
    lv_display_set_buffers(s_display, s_draw_buf, nullptr, draw_bytes,
                           LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_set_flush_cb(s_display, flush_cb);
    lv_display_set_theme(s_display, lv_theme_mono_init(s_display, false, &lv_font_montserrat_20));

    lv_indev_t *indev = lv_indev_create();
    lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(indev, touch_read_cb);
    lv_timer_set_period(lv_indev_get_read_timer(indev), 10);  // pick up taps quickly

    ESP_RETURN_ON_FALSE(xTaskCreatePinnedToCore(refresh_task, "epd_refresh", 4096, nullptr, 4,
                                                &s_refresh_task, 0) == pdPASS,
                        ESP_ERR_NO_MEM, kTag, "refresh task");
    esp_err_t err = touch_start();
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "touch task: %s", esp_err_to_name(err));
    }
    ESP_RETURN_ON_FALSE(xTaskCreatePinnedToCore(lvgl_task, "lvgl", 8192, nullptr, 3, nullptr, 1) ==
                            pdPASS,
                        ESP_ERR_NO_MEM, kTag, "LVGL task");
    ESP_LOGI(kTag, "LVGL %dx%d started", s_width, s_height);
    return ESP_OK;
}

extern "C" void ui_display_request_full_refresh(void)
{
    s_full_requested = true;
    s_has_page = true;
}

extern "C" void ui_display_quick_page(void) { s_full_requested = false; }

extern "C" void ui_display_suspend_touch(void) { s_touch_suspended = true; }

extern "C" bool ui_display_double_tap(void) { return s_double_tap; }
extern "C" bool ui_display_held(void) { return s_held; }
extern "C" void ui_display_hold_above(int below_y)
{
    s_hold_above = below_y;
    s_hold_page++;
}

extern "C" void ui_lock(void) { lv_lock(); }

extern "C" void ui_unlock(void) { lv_unlock(); }

extern "C" int64_t ui_display_last_touch_us(void) { return s_last_touch_us; }

extern "C" esp_err_t ui_display_show_final(void (*build)(void))
{
    if (s_display == nullptr || build == nullptr) {
        return ESP_ERR_INVALID_STATE;
    }
    // Build and draw the screen now, outside the normal refresh path.
    lv_lock();
    build();
    lv_obj_invalidate(lv_screen_active());
    lv_refr_now(s_display);
    lv_unlock();

    ESP_RETURN_ON_ERROR(bsp_spi_lock(pdMS_TO_TICKS(15000)), kTag, "SPI lock");
    s_frozen = true;  // from here the refresh task never draws over it
    xSemaphoreTake(s_frame_mutex, portMAX_DELAY);
    memcpy(s_sending, s_pending, kMonoBytes);
    xSemaphoreGive(s_frame_mutex);
    const seeed_epaper_area_t whole = {0, 0, kPanelW, kPanelH};
    const esp_err_t err = seeed_epaper_panel_refresh_area(
        bsp_display_panel(), &whole, s_sending, kMonoStride, SEEED_EPAPER_PIXEL_FORMAT_MONO1_MSB,
        SEEED_EPAPER_REFRESH_FULL);
    bsp_spi_unlock();
    s_sleep_screen_crc = err == ESP_OK ? esp_rom_crc32_le(0, s_sending, kMonoBytes) : 0;
    return err;
}

extern "C" void ui_display_after_sleep(void (*build)(void))
{
    const uint32_t crc = s_sleep_screen_crc;
    s_sleep_screen_crc = 0;  // once: a crash before the next sleep must not trust it
    if (crc == 0 || s_display == nullptr || bsp_display_is_ssd2677()) return;
    lv_lock();
    build();
    lv_obj_invalidate(lv_screen_active());
    lv_refr_now(s_display);
    xSemaphoreTake(s_frame_mutex, portMAX_DELAY);
    memcpy(s_on_panel, s_pending, kMonoBytes);
    xSemaphoreGive(s_frame_mutex);
    lv_unlock();
    if (esp_rom_crc32_le(0, s_on_panel, kMonoBytes) == crc) {
        s_from_sleep = true;
    } else {
        ESP_LOGI(kTag, "the sleep screen changed: full redraw");
    }
}

extern "C" bool ui_display_wait_page(int ms)
{
    for (; !s_page_drawn && ms > 0; ms -= 10) vTaskDelay(pdMS_TO_TICKS(10));
    return s_page_drawn;
}
