/*
 * Provides the operating-system boundary for the benchmark.
 *
 * The server and driver use these functions for sockets, process creation,
 * waiting, and short sleeps.  Windows APIs are implemented with Winsock and
 * CreateProcess, while POSIX systems use BSD sockets and fork/exec/wait.
 * Keeping this code in one translation unit makes the benchmark logic itself
 * independent of the host platform.
 */
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif

#include "platform.h"

#include "bench_config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <io.h>
#else
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#endif

/* Initializes Winsock on Windows; POSIX sockets require no global setup. */
int platform_socket_init(void)
{
#ifdef _WIN32
    WSADATA data;
    return WSAStartup(MAKEWORD(2, 2), &data);
#else
    return 0;
#endif
}

/* Releases global socket state where the operating system requires it. */
void platform_socket_cleanup(void)
{
#ifdef _WIN32
    WSACleanup();
#endif
}

/*
 * Creates a TCP listener restricted to IPv4 loopback.  Reusing the local
 * address makes repeated CTest runs less susceptible to TIME_WAIT delays.
 */
platform_socket_t platform_listen(uint16_t port)
{
    struct sockaddr_in address;
    platform_socket_t listener;
    int option = 1;

    listener = (platform_socket_t)socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listener == PLATFORM_INVALID_SOCKET) {
        return PLATFORM_INVALID_SOCKET;
    }
#ifdef _WIN32
    (void)setsockopt(
        listener, SOL_SOCKET, SO_REUSEADDR, (const char *)&option, sizeof(option));
#else
    (void)setsockopt(
        listener, SOL_SOCKET, SO_REUSEADDR, &option, sizeof(option));
#endif

    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(listener, (struct sockaddr *)&address, sizeof(address)) != 0
        || listen(listener, 1) != 0) {
        platform_close(listener);
        return PLATFORM_INVALID_SOCKET;
    }
    return listener;
}

/* Accepts the benchmark's single client and normalizes socket error values. */
platform_socket_t platform_accept(platform_socket_t listener)
{
    platform_socket_t client = accept(listener, NULL, NULL);
#ifdef _WIN32
    if (client == INVALID_SOCKET) {
        return PLATFORM_INVALID_SOCKET;
    }
#else
    if (client < 0) {
        return PLATFORM_INVALID_SOCKET;
    }
#endif
    return client;
}

/*
 * Repeatedly tries to connect to a newly started loopback server.  The retry
 * loop avoids racing the server's readiness and bind/listen sequence.
 */
platform_socket_t platform_connect_loopback(
    uint16_t port, int attempts, int delay_ms)
{
    struct sockaddr_in address;
    int attempt;

    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    for (attempt = 0; attempt < attempts; ++attempt) {
        platform_socket_t client =
            (platform_socket_t)socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (client == PLATFORM_INVALID_SOCKET) {
            return PLATFORM_INVALID_SOCKET;
        }
        if (connect(client, (struct sockaddr *)&address, sizeof(address)) == 0) {
            return client;
        }
        platform_close(client);
        platform_sleep_ms(delay_ms);
    }
    return PLATFORM_INVALID_SOCKET;
}

/* Receives one socket chunk and returns bytes read, EOF, or a socket error. */
int platform_receive(platform_socket_t socket_value, char *buffer, int capacity)
{
#ifdef _WIN32
    return recv(socket_value, buffer, capacity, 0);
#else
    return (int)recv(socket_value, buffer, (size_t)capacity, 0);
#endif
}

/*
 * Sends the entire buffer even if the operating system accepts only a prefix.
 * POSIX interrupted sends are retried; zero or terminal errors fail the call.
 */
int platform_send_all(
    platform_socket_t socket_value, const char *buffer, int length)
{
    int total = 0;
    while (total < length) {
#ifdef _WIN32
        int sent = send(
            socket_value, buffer + total, length - total, 0);
        if (sent == SOCKET_ERROR) {
            return -1;
        }
#else
        int sent = (int)send(
            socket_value, buffer + total, (size_t)(length - total), 0);
        if (sent < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
#endif
        if (sent == 0) {
            return -1;
        }
        total += sent;
    }
    return 0;
}

/* Closes a socket using the host's socket-specific or file-descriptor API. */
void platform_close(platform_socket_t socket_value)
{
    if (socket_value != PLATFORM_INVALID_SOCKET) {
#ifdef _WIN32
        closesocket(socket_value);
#else
        close(socket_value);
#endif
    }
}

/* Sleeps for a bounded retry interval without busy-waiting. */
void platform_sleep_ms(int milliseconds)
{
#ifdef _WIN32
    Sleep((DWORD)milliseconds);
#else
    struct timespec duration;
    duration.tv_sec = milliseconds / 1000;
    duration.tv_nsec = (long)(milliseconds % 1000) * 1000000L;
    while (nanosleep(&duration, &duration) != 0 && errno == EINTR) {
    }
#endif
}

/*
 * Starts one server process with stdout and stderr redirected to the same log.
 *
 * The Windows branch uses an inheritable log handle and CreateProcess.  The
 * POSIX branch forks, redirects descriptors, and replaces the child with the
 * selected server executable.  The child receives only the loopback port.
 */
int platform_start_server(
    const char *executable,
    uint16_t port,
    const char *log_path,
    platform_process_t *process)
{
#ifdef _WIN32
    SECURITY_ATTRIBUTES attributes;
    STARTUPINFOA startup;
    PROCESS_INFORMATION information;
    HANDLE log_file;
    char command[4096];

    memset(&attributes, 0, sizeof(attributes));
    attributes.nLength = sizeof(attributes);
    attributes.bInheritHandle = TRUE;
    log_file = CreateFileA(
        log_path, GENERIC_WRITE, FILE_SHARE_READ,
        &attributes, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (log_file == INVALID_HANDLE_VALUE) {
        return -1;
    }
    snprintf(command, sizeof(command), "\"%s\" %u", executable, (unsigned)port);
    memset(&startup, 0, sizeof(startup));
    memset(&information, 0, sizeof(information));
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdOutput = log_file;
    startup.hStdError = log_file;
    startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    if (!CreateProcessA(
            NULL, command, NULL, NULL, TRUE, 0, NULL, NULL,
            &startup, &information)) {
        CloseHandle(log_file);
        return -1;
    }
    CloseHandle(log_file);
    CloseHandle(information.hThread);
    process->process = information.hProcess;
    return 0;
#else
    pid_t child;
    char port_text[16];
    int log_file;

    child = fork();
    if (child < 0) {
        return -1;
    }
    if (child == 0) {
        log_file = open(
            log_path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (log_file < 0) {
            _exit(127);
        }
        (void)dup2(log_file, STDOUT_FILENO);
        (void)dup2(log_file, STDERR_FILENO);
        close(log_file);
        snprintf(port_text, sizeof(port_text), "%u", (unsigned)port);
        execl(executable, executable, port_text, (char *)NULL);
        _exit(127);
    }
    process->pid = child;
    return 0;
#endif
}

/*
 * Waits for the spawned server and normalizes its result to an exit code.
 * POSIX signals are converted to conventional 128+signal values so the driver
 * can distinguish a crash from a clean fixed-build exit.
 */
int platform_wait_process(platform_process_t *process)
{
#ifdef _WIN32
    DWORD exit_code = 1;
    (void)WaitForSingleObject(process->process, INFINITE);
    (void)GetExitCodeProcess(process->process, &exit_code);
    CloseHandle(process->process);
    process->process = NULL;
    return (int)exit_code;
#else
    int status;
    if (waitpid(process->pid, &status, 0) < 0) {
        return -1;
    }
    process->pid = 0;
    if (WIFSIGNALED(status)) {
        return 128 + WTERMSIG(status);
    }
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
#endif
}
