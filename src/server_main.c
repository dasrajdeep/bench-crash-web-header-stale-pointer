/*
 * Entry point for both fixed and vulnerable server executables.
 *
 * The difference between those executables is selected at compile time in
 * header_buffer.c.  This file only validates an optional TCP port and enters
 * the shared one-request server loop.
 */
#include "http_server.h"

#include "bench_config.h"

#include <stdio.h>
#include <stdlib.h>

/*
 * Accepts no arguments for the default port or one decimal port in 1..65535.
 * Invalid command lines return 2, matching the server's operational-error
 * convention; otherwise the HTTP server's result becomes the process exit.
 */
int main(int argc, char **argv)
{
    unsigned long parsed_port;
    uint16_t port = WEBSCANREPRO_DEFAULT_PORT;
    char *end;

    if (argc == 2) {
        parsed_port = strtoul(argv[1], &end, 10);
        if (*argv[1] == '\0' || *end != '\0'
            || parsed_port == 0 || parsed_port > 65535) {
            fprintf(stderr, "usage: %s [port 1-65535]\n", argv[0]);
            return 2;
        }
        port = (uint16_t)parsed_port;
    } else if (argc != 1) {
        fprintf(stderr, "usage: %s [port]\n", argv[0]);
        return 2;
    }

    return http_server_run_once(port);
}
