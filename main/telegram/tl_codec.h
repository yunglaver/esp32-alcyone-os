#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct { uint8_t *data; size_t length, capacity; bool failed; } tl_writer_t;
typedef struct { const uint8_t *data; size_t length, offset; bool failed; } tl_reader_t;

void tl_writer_init(tl_writer_t *w, uint8_t *data, size_t capacity);
void tl_put_u32(tl_writer_t *w, uint32_t value);
void tl_put_u64(tl_writer_t *w, uint64_t value);
void tl_put_raw(tl_writer_t *w, const void *data, size_t length);
void tl_put_bytes(tl_writer_t *w, const void *data, size_t length);
void tl_put_string(tl_writer_t *w, const char *text);

void tl_reader_init(tl_reader_t *r, const uint8_t *data, size_t length);
uint32_t tl_get_u32(tl_reader_t *r);
uint64_t tl_get_u64(tl_reader_t *r);
bool tl_get_raw(tl_reader_t *r, void *out, size_t length);
bool tl_get_bytes(tl_reader_t *r, const uint8_t **data, size_t *length);
bool tl_get_string(tl_reader_t *r, char *out, size_t capacity);
