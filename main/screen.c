#include "screen.h"

#include <assert.h>
#include <string.h>
#include "assets/nokia_sans_16.h"
#include "assets/nokia_menu_20.h"
#include "assets/nokia_compact_14.h"

#include "driver/spi_master.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#define LCD_HOST SPI2_HOST
#define LCD_PIN_SCLK 12
#define LCD_PIN_MOSI 11
#define LCD_PIN_RST  10
#define LCD_PIN_DC    9
#define LCD_PIN_CS    8
#define LCD_PIXEL_CLOCK_HZ (80 * 1000 * 1000)
#define BOUNCE_ROWS 20
#define BOUNCE_BYTES (SCREEN_WIDTH * BOUNCE_ROWS * 2)

static const char *TAG = "SCREEN";
static esp_lcd_panel_handle_t s_panel;
static esp_lcd_panel_io_handle_t s_io;
static uint16_t *s_framebuffer;
static uint8_t *s_bounce;
static SemaphoreHandle_t s_dma_done;
static SemaphoreHandle_t s_present_lock;
static bool s_initialized;
static bool s_enabled;

static bool IRAM_ATTR dma_finished(
    esp_lcd_panel_io_handle_t io,
    esp_lcd_panel_io_event_data_t *event,
    void *user_ctx)
{
    (void)io;
    (void)event;
    (void)user_ctx;
    BaseType_t higher_priority_woken = pdFALSE;
    xSemaphoreGiveFromISR(s_dma_done, &higher_priority_woken);
    return higher_priority_woken == pdTRUE;
}

static bool wait_for_dma(void)
{
    return xSemaphoreTake(s_dma_done, pdMS_TO_TICKS(1000)) == pdTRUE;
}

static bool send_strip(int y, int rows)
{
    ESP_ERROR_CHECK(esp_lcd_panel_draw_bitmap(
        s_panel,
        0,
        y,
        SCREEN_WIDTH,
        y + rows,
        s_bounce
    ));
    return wait_for_dma();
}

static void present_framebuffer_locked(void)
{
    if (!s_enabled) {
        return;
    }

    for (int y = 0; y < SCREEN_HEIGHT; y += BOUNCE_ROWS) {
        int rows = BOUNCE_ROWS;
        if (y + rows > SCREEN_HEIGHT) {
            rows = SCREEN_HEIGHT - y;
        }

        size_t bytes = (size_t)SCREEN_WIDTH * rows * sizeof(uint16_t);
        memcpy(
            s_bounce,
            &s_framebuffer[y * SCREEN_WIDTH],
            bytes
        );

        if (!send_strip(y, rows)) {
            ESP_LOGE(TAG, "LCD DMA timeout while presenting framebuffer");
            break;
        }
    }
}

void screen_init(void)
{
    if (s_initialized) {
        return;
    }

    spi_bus_config_t bus_config = {
        .sclk_io_num = LCD_PIN_SCLK,
        .mosi_io_num = LCD_PIN_MOSI,
        .miso_io_num = -1,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = BOUNCE_BYTES + 64,
    };
    ESP_ERROR_CHECK(spi_bus_initialize(LCD_HOST, &bus_config, SPI_DMA_CH_AUTO));

    esp_lcd_panel_io_spi_config_t io_config = {
        .dc_gpio_num = LCD_PIN_DC,
        .cs_gpio_num = LCD_PIN_CS,
        .pclk_hz = LCD_PIXEL_CLOCK_HZ,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
        .spi_mode = 0,
        .trans_queue_depth = 1,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi(
        (esp_lcd_spi_bus_handle_t)LCD_HOST,
        &io_config,
        &s_io
    ));

    esp_lcd_panel_dev_config_t panel_config = {
        .reset_gpio_num = LCD_PIN_RST,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .data_endian = LCD_RGB_DATA_ENDIAN_LITTLE,
        .bits_per_pixel = 16,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_st7789(s_io, &panel_config, &s_panel));

    s_dma_done = xSemaphoreCreateBinary();
    s_present_lock = xSemaphoreCreateMutex();
    assert(s_dma_done != NULL && s_present_lock != NULL);

    esp_lcd_panel_io_callbacks_t callbacks = {
        .on_color_trans_done = dma_finished,
    };
    ESP_ERROR_CHECK(esp_lcd_panel_io_register_event_callbacks(s_io, &callbacks, NULL));

    ESP_ERROR_CHECK(esp_lcd_panel_reset(s_panel));
    esp_rom_delay_us(120000);
    ESP_ERROR_CHECK(esp_lcd_panel_init(s_panel));
    ESP_ERROR_CHECK(esp_lcd_panel_invert_color(s_panel, true));
    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(s_panel, true));

    size_t framebuffer_bytes =
        SCREEN_WIDTH * SCREEN_HEIGHT * sizeof(uint16_t);
    s_framebuffer = heap_caps_malloc(
        framebuffer_bytes,
        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT
    );
    s_bounce = heap_caps_malloc(
        BOUNCE_BYTES,
        MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL
    );
    assert(s_framebuffer != NULL && s_bounce != NULL);

    memset(s_framebuffer, 0, framebuffer_bytes);
    memset(s_bounce, 0, BOUNCE_BYTES);
    s_enabled = true;
    s_initialized = true;
    ESP_LOGI(TAG, "Single-owner ST7789 display ready: 240x320");
}

void screen_clear(uint16_t color)
{
    if (s_framebuffer == NULL) {
        return;
    }

    size_t pixels = SCREEN_WIDTH * SCREEN_HEIGHT;
    for (size_t index = 0; index < pixels; ++index) {
        s_framebuffer[index] = color;
    }
}

void screen_draw_pixel(int x, int y, uint16_t color)
{
    if (s_framebuffer == NULL || x < 0 || y < 0 ||
        x >= SCREEN_WIDTH || y >= SCREEN_HEIGHT) {
        return;
    }
    s_framebuffer[y * SCREEN_WIDTH + x] = color;
}

void screen_draw_rect(int x, int y, int width, int height, uint16_t color)
{
    if (s_framebuffer == NULL || width <= 0 || height <= 0) {
        return;
    }

    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = x + width > SCREEN_WIDTH ? SCREEN_WIDTH : x + width;
    int y1 = y + height > SCREEN_HEIGHT ? SCREEN_HEIGHT : y + height;

    if (x0 >= SCREEN_WIDTH || y0 >= SCREEN_HEIGHT ||
        x1 <= 0 || y1 <= 0 || x0 >= x1 || y0 >= y1) {
        return;
    }

    for (int py = y0; py < y1; ++py) {
        uint16_t *row = &s_framebuffer[py * SCREEN_WIDTH + x0];
        for (int px = x0; px < x1; ++px) {
            *row++ = color;
        }
    }
}

void screen_present(void)
{
    if (!s_initialized) {
        return;
    }
    xSemaphoreTake(s_present_lock, portMAX_DELAY);
    present_framebuffer_locked();
    xSemaphoreGive(s_present_lock);
}

void screen_present_region(
    int x,
    int y,
    int width,
    int height
)
{
    if (!s_initialized || !s_enabled) {
        return;
    }

    if (width <= 0 || height <= 0) {
        return;
    }

    // clipping
    int x0 = x;
    int y0 = y;
    int x1 = x + width;
    int y1 = y + height;

    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;

    if (x1 > SCREEN_WIDTH) {
        x1 = SCREEN_WIDTH;
    }

    if (y1 > SCREEN_HEIGHT) {
        y1 = SCREEN_HEIGHT;
    }

    if (x0 >= x1 || y0 >= y1) {
        return;
    }

    int region_width = x1 - x0;

    /*
     * Bounce-buffer у нас BOUNCE_BYTES.
     * Вычисляем, сколько строк данной ширины
     * одновременно помещается.
     */
    int max_rows =
        BOUNCE_BYTES /
        (region_width * sizeof(uint16_t));

    if (max_rows < 1) {
        max_rows = 1;
    }

    xSemaphoreTake(
        s_present_lock,
        portMAX_DELAY
    );

    for (int current_y = y0;
         current_y < y1;
         current_y += max_rows) {

        int rows = max_rows;

        if (current_y + rows > y1) {
            rows = y1 - current_y;
        }

        /*
         * Копируем строки dirty-region подряд
         * в DMA buffer.
         */
        for (int row = 0; row < rows; ++row) {

            const uint16_t *source =
                &s_framebuffer[
                    (current_y + row) *
                    SCREEN_WIDTH +
                    x0
                ];

            uint16_t *destination =
                (uint16_t *)s_bounce +
                row * region_width;

            memcpy(
                destination,
                source,
                region_width * sizeof(uint16_t)
            );
        }

        ESP_ERROR_CHECK(
            esp_lcd_panel_draw_bitmap(
                s_panel,
                x0,
                current_y,
                x1,
                current_y + rows,
                s_bounce
            )
        );

        if (!wait_for_dma()) {
            ESP_LOGE(
                TAG,
                "LCD DMA timeout while presenting region"
            );

            break;
        }
    }

    xSemaphoreGive(s_present_lock);
}

void screen_present_rgb565_be(
    const uint8_t *framebuffer,
    size_t length
)
{
    const size_t required =
        SCREEN_WIDTH *
        SCREEN_HEIGHT *
        2;

    if (!s_initialized ||
        !s_enabled ||
        framebuffer == NULL ||
        length < required) {
        return;
        }

    xSemaphoreTake(s_present_lock, portMAX_DELAY);

    for (int y = 0;
         y < SCREEN_HEIGHT;
         y += BOUNCE_ROWS) {

        int rows = BOUNCE_ROWS;

        if (y + rows > SCREEN_HEIGHT) {
            rows = SCREEN_HEIGHT - y;
        }

        size_t pixels =
            (size_t)SCREEN_WIDTH * rows;

        const uint8_t *source =
            framebuffer +
            (size_t)y *
            SCREEN_WIDTH *
            2;

        for (size_t pixel = 0;
             pixel < pixels;
             ++pixel) {

            uint16_t color =
                ((uint16_t)source[pixel * 2] << 8) |
                source[pixel * 2 + 1];

            uint16_t swapped =
                ((color & 0x001F) << 11) |
                ( color & 0x07E0) |
                ((color & 0xF800) >> 11);

            s_bounce[pixel * 2] =
                swapped & 0xFF;

            s_bounce[pixel * 2 + 1] =
                swapped >> 8;
             }

        if (!send_strip(y, rows)) {
            ESP_LOGE(
                TAG,
                "LCD DMA timeout while presenting J2ME frame"
            );
            break;
        }
         }

    xSemaphoreGive(s_present_lock);
}

void screen_set_enabled(bool enabled)
{
    if (s_panel == NULL) {
        return;
    }
    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(s_panel, enabled));
    s_enabled = enabled;
}

uint16_t screen_rgb(uint8_t red, uint8_t green, uint8_t blue)
{
    return ((uint16_t)(red & 0xF8) << 8) |
           ((uint16_t)(green & 0xFC) << 3) |
           ((uint16_t)blue >> 3);
}

void screen_draw_image(
    int x,
    int y,
    int width,
    int height,
    const uint16_t *image
)
{
    if (s_framebuffer == NULL || image == NULL) {
        return;
    }

    for (int row = 0; row < height; ++row) {
        memcpy(
            &s_framebuffer[
                (y + row) * SCREEN_WIDTH + x
            ],
            &image[row * width],
            width * sizeof(uint16_t)
        );
    }
}

typedef struct {
    const uint8_t *bitmap;
    const screen_glyph_t *glyphs;
    int glyph_count;
    int height;
} screen_font_data_t;

static screen_font_data_t get_font(screen_font_t font)
{
    switch (font) {
        case SCREEN_FONT_MENU:
            return (screen_font_data_t){menu_font_bitmap, menu_font_glyphs,
                MENU_FONT_GLYPH_COUNT, MENU_FONT_HEIGHT};
        case SCREEN_FONT_COMPACT:
            return (screen_font_data_t){compact_font_bitmap, compact_font_glyphs,
                COMPACT_FONT_GLYPH_COUNT, COMPACT_FONT_HEIGHT};
        case SCREEN_FONT_STANDARD:
        default:
            return (screen_font_data_t){standard_font_bitmap, standard_font_glyphs,
                STANDARD_FONT_GLYPH_COUNT, STANDARD_FONT_HEIGHT};
    }
}

static const screen_glyph_t *find_glyph(
    const screen_font_data_t *font,
    uint32_t codepoint
)
{
    for (int i = 0; i < font->glyph_count; ++i) {
        if (font->glyphs[i].codepoint == codepoint) return &font->glyphs[i];
    }
    return NULL;
}


static uint32_t utf8_next(const char **text)
{
    const uint8_t *s = (const uint8_t *)*text;

    if (s[0] < 0x80) {
        (*text)++;
        return s[0];
    }

    if ((s[0] & 0xE0) == 0xC0) {
        uint32_t codepoint =
            ((uint32_t)(s[0] & 0x1F) << 6) |
            ((uint32_t)(s[1] & 0x3F));

        *text += 2;
        return codepoint;
    }

    if ((s[0] & 0xF0) == 0xE0) {
        uint32_t codepoint =
            ((uint32_t)(s[0] & 0x0F) << 12) |
            ((uint32_t)(s[1] & 0x3F) << 6) |
            ((uint32_t)(s[2] & 0x3F));

        *text += 3;
        return codepoint;
    }

    if ((s[0] & 0xF8) == 0xF0) {
        uint32_t codepoint =
            ((uint32_t)(s[0] & 0x07) << 18) |
            ((uint32_t)(s[1] & 0x3F) << 12) |
            ((uint32_t)(s[2] & 0x3F) << 6) |
            ((uint32_t)(s[3] & 0x3F));

        *text += 4;
        return codepoint;
    }

    (*text)++;
    return '?';
}

static uint16_t blend_rgb565(
    uint16_t background,
    uint16_t foreground,
    uint8_t alpha
)
{
    // alpha: 0..15

    if (alpha == 0) {
        return background;
    }

    if (alpha >= 15) {
        return foreground;
    }

    uint32_t bg_r = (background >> 11) & 0x1F;
    uint32_t bg_g = (background >> 5)  & 0x3F;
    uint32_t bg_b = background & 0x1F;

    uint32_t fg_r = (foreground >> 11) & 0x1F;
    uint32_t fg_g = (foreground >> 5)  & 0x3F;
    uint32_t fg_b = foreground & 0x1F;

    uint32_t inv_alpha = 15 - alpha;

    uint32_t r =
        (bg_r * inv_alpha + fg_r * alpha + 7) / 15;

    uint32_t g =
        (bg_g * inv_alpha + fg_g * alpha + 7) / 15;

    uint32_t b =
        (bg_b * inv_alpha + fg_b * alpha + 7) / 15;

    return (uint16_t)(
        (r << 11) |
        (g << 5) |
        b
    );
}

static void draw_glyph(
    int x,
    int y,
    const screen_font_data_t *font,
    const screen_glyph_t *glyph,
    uint16_t color
)
{
    if (glyph == NULL || s_framebuffer == NULL) {
        return;
    }

    const uint8_t *bitmap =
        &font->bitmap[glyph->bitmap_offset];

    for (int py = 0; py < font->height; ++py) {

        int screen_y = y + py;

        if (screen_y < 0 ||
            screen_y >= SCREEN_HEIGHT) {
            continue;
            }

        for (int px = 0; px < glyph->width; ++px) {

            int screen_x = x + px;

            if (screen_x < 0 ||
                screen_x >= SCREEN_WIDTH) {
                continue;
                }

            // Номер пикселя внутри glyph bitmap
            int pixel_index =
                py * glyph->width + px;

            // Два пикселя лежат в одном byte
            uint8_t packed =
                bitmap[pixel_index / 2];

            uint8_t alpha;

            if ((pixel_index & 1) == 0) {
                // первый пиксель = старшие 4 бита
                alpha = packed >> 4;
            } else {
                // второй пиксель = младшие 4 бита
                alpha = packed & 0x0F;
            }

            if (alpha == 0) {
                continue;
            }

            uint16_t *destination =
                &s_framebuffer[
                    screen_y * SCREEN_WIDTH +
                    screen_x
                ];

            if (alpha == 15) {
                *destination = color;
            } else {
                *destination = blend_rgb565(
                    *destination,
                    color,
                    alpha
                );
            }
        }
    }
}


void screen_draw_text(
    screen_font_t font_id,
    int x,
    int y,
    const char *text,
    uint16_t color
)
{
    if (text == NULL) {
        return;
    }

    const screen_font_data_t font = get_font(font_id);
    int cursor_x = x;

    while (*text != '\0') {

        uint32_t codepoint =
            utf8_next(&text);

        const screen_glyph_t *glyph = find_glyph(&font, codepoint);

        if (glyph == NULL) {
            glyph = find_glyph(&font, '?');
        }

        if (glyph == NULL) {
            continue;
        }

        draw_glyph(
            cursor_x,
            y,
            &font,
            glyph,
            color
        );

        cursor_x += glyph->advance;
    }
}


int screen_text_width(screen_font_t font_id, const char *text)
{
    if (text == NULL) {
        return 0;
    }

    const screen_font_data_t font = get_font(font_id);
    int width = 0;

    while (*text != '\0') {

        uint32_t codepoint =
            utf8_next(&text);

        const screen_glyph_t *glyph = find_glyph(&font, codepoint);

        if (glyph == NULL) {
            glyph = find_glyph(&font, '?');
        }

        if (glyph != NULL) {
            width += glyph->advance;
        }
    }

    return width;
}

void screen_blend_rect(
    int x, int y, int width, int height, uint16_t color, uint8_t alpha
)
{
    if (s_framebuffer == NULL || alpha == 0 || width <= 0 || height <= 0) return;
    if (alpha >= 15) {
        screen_draw_rect(x, y, width, height, color);
        return;
    }
    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = x + width > SCREEN_WIDTH ? SCREEN_WIDTH : x + width;
    int y1 = y + height > SCREEN_HEIGHT ? SCREEN_HEIGHT : y + height;
    for (int py = y0; py < y1; ++py) {
        for (int px = x0; px < x1; ++px) {
            uint16_t *pixel = &s_framebuffer[py * SCREEN_WIDTH + px];
            *pixel = blend_rgb565(*pixel, color, alpha);
        }
    }
}
