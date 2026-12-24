#ifndef WEBSCANREPRO_HEADER_BUFFER_H
#define WEBSCANREPRO_HEADER_BUFFER_H

#include <stddef.h>

typedef struct {
    char *data;
    char *request_alias;
    size_t capacity;
    size_t length;
    int grew;
} header_buffer_t;

int header_buffer_init(header_buffer_t *buffer, size_t capacity);
void header_buffer_destroy(header_buffer_t *buffer);
int header_buffer_append(
    header_buffer_t *buffer, const char *input, size_t length);
void header_buffer_exercise_alias(header_buffer_t *buffer);

#endif
