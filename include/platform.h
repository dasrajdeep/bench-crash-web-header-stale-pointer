#ifndef WEBSCANREPRO_PLATFORM_H
#define WEBSCANREPRO_PLATFORM_H

#include <stdint.h>

#ifdef _WIN32
#include <winsock2.h>
typedef SOCKET platform_socket_t;
typedef struct {
    HANDLE process;
} platform_process_t;
#else
#include <sys/types.h>
typedef int platform_socket_t;
typedef struct {
    pid_t pid;
} platform_process_t;
#endif

#define PLATFORM_INVALID_SOCKET ((platform_socket_t)-1)

int platform_socket_init(void);
void platform_socket_cleanup(void);
platform_socket_t platform_listen(uint16_t port);
platform_socket_t platform_accept(platform_socket_t listener);
platform_socket_t platform_connect_loopback(
    uint16_t port, int attempts, int delay_ms);
int platform_receive(platform_socket_t socket, char *buffer, int capacity);
int platform_send_all(
    platform_socket_t socket, const char *buffer, int length);
void platform_close(platform_socket_t socket);
void platform_sleep_ms(int milliseconds);

int platform_start_server(
    const char *executable,
    uint16_t port,
    const char *log_path,
    platform_process_t *process);
int platform_wait_process(platform_process_t *process);

#endif
