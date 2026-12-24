/*
 * Owns the dynamically allocated HTTP header storage used by the benchmark.
 *
 * The buffer has two references: `data`, which is the allocation's owner, and
 * `request_alias`, which models another part of the server retaining a raw
 * pointer.  Growth deliberately uses malloc/copy/free instead of realloc so
 * the old allocation is guaranteed to be invalid before the alias is used.
 *
 * In the fixed build, both references are updated after growth.  In the
 * vulnerable build, `request_alias` intentionally remains stale so ASan can
 * report the subsequent use-after-free deterministically.
 */
#include "header_buffer.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * Ensures that the buffer can hold `required` bytes.  Capacity doubles to
 * avoid repeated copies as a request arrives in socket-sized chunks.
 *
 * On success, the old allocation has already been freed and `data` owns the
 * replacement.  The vulnerable compile definition intentionally omits the
 * corresponding update to `request_alias`.
 */
static int reserve(header_buffer_t *buffer, size_t required)
{
    char *new_data;
    size_t new_capacity;

    if (required <= buffer->capacity) {
        return 0;
    }

    new_capacity = buffer->capacity;
    while (new_capacity < required) {
        if (new_capacity > (size_t)-1 / 2) {
            return -1;
        }
        new_capacity *= 2;
    }

    new_data = (char *)malloc(new_capacity);
    if (new_data == NULL) {
        return -1;
    }

    memcpy(new_data, buffer->data, buffer->length);
    free(buffer->data);
    buffer->data = new_data;
    buffer->capacity = new_capacity;
    buffer->grew = 1;

#ifndef WEBSCANREPRO_VULNERABLE
    buffer->request_alias = new_data;
#endif
    return 0;
}

/*
 * Allocates the initial header block and initializes both aliases to the same
 * address.  The returned object must eventually be released by destroy.
 */
int header_buffer_init(header_buffer_t *buffer, size_t capacity)
{
    if (buffer == NULL || capacity == 0) {
        return -1;
    }

    buffer->data = (char *)malloc(capacity);
    if (buffer->data == NULL) {
        return -1;
    }

    buffer->request_alias = buffer->data;
    buffer->capacity = capacity;
    buffer->length = 0;
    buffer->grew = 0;
    buffer->data[0] = '\0';
    return 0;
}

/*
 * Releases only the current owning allocation and clears all bookkeeping.
 * `request_alias` is never separately freed because it is a non-owning alias.
 */
void header_buffer_destroy(header_buffer_t *buffer)
{
    if (buffer != NULL) {
        free(buffer->data);
        buffer->data = NULL;
        buffer->request_alias = NULL;
        buffer->capacity = 0;
        buffer->length = 0;
    }
}

/*
 * Appends incoming request bytes while reserving one extra byte for a
 * terminating NUL.  Overflow is checked before adding the requested length,
 * and reserve performs any required ownership transition.
 */
int header_buffer_append(
    header_buffer_t *buffer, const char *input, size_t length)
{
    if (buffer == NULL || (input == NULL && length != 0)) {
        return -1;
    }
    if (length > (size_t)-1 - buffer->length - 1) {
        return -1;
    }
    if (reserve(buffer, buffer->length + length + 1) != 0) {
        return -1;
    }

    if (length != 0) {
        memcpy(buffer->data + buffer->length, input, length);
    }
    buffer->length += length;
    buffer->data[buffer->length] = '\0';
    return 0;
}

/*
 * Exercises the alias only after a growth operation has occurred.
 *
 * The fixed variant mutates the first header byte through the updated alias.
 * The vulnerable variant emits a marker and performs the same logical write
 * through the freed alias, producing a controlled ASan use-after-free.
 */
void header_buffer_exercise_alias(header_buffer_t *buffer)
{
    if (buffer == NULL || !buffer->grew) {
        return;
    }

#ifdef WEBSCANREPRO_VULNERABLE
    fprintf(stderr, "WEBSCANREPRO_STALE_WRITE after header growth\n");
    fflush(stderr);
    volatile char *stale = buffer->request_alias;
    *stale = (*stale == 'S') ? 'T' : 'S';
#ifdef WEBSCANREPRO_CORE_TRIGGER
    /*
     * An ordinary allocator is allowed to tolerate a freed-buffer write, so a
     * dedicated core target aborts immediately after performing it.  This
     * keeps the dump compact while preserving the exact stale-write stack.
     */
    raise(SIGABRT);
#endif
#else
    buffer->request_alias[0] =
        (buffer->request_alias[0] == 'S') ? 'T' : 'S';
#endif
}
