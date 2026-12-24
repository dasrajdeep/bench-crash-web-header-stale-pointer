/*
 * Drives the reproducible GET/POST benchmark and verifies its observable
 * outcome.
 *
 * For each CTest case, this program starts one server process, waits for a
 * loopback connection, sends a request of an exact total header size, captures
 * the response and process log, and validates the expected result.  A
 * vulnerable run must contain the stale-write marker and fail abnormally; an
 * ASan-enabled run must additionally identify a use-after-free.  Fixed and
 * rejection cases must instead exit normally with the expected HTTP status.
 */
#include "bench_config.h"
#include "platform.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Parses and range-checks the command-line TCP port. */
static int parse_port(const char *text, uint16_t *port)
{
    char *end;
    unsigned long parsed = strtoul(text, &end, 10);
    if (*text == '\0' || *end != '\0' || parsed == 0 || parsed > 65535) {
        return -1;
    }
    *port = (uint16_t)parsed;
    return 0;
}

/* Parses the requested total header size, capped to the driver's data range. */
static int parse_size(const char *text, size_t *size)
{
    char *end;
    unsigned long parsed = strtoul(text, &end, 10);
    if (*text == '\0' || *end != '\0' || parsed > 65535) {
        return -1;
    }
    *size = (size_t)parsed;
    return 0;
}

/*
 * Constructs a syntactically valid GET or POST request whose header occupies
 * exactly `header_bytes`.  A padded X-Pad header controls the final size, while
 * POST requests append the bounded body after the header terminator.
 *
 * The caller owns the returned allocation and passes its non-NUL length to
 * platform_send_all.
 */
static char *make_request(
    const char *method, size_t header_bytes, int *request_length)
{
    const char *target = "/";
    const char *body = "benchmark-body";
    size_t body_length = 0;
    size_t prefix_length;
    size_t suffix_length;
    size_t total;
    char *request;
    char *cursor;

    if (strcmp(method, "POST") == 0) {
        prefix_length = (size_t)snprintf(
            NULL, 0, "%s %s HTTP/1.1\r\nHost: localhost\r\nX-Pad: ",
            method, target);
        suffix_length = (size_t)snprintf(
            NULL, 0, "\r\nContent-Length: %lu\r\n\r\n",
            (unsigned long)strlen(body));
        body_length = strlen(body);
    } else {
        prefix_length = (size_t)snprintf(
            NULL, 0, "%s %s HTTP/1.1\r\nHost: localhost\r\nX-Pad: ",
            method, target);
        suffix_length = (size_t)snprintf(
            NULL, 0, "\r\n\r\n");
    }
    if (header_bytes < prefix_length + suffix_length) {
        return NULL;
    }

    total = header_bytes + body_length;
    request = (char *)malloc(total + 1);
    if (request == NULL) {
        return NULL;
    }
    cursor = request;
    cursor += snprintf(
        cursor, total + 1, "%s %s HTTP/1.1\r\nHost: localhost\r\nX-Pad: ",
        method, target);
    memset(cursor, 'A', header_bytes - prefix_length - suffix_length);
    cursor += header_bytes - prefix_length - suffix_length;
    if (strcmp(method, "POST") == 0) {
        cursor += snprintf(
            cursor, total + 1 - (size_t)(cursor - request),
            "\r\nContent-Length: %lu\r\n\r\n",
            (unsigned long)strlen(body));
        memcpy(cursor, body, body_length);
        cursor += body_length;
    } else {
        cursor += snprintf(
            cursor, total + 1 - (size_t)(cursor - request),
            "\r\n\r\n");
    }
    *cursor = '\0';
    *request_length = (int)(cursor - request);
    return request;
}

/* Searches a server log for a specific marker or sanitizer diagnostic. */
static int file_contains(const char *path, const char *needle)
{
    FILE *file;
    char line[4096];
    int found = 0;

    file = fopen(path, "rb");
    if (file == NULL) {
        return 0;
    }
    while (fgets(line, (int)sizeof(line), file) != NULL) {
        if (strstr(line, needle) != NULL) {
            found = 1;
            break;
        }
    }
    fclose(file);
    return found;
}

/* Copies the captured server log to stderr when a test assertion fails. */
static void print_log(const char *path)
{
    FILE *file;
    char line[4096];

    file = fopen(path, "rb");
    if (file == NULL) {
        return;
    }
    while (fgets(line, (int)sizeof(line), file) != NULL) {
        fputs(line, stderr);
    }
    fclose(file);
}

/*
 * Executes a single benchmark case.
 *
 * Arguments select the server executable, expected mode, HTTP method, port,
 * and exact header size.  Optional --require-asan tightens vulnerable-mode
 * validation to require an ASan use-after-free report rather than merely an
 * abnormal process exit.
 */
int main(int argc, char **argv)
{
    const char *executable;
    const char *mode;
    const char *method;
    const char *log_path = "webscanrepro-server.log";
    uint16_t port;
    size_t header_bytes;
    char *request;
    int request_length;
    int require_asan = 0;
    int is_vulnerable;
    int expects_rejection;
    int server_exit;
    char response[2048];
    int received;
    size_t response_length = 0;
    platform_process_t process;
    platform_socket_t client;

    if (argc < 6 || argc > 7) {
        fprintf(stderr,
            "usage: %s server fixed|vulnerable|reject method port header-bytes [--require-asan]\n",
            argv[0]);
        return 2;
    }
    executable = argv[1];
    mode = argv[2];
    method = argv[3];
    is_vulnerable = strcmp(mode, "vulnerable") == 0;
    expects_rejection = strcmp(mode, "reject") == 0;
    if ((!is_vulnerable && !expects_rejection && strcmp(mode, "fixed") != 0)
        || (strcmp(method, "GET") != 0 && strcmp(method, "POST") != 0)
        || parse_port(argv[4], &port) != 0
        || parse_size(argv[5], &header_bytes) != 0) {
        fprintf(stderr, "invalid driver arguments\n");
        return 2;
    }
    if (argc == 7) {
        if (strcmp(argv[6], "--require-asan") != 0) {
            return 2;
        }
        require_asan = 1;
    }

    request = make_request(method, header_bytes, &request_length);
    if (request == NULL) {
        fprintf(stderr, "could not allocate request\n");
        return 2;
    }
    if (platform_socket_init() != 0) {
        free(request);
        fprintf(stderr, "socket initialization failed\n");
        return 2;
    }
    if (platform_start_server(
            executable, port, log_path, &process) != 0) {
        free(request);
        platform_socket_cleanup();
        fprintf(stderr, "could not start server\n");
        return 2;
    }

    client = platform_connect_loopback(
        port, WEBSCANREPRO_CONNECT_ATTEMPTS, WEBSCANREPRO_CONNECT_DELAY_MS);
    if (client == PLATFORM_INVALID_SOCKET) {
        fprintf(stderr, "server did not accept a loopback connection\n");
        free(request);
        server_exit = platform_wait_process(&process);
        platform_socket_cleanup();
        print_log(log_path);
        return 2 + (server_exit != 0);
    }
    if (platform_send_all(client, request, request_length) != 0) {
        fprintf(stderr, "could not send benchmark request\n");
    }
    free(request);
    while (response_length < sizeof(response) - 1
        && (received = platform_receive(
                client, response + response_length,
                (int)(sizeof(response) - 1 - response_length))) > 0) {
        response_length += (size_t)received;
    }
    response[response_length] = '\0';
    platform_close(client);
    server_exit = platform_wait_process(&process);
    platform_socket_cleanup();

    if (is_vulnerable) {
        int reached_stale_write =
            file_contains(log_path, "WEBSCANREPRO_STALE_WRITE");
        int has_asan =
            file_contains(log_path, "heap-use-after-free")
            || file_contains(log_path, "use-after-free");
        if (!reached_stale_write || server_exit == 0
            || (require_asan && !has_asan)) {
            fprintf(stderr,
                "vulnerable run did not produce the expected stale-buffer failure "
                "(exit=%d, marker=%d, asan=%d)\n",
                server_exit, reached_stale_write, has_asan);
            print_log(log_path);
            return 1;
        }
        printf("vulnerable %s: expected stale-buffer failure (exit=%d)\n",
            method, server_exit);
        return 0;
    }

    if (expects_rejection) {
        if (server_exit != 0
            || strstr(response, "HTTP/1.1 431") == NULL) {
            fprintf(stderr,
                "over-limit request was not cleanly rejected (exit=%d, response=%s)\n",
                server_exit, response);
            print_log(log_path);
            return 1;
        }
        printf("over-limit %s: clean 431 response\n", method);
        return 0;
    }

    if (server_exit != 0 || strstr(response, "HTTP/1.1 200 OK") == NULL) {
        fprintf(stderr, "fixed run failed (exit=%d, response=%s)\n",
            server_exit, response);
        print_log(log_path);
        return 1;
    }
    printf("fixed %s: clean 200 response\n", method);
    return 0;
}
