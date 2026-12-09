#include "telegram/tl_codec.h"

#include <string.h>

static void put_byte(tl_writer_t *w, uint8_t value)
{
    if (w->length >= w->capacity) { w->failed = true; return; }
    w->data[w->length++] = value;
}

void tl_writer_init(tl_writer_t *w, uint8_t *data, size_t capacity)
{ *w = (tl_writer_t){.data = data, .capacity = capacity}; }

void tl_put_raw(tl_writer_t *w, const void *data, size_t length)
{
    if (w->failed || length > w->capacity - w->length) { w->failed = true; return; }
    memcpy(w->data + w->length, data, length); w->length += length;
}

void tl_put_u32(tl_writer_t *w, uint32_t value)
{
    uint8_t b[4] = {value, value >> 8, value >> 16, value >> 24}; tl_put_raw(w, b, 4);
}

void tl_put_u64(tl_writer_t *w, uint64_t value)
{
    tl_put_u32(w, (uint32_t)value); tl_put_u32(w, (uint32_t)(value >> 32));
}

void tl_put_bytes(tl_writer_t *w, const void *data, size_t length)
{
    size_t prefix;
    if (length < 254) { put_byte(w, (uint8_t)length); prefix = 1; }
    else {
        put_byte(w, 254); put_byte(w, length); put_byte(w, length >> 8);
        put_byte(w, length >> 16); prefix = 4;
    }
    tl_put_raw(w, data, length);
    while ((prefix + length) & 3) { put_byte(w, 0); prefix++; }
}

void tl_put_string(tl_writer_t *w, const char *text)
{ tl_put_bytes(w, text, strlen(text)); }

void tl_reader_init(tl_reader_t *r, const uint8_t *data, size_t length)
{ *r = (tl_reader_t){.data = data, .length = length}; }

bool tl_get_raw(tl_reader_t *r, void *out, size_t length)
{
    if (r->failed || length > r->length - r->offset) { r->failed = true; return false; }
    if (out) memcpy(out, r->data + r->offset, length);
    r->offset += length;
    return true;
}

uint32_t tl_get_u32(tl_reader_t *r)
{
    uint8_t b[4] = {0}; if (!tl_get_raw(r, b, 4)) return 0;
    return b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
}

uint64_t tl_get_u64(tl_reader_t *r)
{ uint64_t lo = tl_get_u32(r), hi = tl_get_u32(r); return lo | (hi << 32); }

bool tl_get_bytes(tl_reader_t *r, const uint8_t **data, size_t *length)
{
    if (r->offset >= r->length) { r->failed = true; return false; }
    uint8_t first = r->data[r->offset++]; size_t prefix = 1, count = first;
    if (first == 254) {
        if (r->length - r->offset < 3) { r->failed = true; return false; }
        count = r->data[r->offset] | ((size_t)r->data[r->offset + 1] << 8) |
                ((size_t)r->data[r->offset + 2] << 16);
        r->offset += 3; prefix = 4;
    }
    if (count > r->length - r->offset) { r->failed = true; return false; }
    *data = r->data + r->offset; *length = count; r->offset += count;
    size_t padding = (4 - ((prefix + count) & 3)) & 3;
    return tl_get_raw(r, NULL, padding);
}

bool tl_get_string(tl_reader_t *r, char *out, size_t capacity)
{
    const uint8_t *data; size_t length;
    if (!tl_get_bytes(r, &data, &length) || !capacity) return false;
    size_t copy = length < capacity - 1 ? length : capacity - 1;
    memcpy(out, data, copy); out[copy] = '\0'; return true;
}
