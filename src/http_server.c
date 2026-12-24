/*
 * Implements the benchmark's deliberately small HTTP server.
 *
 * The server binds to loopback, accepts one connection, accumulates a GET or
 * POST request header in a growable buffer, and returns one bounded response.
 * It rejects oversized headers and bodies before the alias exercise so those
 * cases can verify the server's input limits without triggering the memory
 * defect.
 */
#include "http_server.h"

#include "bench_config.h"
#include "header_buffer.h"
#include "platform.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * Locates the first HTTP header terminator and returns the address immediately
 * after CRLF-CRLF.  NULL means more bytes are needed.
 */
static const char *find_header_end(const char *data, size_t length)
{
    size_t index;

    if (length < 4) {
        return NULL;
    }
    for (index = 0; index + 3 < length; ++index) {
        if (data[index] == '\r' && data[index + 1] == '\n'
            && data[index + 2] == '\r' && data[index + 3] == '\n') {
            return data + index + 4;
        }
    }
    return NULL;
}

/*
 * Parses an unsigned decimal header value.  The parser intentionally accepts
 * only values that end at the line boundary needed by this minimal server.
 */
static int read_decimal(const char *line, const char *name, size_t *value)
{
    const char *position;
    unsigned long parsed;
    char *end;

    position = strstr(line, name);
    if (position == NULL) {
        return -1;
    }
    position += strlen(name);
    while (*position == ' ' || *position == '\t') {
        ++position;
    }
    parsed = strtoul(position, &end, 10);
    if (end == position || (*end != '\r' && *end != '\n')) {
        return -1;
    }
    *value = (size_t)parsed;
    return 0;
}

/* Sends a complete NUL-terminated response through the platform socket layer. */
static int send_response(platform_socket_t client, const char *response)
{
    return platform_send_all(client, response, (int)strlen(response));
}

/*
 * Runs one complete request cycle on `port`.
 *
 * Request bytes are read in 1 KiB chunks, causing larger headers to cross the
 * initial allocation boundary and invoke header growth.  Once headers are
 * complete, the method, header size, and POST body limit are validated.  The
 * accepted path then invokes the alias operation; in the vulnerable target
 * that operation terminates under ASan, while the fixed target returns 200.
 */
int http_server_run_once(uint16_t port)
{
    char receive_buffer[1024];
    header_buffer_t header;
    platform_socket_t listener;
    platform_socket_t client;
    const char *header_end;
    int received;
    size_t header_length;
    size_t content_length = 0;
    int exit_code = 0;

    if (platform_socket_init() != 0) {
        fprintf(stderr, "socket initialization failed\n");
        return 2;
    }
    if (header_buffer_init(
            &header, WEBSCANREPRO_INITIAL_HEADER_CAPACITY) != 0) {
        platform_socket_cleanup();
        fprintf(stderr, "header allocation failed\n");
        return 2;
    }

    listener = platform_listen(port);
    if (listener == PLATFORM_INVALID_SOCKET) {
        header_buffer_destroy(&header);
        platform_socket_cleanup();
        fprintf(stderr, "bind/listen failed on port %u\n", (unsigned)port);
        return 2;
    }

    fprintf(stdout, "WEBSCANREPRO_READY %u\n", (unsigned)port);
    fflush(stdout);
    client = platform_accept(listener);
    platform_close(listener);
    if (client == PLATFORM_INVALID_SOCKET) {
        fprintf(stderr, "accept failed\n");
        exit_code = 2;
        goto cleanup;
    }

    for (;;) {
        received = platform_receive(client, receive_buffer, (int)sizeof(receive_buffer));
        if (received <= 0) {
            fprintf(stderr, "request ended before complete headers\n");
            exit_code = 2;
            break;
        }
        if (header_buffer_append(
                &header, receive_buffer, (size_t)received) != 0) {
            (void)send_response(
                client, "HTTP/1.1 500 Internal Server Error\r\nContent-Length: 0\r\n\r\n");
            exit_code = 2;
            break;
        }

        header_end = find_header_end(header.data, header.length);
        if (header_end == NULL) {
            if (header.length > WEBSCANREPRO_MAX_HEADER_SIZE) {
                (void)send_response(
                    client, "HTTP/1.1 431 Request Header Fields Too Large\r\nContent-Length: 0\r\n\r\n");
                exit_code = 0;
                break;
            }
            continue;
        }

        header_length = (size_t)(header_end - header.data);
        if (header_length > WEBSCANREPRO_MAX_HEADER_SIZE) {
            (void)send_response(
                client, "HTTP/1.1 431 Request Header Fields Too Large\r\nContent-Length: 0\r\n\r\n");
            exit_code = 0;
            break;
        }

        if (strncmp(header.data, "GET ", 4) != 0
            && strncmp(header.data, "POST ", 5) != 0) {
            (void)send_response(
                client, "HTTP/1.1 405 Method Not Allowed\r\nContent-Length: 0\r\n\r\n");
            exit_code = 0;
            break;
        }
        if (strncmp(header.data, "POST ", 5) == 0) {
            if (read_decimal(header.data, "\r\nContent-Length:", &content_length) != 0) {
                (void)send_response(
                    client, "HTTP/1.1 400 Bad Request\r\nContent-Length: 0\r\n\r\n");
                exit_code = 0;
                break;
            }
            if (content_length > WEBSCANREPRO_MAX_BODY_SIZE) {
                (void)send_response(
                    client, "HTTP/1.1 413 Content Too Large\r\nContent-Length: 0\r\n\r\n");
                exit_code = 0;
                break;
            }
        }

        header_buffer_exercise_alias(&header);
        if (send_response(
                client, "HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n\r\nOK") != 0) {
            exit_code = 2;
        }
        break;
    }

    platform_close(client);
cleanup:
    header_buffer_destroy(&header);
    platform_socket_cleanup();
    return exit_code;
}
