// Tilt-driven aquarium, version 1: hardware setup and the main loop.
// The water, fish, and drawing are in aquarium.cpp.
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/spi_master.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "aquarium.h"
#include "art.h"
#include "board.h"

static const char *TAG = "aquarium";

static const int PIXEL_SCALE = LCD_W / ART_W;    // each art pixel is 2x2 on the screen
static_assert(ART_W * (LCD_W / ART_W) == LCD_W && ART_H * (LCD_W / ART_W) == LCD_H,
              "art size must scale up to exactly fill the screen");

// ---- Screen ----
static esp_lcd_panel_handle_t s_panel;
static SemaphoreHandle_t s_frame_sent;
static uint16_t *s_art;     // one frame in art pixels
static uint16_t *s_screen;  // the same frame scaled up, ready to send

static bool IRAM_ATTR on_frame_sent(esp_lcd_panel_io_handle_t, esp_lcd_panel_io_event_data_t *, void *)
{
    BaseType_t woke = pdFALSE;
    xSemaphoreGiveFromISR(s_frame_sent, &woke);
    return woke == pdTRUE;
}

static esp_err_t screen_init(void)
{
    s_frame_sent = xSemaphoreCreateBinary();

    spi_bus_config_t bus = {};
    bus.sclk_io_num = PIN_LCD_SCLK;
    bus.mosi_io_num = PIN_LCD_MOSI;
    bus.miso_io_num = GPIO_NUM_NC;
    bus.quadwp_io_num = GPIO_NUM_NC;
    bus.quadhd_io_num = GPIO_NUM_NC;
    bus.max_transfer_sz = LCD_W * LCD_H * sizeof(uint16_t);
    ESP_RETURN_ON_ERROR(spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO), TAG, "SPI bus");

    esp_lcd_panel_io_spi_config_t io_cfg = {};
    io_cfg.dc_gpio_num = (gpio_num_t)PIN_LCD_DC;
    io_cfg.cs_gpio_num = (gpio_num_t)PIN_LCD_CS;
    io_cfg.pclk_hz = 40 * 1000 * 1000;
    io_cfg.lcd_cmd_bits = 8;
    io_cfg.lcd_param_bits = 8;
    io_cfg.spi_mode = 0;
    io_cfg.trans_queue_depth = 10;
    io_cfg.on_color_trans_done = on_frame_sent;
    esp_lcd_panel_io_handle_t io;
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)SPI2_HOST, &io_cfg, &io),
                        TAG, "panel IO");

    esp_lcd_panel_dev_config_t panel_cfg = {};
    panel_cfg.reset_gpio_num = (gpio_num_t)PIN_LCD_RST;
    panel_cfg.rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB;
    panel_cfg.bits_per_pixel = 16;
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_st7789(io, &panel_cfg, &s_panel), TAG, "ST7789");

    esp_lcd_panel_reset(s_panel);
    esp_lcd_panel_init(s_panel);
    esp_lcd_panel_mirror(s_panel, LCD_MIRROR_X, LCD_MIRROR_Y);
    esp_lcd_panel_set_gap(s_panel, LCD_GAP_X, LCD_GAP_Y);
    esp_lcd_panel_invert_color(s_panel, true);
    esp_lcd_panel_disp_on_off(s_panel, true);

    s_art = (uint16_t *)heap_caps_malloc(ART_W * ART_H * sizeof(uint16_t), MALLOC_CAP_INTERNAL);
    s_screen = (uint16_t *)heap_caps_malloc(LCD_W * LCD_H * sizeof(uint16_t),
                                            MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    ESP_RETURN_ON_FALSE(s_art && s_screen, ESP_ERR_NO_MEM, TAG, "frame memory");
    return ESP_OK;
}

static void screen_show(const uint16_t *art)
{
    // Scale up, and swap each pixel's two bytes into the order the screen expects.
    for (int y = 0; y < ART_H; y++) {
        uint16_t *row = s_screen + y * PIXEL_SCALE * LCD_W;
        const uint16_t *from = art + y * ART_W;
        uint16_t *to = row;
        for (int x = 0; x < ART_W; x++) {
            const uint16_t px = __builtin_bswap16(from[x]);
            for (int i = 0; i < PIXEL_SCALE; i++) *to++ = px;
        }
        for (int i = 1; i < PIXEL_SCALE; i++) {
            memcpy(row + i * LCD_W, row, LCD_W * sizeof(uint16_t));
        }
    }
    esp_lcd_panel_draw_bitmap(s_panel, 0, 0, LCD_W, LCD_H, s_screen);
    xSemaphoreTake(s_frame_sent, pdMS_TO_TICKS(200));
}

// ---- Motion sensor (QMI8658). Register values follow ocellus's imu.cpp. ----
static i2c_master_dev_handle_t s_imu;
static const float COUNTS_PER_G = 8192.0f;       // at +/-4 g
static const float COUNTS_PER_DPS = 64.0f;       // at +/-512 degrees per second

static esp_err_t imu_write(uint8_t reg, uint8_t value)
{
    const uint8_t data[2] = {reg, value};
    return i2c_master_transmit(s_imu, data, sizeof(data), 50);
}

static esp_err_t imu_read(uint8_t reg, uint8_t *data, size_t len)
{
    return i2c_master_transmit_receive(s_imu, &reg, 1, data, len, 50);
}

static bool imu_init(void)
{
    i2c_master_bus_config_t bus_cfg = {};
    bus_cfg.i2c_port = I2C_NUM_0;
    bus_cfg.sda_io_num = (gpio_num_t)PIN_I2C_SDA;
    bus_cfg.scl_io_num = (gpio_num_t)PIN_I2C_SCL;
    bus_cfg.clk_source = I2C_CLK_SRC_DEFAULT;
    bus_cfg.glitch_ignore_cnt = 7;
    bus_cfg.flags.enable_internal_pullup = true;
    i2c_master_bus_handle_t bus;
    if (i2c_new_master_bus(&bus_cfg, &bus) != ESP_OK) return false;

    bool found = false;
    const uint16_t addresses[] = {0x6B, 0x6A};
    for (uint16_t address : addresses) {
        i2c_device_config_t dev_cfg = {};
        dev_cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
        dev_cfg.device_address = address;
        dev_cfg.scl_speed_hz = 400000;
        if (i2c_master_bus_add_device(bus, &dev_cfg, &s_imu) != ESP_OK) continue;
        uint8_t who = 0;
        if (imu_read(0x00, &who, 1) == ESP_OK && who == 0x05) {
            ESP_LOGI(TAG, "motion sensor found at 0x%02X", address);
            found = true;
            break;
        }
        i2c_master_bus_rm_device(s_imu);
    }
    if (!found) return false;

    imu_write(0x60, 0xB0);      // soft reset, since a chip reset doesn't reach the sensor
    for (int i = 0; i < 40; i++) {
        uint8_t done = 0;
        if (imu_read(0x4D, &done, 1) == ESP_OK && done == 0x80) break;
        vTaskDelay(pdMS_TO_TICKS(5));
    }
    imu_write(0x02, 0x40);      // auto-increment addresses, little-endian
    imu_write(0x03, 0x16);      // accelerometer: +/-4 g, 125 Hz
    imu_write(0x04, 0x53);      // gyroscope: +/-512 dps, about 112 Hz
    imu_write(0x08, 0x03);      // turn both on
    vTaskDelay(pdMS_TO_TICKS(30));
    return true;
}

// Reads gravity in the sensor's own directions, in g, and spin in radians per second.
static bool imu_read_motion(float *ax, float *ay, float *az, float *spin)
{
    uint8_t b[12];
    if (imu_read(0x35, b, sizeof(b)) != ESP_OK) return false;
    const auto word = [&](int i) { return (float)(int16_t)(b[i] | (b[i + 1] << 8)); };
    // At rest an accelerometer reads upward, so flip it to point the way gravity pulls.
    *ax = -word(0) / COUNTS_PER_G;
    *ay = -word(2) / COUNTS_PER_G;
    *az = -word(4) / COUNTS_PER_G;
    *spin = word(10) / COUNTS_PER_DPS * ((float)M_PI / 180.0f);
    return true;
}

// The 8 ways the sensor could be turned relative to the screen.
struct AxisMap { bool swap; float sign_x, sign_y; };
static const AxisMap AXIS_MAPS[8] = {
    {false,  1,  1}, {false, -1,  1}, {false,  1, -1}, {false, -1, -1},
    {true,   1,  1}, {true,  -1,  1}, {true,   1, -1}, {true,  -1, -1},
};

// ---- Main loop ----
extern "C" void app_main(void)
{
#if PIN_POWER_HOLD >= 0
    gpio_set_direction((gpio_num_t)PIN_POWER_HOLD, GPIO_MODE_OUTPUT);
    gpio_set_level((gpio_num_t)PIN_POWER_HOLD, 1);
#endif
    gpio_set_direction((gpio_num_t)PIN_LCD_BL, GPIO_MODE_OUTPUT);
    gpio_set_level((gpio_num_t)PIN_LCD_BL, !LCD_BL_ON);
    gpio_set_direction((gpio_num_t)PIN_BOOT_BUTTON, GPIO_MODE_INPUT);
    gpio_set_pull_mode((gpio_num_t)PIN_BOOT_BUTTON, GPIO_PULLUP_ONLY);

    ESP_ERROR_CHECK(screen_init());
    aquarium_init(ART_W, ART_H, esp_random());
    aquarium_render(s_art);
    screen_show(s_art);
    gpio_set_level((gpio_num_t)PIN_LCD_BL, LCD_BL_ON);   // first frame is ready, so no flash of noise

    const bool have_imu = imu_init();
    if (!have_imu) {
        ESP_LOGW(TAG, "no motion sensor found: running a demo tilt so you can still check the screen");
    }
    ESP_LOGI(TAG, "%s ready, axis map %d", BOARD_NAME, IMU_AXIS_MAP);

    int axis_map = IMU_AXIS_MAP;
    bool button_was_down = false;
    int64_t last_us = esp_timer_get_time();
    int64_t last_log_us = last_us;
    float gx = 0.0f, gy = 1.0f;
    int frames = 0;

    while (true) {
        const int64_t now_us = esp_timer_get_time();
        const float dt = (now_us - last_us) * 1.0e-6f;
        last_us = now_us;

        // BOOT button: try the next sensor direction.
        const bool button_down = gpio_get_level((gpio_num_t)PIN_BOOT_BUTTON) == 0;
        if (button_down && !button_was_down) {
            axis_map = (axis_map + 1) % 8;
            ESP_LOGI(TAG, "axis map %d (when it looks right, set IMU_AXIS_MAP to this in board.h)", axis_map);
        }
        button_was_down = button_down;

        float ax, ay, az, spin = 0.0f;
        if (have_imu && imu_read_motion(&ax, &ay, &az, &spin)) {
            const AxisMap &m = AXIS_MAPS[axis_map];
            const float want_x = m.sign_x * (m.swap ? ay : ax);
            const float want_y = m.sign_y * (m.swap ? ax : ay);
            // Light smoothing takes out sensor jitter without adding visible lag.
            const float blend_in = 1.0f - expf(-dt / 0.03f);
            gx += (want_x - gx) * blend_in;
            gy += (want_y - gy) * blend_in;
        } else if (!have_imu) {
            const float t = now_us * 1.0e-6f;
            gx = 0.8f * sinf(t * 1.2f);
            gy = sqrtf(1.0f - gx * gx);
        }

        aquarium_step(gx, gy, spin, dt);
        aquarium_render(s_art);
        screen_show(s_art);

        frames++;
        if (now_us - last_log_us > 1000000) {
            float fish_x, fish_y;
            aquarium_fish_position(&fish_x, &fish_y);
            ESP_LOGI(TAG, "%d fps | gravity x %+.2f y %+.2f | fish at %.0f, %.0f of %dx%d",
                     frames, gx, gy, fish_x, fish_y, ART_W, ART_H);
            frames = 0;
            last_log_us = now_us;
        }
        vTaskDelay(1);   // let the system's background tasks run
    }
}
