// Sticky Vault - LVGL on the e-paper screen and GT911 touch. See ui_display.h.
#include "ui_display.h"

#include <atomic>
#include <cstring>

#include "bsp_sticky.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "gt911.h"
#include "lvgl.h"
#include "ui_theme.h"

namespace {

constexpr char kTag[] = "ui_display";

// Panel: 800 x 480, 1 bit per pixel, MSB first, 1 = white (Seeed's format).
constexpr int kPanelW = BSP_EPD_WIDTH;
constexpr int kPanelH = BSP_EPD_HEIGHT;
constexpr int kMonoStride = kPanelW / 8;
constexpr size_t kMonoBytes = kMonoStride * kPanelH;

constexpr unsigned kFullRefreshEvery = 20;     // partial refreshes between full ones
constexpr int64_t kSettleUs = 40 * 1000;       // frame quiet this long before sending
constexpr int64_t kMaxSettleUs = 300 * 1000;   // ...but no longer than this
constexpr int64_t kMaxHoldUs = 600 * 1000;     // longest wait while a finger is down
constexpr int64_t kAfterLiftUs = 60 * 1000;    // wait after the finger lifts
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

GT911 s_touch;
portMUX_TYPE s_touch_mux = portMUX_INITIALIZER_UNLOCKED;
std::atomic<bool> s_touch_down{false};
std::atomic<int64_t> s_touch_up_us{0};
std::atomic<bool> s_touch_suspended{false};
std::atomic<int64_t> s_last_touch_us{0};
bool s_tap_pending = false;  // a press LVGL hasn't seen yet (guarded by s_touch_mux)
lv_point_t s_tap_point = {0, 0};
lv_point_t s_touch_point = {0, 0};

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

// LVGL's frame -> the panel's 1-bit frame. The panel buffer is the landscape
// screen turned 180 degrees (Seeed's dashboard does the same with mirror_x).
void convert_frame(uint8_t *mono)
{
    for (int fy = 0; fy < kPanelH; fy++) {
        uint8_t *row = mono + fy * kMonoStride;
        const int dy = kPanelH - 1 - fy;
        for (int bx = 0; bx < kMonoStride; bx++) {
            uint8_t bits = 0;
            for (int bit = 0; bit < 8; bit++) {
                const int fx = bx * 8 + bit;
                const int dx = kPanelW - 1 - fx;
                int lx = 0, ly = 0;
                landscape_to_logical(dx, dy, lx, ly);
                if (white_at(lx, ly, fx, fy)) {
                    bits |= static_cast<uint8_t>(0x80 >> bit);
                }
            }
            row[bx] = bits;
        }
    }
}

void flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px_map)
{
    (void)area;
    (void)px_map;
    // Direct mode: the whole frame is in s_draw_buf. Convert once per frame.
    if (lv_display_flush_is_last(disp)) {
        xSemaphoreTake(s_frame_mutex, portMAX_DELAY);
        convert_frame(s_pending);
        xSemaphoreGive(s_frame_mutex);
        s_last_frame_us = now_us();
        xTaskNotifyGive(s_refresh_task);
    }
    lv_display_flush_ready(disp);
}

// Wait until the frame is worth sending: the finger is up (so the tap's
// result is in it) and LVGL has stopped drawing for a moment.
void wait_for_settled_frame()
{
    const int64_t start = now_us();
    while (true) {
        const int64_t now = now_us();
        if (s_touch_down) {
            if (now - start < kMaxHoldUs) {
                vTaskDelay(kTouchPoll);
                continue;
            }
        } else if (now - s_touch_up_us < kAfterLiftUs) {
            vTaskDelay(kTouchPoll);
            continue;
        }
        if (now - s_last_frame_us >= kSettleUs || now - start >= kMaxSettleUs) {
            return;
        }
        vTaskDelay(kTouchPoll);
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
        wait_for_settled_frame();

        xSemaphoreTake(s_frame_mutex, portMAX_DELAY);
        ulTaskNotifyTake(pdTRUE, 0);  // this copy covers every frame so far
        memcpy(s_sending, s_pending, kMonoBytes);
        xSemaphoreGive(s_frame_mutex);

        const bool full = s_full_requested.exchange(false) || !have_panel_frame ||
                          partial_count >= kFullRefreshEvery;
        if (!full && memcmp(s_sending, s_on_panel, kMonoBytes) == 0) {
            continue;  // nothing visible changed
        }
        if (bsp_spi_lock(pdMS_TO_TICKS(10000)) != ESP_OK) {
            ESP_LOGW(kTag, "SPI bus busy; frame skipped");
            s_full_requested = true;
            continue;
        }
        const esp_err_t err = seeed_epaper_panel_refresh_area(
            panel, &whole, s_sending, kMonoStride, SEEED_EPAPER_PIXEL_FORMAT_MONO1_MSB,
            full ? SEEED_EPAPER_REFRESH_FULL : SEEED_EPAPER_REFRESH_PARTIAL);
        bsp_spi_unlock();
        if (err != ESP_OK) {
            ESP_LOGE(kTag, "refresh failed: %s; next one is full", esp_err_to_name(err));
            s_full_requested = true;
            continue;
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

void touch_task(void *)
{
    TickType_t next = xTaskGetTickCount();
    while (true) {
        vTaskDelayUntil(&next, kTouchPoll);
        if (s_touch_suspended) {
            continue;
        }
        GTPoint point = {};
        const int8_t count = s_touch.read_points(&point, 1);
        if (count == GT911::kNoUpdate) {
            continue;  // no new report is not a release
        }
        if (count > 0) {
            int lx = 0, ly = 0;
            touch_to_logical(point.x, point.y, lx, ly);
            portENTER_CRITICAL(&s_touch_mux);
            s_touch_point = {static_cast<int32_t>(lx), static_cast<int32_t>(ly)};
            if (!s_touch_down) {
                s_tap_pending = true;
                s_tap_point = s_touch_point;
            }
            portEXIT_CRITICAL(&s_touch_mux);
            s_touch_down = true;
            s_last_touch_us = now_us();
        } else if (s_touch_down) {  // count == 0 (released) or a read error
            s_touch_down = false;
            s_touch_up_us = now_us();
        }
    }
}

void touch_read_cb(lv_indev_t *, lv_indev_data_t *data)
{
    portENTER_CRITICAL(&s_touch_mux);
    if (s_tap_pending) {
        // A press LVGL hasn't seen: report it once, even if it already ended.
        s_tap_pending = false;
        data->point = s_tap_point;
        data->state = LV_INDEV_STATE_PRESSED;
    } else {
        data->point = s_touch_point;
        data->state = s_touch_down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
    }
    portEXIT_CRITICAL(&s_touch_mux);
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

esp_err_t touch_start()
{
    ESP_RETURN_ON_ERROR(bsp_touch_power(true), kTag, "touch power");
    vTaskDelay(pdMS_TO_TICKS(250));  // as Seeed's dashboard
    if (!s_touch.begin(BSP_PIN_TOUCH_INT, BSP_PIN_TOUCH_RST, kPanelW, kPanelH,
                       bsp_i2c_touch_bus())) {
        return ESP_FAIL;
    }
    ESP_LOGI(kTag, "GT911 ready at 0x%02X", s_touch.address());
    return xTaskCreatePinnedToCore(touch_task, "touch", 4096, nullptr, 6, nullptr, 0) == pdPASS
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

    ESP_RETURN_ON_FALSE(xTaskCreatePinnedToCore(refresh_task, "epd_refresh", 4096, nullptr, 4,
                                                &s_refresh_task, 0) == pdPASS,
                        ESP_ERR_NO_MEM, kTag, "refresh task");
    esp_err_t err = touch_start();
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "touch not available: %s", esp_err_to_name(err));
    }
    ESP_RETURN_ON_FALSE(xTaskCreatePinnedToCore(lvgl_task, "lvgl", 8192, nullptr, 3, nullptr, 1) ==
                            pdPASS,
                        ESP_ERR_NO_MEM, kTag, "LVGL task");
    ESP_LOGI(kTag, "LVGL %dx%d started", s_width, s_height);
    return ESP_OK;
}

extern "C" void ui_display_request_full_refresh(void) { s_full_requested = true; }

extern "C" void ui_display_suspend_touch(void) { s_touch_suspended = true; }

extern "C" void ui_lock(void) { lv_lock(); }

extern "C" void ui_unlock(void) { lv_unlock(); }

extern "C" int64_t ui_display_last_touch_us(void) { return s_last_touch_us; }
