#include "telegram/telegram_avatar.h"

#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp32s3/rom/tjpgd.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"
#include "telegram/telegram_media_dc.h"
#include "telegram/tl_codec.h"

#define AVATAR_CACHE_CAPACITY 16
#define AVATAR_QUEUE_CAPACITY 16
#define AVATAR_DOWNLOAD_LIMIT (128 * 1024)

#define TL_UPLOAD_GET_FILE 0xbe5335beU
#define TL_INPUT_PEER_PHOTO_FILE_LOCATION 0x37257e99U
#define TL_INPUT_PEER_USER 0xdde8a54cU
#define TL_INPUT_PEER_CHAT 0x35a95cb9U
#define TL_INPUT_PEER_CHANNEL 0x27bcbbfcU
#define TL_UPLOAD_FILE 0x096a18d5U
#define TL_UPLOAD_FILE_CDN_REDIRECT 0xf18cda44U

typedef struct {
    bool used;
    telegram_peer_type_t type;
    int64_t peer_id;
    int64_t photo_id;
    uint32_t touched;
    bool hit_logged;
    uint16_t *pixels;
} avatar_cache_entry_t;

typedef struct {
    telegram_dialog_t dialog;
} avatar_request_t;

typedef struct {
    const uint8_t *jpeg;
    size_t jpeg_length;
    size_t offset;
    uint8_t *rgb;
    unsigned width;
    unsigned height;
} jpeg_context_t;

static const char *TAG = "AVATAR";
static avatar_cache_entry_t s_cache[AVATAR_CACHE_CAPACITY];
static avatar_request_t s_queue[AVATAR_QUEUE_CAPACITY];
static uint8_t s_queue_head, s_queue_count;
static uint32_t s_clock, s_revision;
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;

static bool same_photo(const avatar_cache_entry_t *entry, const telegram_dialog_t *dialog)
{
    return entry->used && entry->type == dialog->type && entry->peer_id == dialog->id &&
           entry->photo_id == dialog->photo_id;
}

static bool queued(const telegram_dialog_t *dialog)
{
    for (uint8_t index = 0; index < s_queue_count; ++index) {
        const avatar_request_t *request = &s_queue[(s_queue_head + index) % AVATAR_QUEUE_CAPACITY];
        if (request->dialog.type == dialog->type && request->dialog.id == dialog->id &&
            request->dialog.photo_id == dialog->photo_id) return true;
    }
    return false;
}

void telegram_avatar_init(void)
{
    portENTER_CRITICAL(&s_lock);
    memset(s_cache, 0, sizeof(s_cache));
    s_queue_head = 0;
    s_queue_count = 0;
    s_clock = 0;
    s_revision = 1;
    portEXIT_CRITICAL(&s_lock);
}

void telegram_avatar_request(const telegram_dialog_t *dialog)
{
    if (!dialog || !dialog->has_photo || !dialog->photo_id || dialog->photo_dc_id <= 0) return;
    bool added = false;
    portENTER_CRITICAL(&s_lock);
    bool cached = false;
    for (int index = 0; index < AVATAR_CACHE_CAPACITY; ++index)
        if (same_photo(&s_cache[index], dialog)) { cached = true; break; }
    if (!cached && !queued(dialog) && s_queue_count < AVATAR_QUEUE_CAPACITY) {
        uint8_t tail = (s_queue_head + s_queue_count) % AVATAR_QUEUE_CAPACITY;
        s_queue[tail].dialog = *dialog;
        ++s_queue_count;
        added = true;
    }
    portEXIT_CRITICAL(&s_lock);
    if (added) ESP_LOGI(TAG, "cache miss peer=%d:%" PRId64 " dc=%" PRId32,
                        dialog->type, dialog->id, dialog->photo_dc_id);
}

const uint16_t *telegram_avatar_get(const telegram_dialog_t *dialog)
{
    if (!dialog || !dialog->has_photo) return NULL;
    const uint16_t *pixels = NULL;
    bool log_hit = false;
    portENTER_CRITICAL(&s_lock);
    for (int index = 0; index < AVATAR_CACHE_CAPACITY; ++index) {
        if (same_photo(&s_cache[index], dialog)) {
            s_cache[index].touched = ++s_clock;
            pixels = s_cache[index].pixels;
            if (!s_cache[index].hit_logged) {
                s_cache[index].hit_logged = true;
                log_hit = true;
            }
            break;
        }
    }
    portEXIT_CRITICAL(&s_lock);
    if (log_hit) ESP_LOGI(TAG, "cache hit peer=%d:%" PRId64, dialog->type, dialog->id);
    return pixels;
}

bool telegram_avatar_has_pending(void)
{
    portENTER_CRITICAL(&s_lock);
    bool pending = s_queue_count != 0;
    portEXIT_CRITICAL(&s_lock);
    return pending;
}

uint32_t telegram_avatar_revision(void)
{
    portENTER_CRITICAL(&s_lock);
    uint32_t revision = s_revision;
    portEXIT_CRITICAL(&s_lock);
    return revision;
}

static void put_input_peer(tl_writer_t *writer, const telegram_dialog_t *dialog)
{
    if (dialog->type == TELEGRAM_PEER_USER) {
        tl_put_u32(writer, TL_INPUT_PEER_USER);
        tl_put_u64(writer, (uint64_t)dialog->id);
        tl_put_u64(writer, (uint64_t)dialog->access_hash);
    } else if (dialog->type == TELEGRAM_PEER_CHAT) {
        tl_put_u32(writer, TL_INPUT_PEER_CHAT);
        tl_put_u64(writer, (uint64_t)dialog->id);
    } else {
        tl_put_u32(writer, TL_INPUT_PEER_CHANNEL);
        tl_put_u64(writer, (uint64_t)dialog->id);
        tl_put_u64(writer, (uint64_t)dialog->access_hash);
    }
}

static bool download_photo(const telegram_dialog_t *dialog, uint8_t **jpeg, size_t *jpeg_length)
{
    if (telegram_media_dc_open(dialog->photo_dc_id) != ESP_OK) return false;
    uint8_t request[64];
    tl_writer_t writer;
    tl_writer_init(&writer, request, sizeof(request));
    tl_put_u32(&writer, TL_UPLOAD_GET_FILE);
    tl_put_u32(&writer, 0); /* precise=false, cdn_supported=false */
    tl_put_u32(&writer, TL_INPUT_PEER_PHOTO_FILE_LOCATION);
    tl_put_u32(&writer, 0); /* big=false */
    put_input_peer(&writer, dialog);
    tl_put_u64(&writer, (uint64_t)dialog->photo_id);
    tl_put_u64(&writer, 0);
    tl_put_u32(&writer, AVATAR_DOWNLOAD_LIMIT);
    if (writer.failed) return false;

    uint8_t *reply = heap_caps_malloc(AVATAR_DOWNLOAD_LIMIT + 64,
                                      MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!reply) return false;
    size_t reply_length = 0;
    telegram_rpc_error_t error = {0};
    esp_err_t result = telegram_media_dc_rpc("upload.getFile", request, writer.length,
                                             reply, AVATAR_DOWNLOAD_LIMIT + 64,
                                             &reply_length, &error);
    if (result != ESP_OK) {
        ESP_LOGW(TAG, "upload.getFile failed peer=%d:%" PRId64 " error=%s",
                 dialog->type, dialog->id, error.message);
        free(reply);
        return false;
    }
    tl_reader_t reader;
    tl_reader_init(&reader, reply, reply_length);
    uint32_t constructor = tl_get_u32(&reader);
    if (constructor == TL_UPLOAD_FILE_CDN_REDIRECT) {
        ESP_LOGW(TAG, "upload.fileCdnRedirect peer=%d:%" PRId64, dialog->type, dialog->id);
        free(reply);
        return false;
    }
    if (constructor != TL_UPLOAD_FILE) {
        ESP_LOGW(TAG, "unexpected upload.getFile constructor=0x%08" PRIx32, constructor);
        free(reply);
        return false;
    }
    (void)tl_get_u32(&reader); /* storage.FileType constructor */
    (void)tl_get_u32(&reader); /* mtime */
    const uint8_t *bytes = NULL;
    size_t bytes_length = 0;
    if (!tl_get_bytes(&reader, &bytes, &bytes_length) || !bytes_length) {
        free(reply);
        return false;
    }
    *jpeg = heap_caps_malloc(bytes_length, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!*jpeg) { free(reply); return false; }
    memcpy(*jpeg, bytes, bytes_length);
    *jpeg_length = bytes_length;
    ESP_LOGI(TAG, "upload.getFile bytes=%u", (unsigned)bytes_length);
    free(reply);
    return true;
}

static UINT jpeg_input(JDEC *decoder, BYTE *buffer, UINT count)
{
    jpeg_context_t *context = decoder->device;
    size_t available = context->jpeg_length - context->offset;
    if (count > available) count = (UINT)available;
    if (buffer && count) memcpy(buffer, context->jpeg + context->offset, count);
    context->offset += count;
    return count;
}

static UINT jpeg_output(JDEC *decoder, void *bitmap, JRECT *rectangle)
{
    jpeg_context_t *context = decoder->device;
    unsigned block_width = rectangle->right - rectangle->left + 1;
    unsigned block_height = rectangle->bottom - rectangle->top + 1;
    const uint8_t *source = bitmap;
    if (rectangle->right >= context->width || rectangle->bottom >= context->height) return 0;
    for (unsigned row = 0; row < block_height; ++row) {
        size_t destination = ((size_t)(rectangle->top + row) * context->width + rectangle->left) * 3;
        memcpy(context->rgb + destination, source + (size_t)row * block_width * 3,
               (size_t)block_width * 3);
    }
    return 1;
}

static bool decode_avatar(const uint8_t *jpeg, size_t jpeg_length, uint16_t *pixels)
{
    JDEC decoder;
    jpeg_context_t context = {.jpeg = jpeg, .jpeg_length = jpeg_length};
    void *work = heap_caps_malloc(8192, MALLOC_CAP_8BIT);
    if (!work) return false;
    JRESULT result = jd_prepare(&decoder, jpeg_input, work, 8192, &context);
    if (result != JDR_OK) {
        ESP_LOGW(TAG, "JPEG prepare failed=%d", result);
        free(work);
        return false;
    }
    BYTE scale = 0;
    unsigned largest = decoder.width > decoder.height ? decoder.width : decoder.height;
    while (scale < 3 && (largest >> scale) > 128) ++scale;
    context.width = (decoder.width + (1U << scale) - 1) >> scale;
    context.height = (decoder.height + (1U << scale) - 1) >> scale;
    size_t rgb_length = (size_t)context.width * context.height * 3;
    context.rgb = heap_caps_malloc(rgb_length, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!context.rgb) { free(work); return false; }
    result = jd_decomp(&decoder, jpeg_output, scale);
    if (result != JDR_OK) {
        ESP_LOGW(TAG, "JPEG decode failed=%d", result);
        free(context.rgb); free(work); return false;
    }
    unsigned side = context.width < context.height ? context.width : context.height;
    unsigned left = (context.width - side) / 2;
    unsigned top = (context.height - side) / 2;
    for (unsigned y = 0; y < TELEGRAM_AVATAR_SIZE; ++y) {
        unsigned source_y = top + (y * side) / TELEGRAM_AVATAR_SIZE;
        for (unsigned x = 0; x < TELEGRAM_AVATAR_SIZE; ++x) {
            unsigned source_x = left + (x * side) / TELEGRAM_AVATAR_SIZE;
            const uint8_t *rgb = context.rgb + ((size_t)source_y * context.width + source_x) * 3;
            pixels[y * TELEGRAM_AVATAR_SIZE + x] =
                (uint16_t)(((rgb[0] & 0xf8) << 8) | ((rgb[1] & 0xfc) << 3) | (rgb[2] >> 3));
        }
    }
    free(context.rgb);
    free(work);
    ESP_LOGI(TAG, "decoded 32x32");
    return true;
}

static void cache_store(const telegram_dialog_t *dialog, const uint16_t *pixels)
{
    int slot = -1;
    uint32_t oldest = UINT32_MAX;
    portENTER_CRITICAL(&s_lock);
    for (int index = 0; index < AVATAR_CACHE_CAPACITY; ++index) {
        if (same_photo(&s_cache[index], dialog)) { slot = index; break; }
        if (!s_cache[index].used) { slot = index; break; }
        if (s_cache[index].touched < oldest) { oldest = s_cache[index].touched; slot = index; }
    }
    bool evicted = s_cache[slot].used && !same_photo(&s_cache[slot], dialog);
    uint16_t *destination = s_cache[slot].pixels;
    portEXIT_CRITICAL(&s_lock);
    if (!destination)
        destination = heap_caps_malloc(TELEGRAM_AVATAR_SIZE * TELEGRAM_AVATAR_SIZE * sizeof(uint16_t),
                                       MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!destination) return;
    memcpy(destination, pixels, TELEGRAM_AVATAR_SIZE * TELEGRAM_AVATAR_SIZE * sizeof(uint16_t));
    portENTER_CRITICAL(&s_lock);
    s_cache[slot] = (avatar_cache_entry_t){
        .used = true, .type = dialog->type, .peer_id = dialog->id,
        .photo_id = dialog->photo_id, .touched = ++s_clock, .pixels = destination,
    };
    ++s_revision;
    portEXIT_CRITICAL(&s_lock);
    if (evicted) ESP_LOGI(TAG, "evicted");
}

void telegram_avatar_process_one(void)
{
    telegram_dialog_t dialog = {0};
    portENTER_CRITICAL(&s_lock);
    if (s_queue_count) {
        dialog = s_queue[s_queue_head].dialog;
        s_queue_head = (s_queue_head + 1) % AVATAR_QUEUE_CAPACITY;
        --s_queue_count;
    }
    portEXIT_CRITICAL(&s_lock);
    if (!dialog.has_photo) return;
    ESP_LOGI(TAG, "request peer=%d:%" PRId64 " dc=%" PRId32,
             dialog.type, dialog.id, dialog.photo_dc_id);
    uint8_t *jpeg = NULL;
    size_t jpeg_length = 0;
    uint16_t *pixels = heap_caps_malloc(TELEGRAM_AVATAR_SIZE * TELEGRAM_AVATAR_SIZE * sizeof(uint16_t),
                                        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (pixels && download_photo(&dialog, &jpeg, &jpeg_length) &&
        decode_avatar(jpeg, jpeg_length, pixels)) cache_store(&dialog, pixels);
    free(jpeg);
    free(pixels);
}
