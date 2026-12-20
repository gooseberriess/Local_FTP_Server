#include "network.h"
#include "packet.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>

/* Compares two strings without treating uppercase and lowercase differently. */
static int same_text_ignore_case(const char *first, const char *second)
{
    while (*first != '\0' && *second != '\0') {
        if (tolower((unsigned char)*first) !=
            tolower((unsigned char)*second)) {
            return 0;
        }
        ++first;
        ++second;
    }

    return *first == '\0' && *second == '\0';
}

/* Returns the text placed in the RRQ or WRQ packet for a mode. */
const char *mode_name(TransferMode mode)
{
    switch (mode) {
    case MODE_NORMAL:
        return "normal";
    case MODE_OCTET:
        return "octet";
    case MODE_NETASCII:
        return "netascii";
    default:
        return NULL;
    }
}

/* Converts the mode text received in a request into its enum value. */
int mode_from_name(const char *name, TransferMode *mode)
{
    if (name == NULL || mode == NULL) {
        return -1;
    }

    if (same_text_ignore_case(name, "normal")) {
        *mode = MODE_NORMAL;
        return 0;
    }
    if (same_text_ignore_case(name, "octet")) {
        *mode = MODE_OCTET;
        return 0;
    }
    if (same_text_ignore_case(name, "netascii")) {
        *mode = MODE_NETASCII;
        return 0;
    }

    return -1;
}

/* Returns the number of data bytes placed in one DATA packet for a mode. */
size_t mode_block_size(TransferMode mode)
{
    return mode == MODE_OCTET ? 1U : DATA_SIZE;             /* Mode 1 follows the assignment's one-byte rule. */
}

/* Allows only a simple filename so all server files remain in one folder. */
int valid_filename(const char *filename)
{
    size_t length;

    if (filename == NULL || filename[0] == '\0' ||
        strcmp(filename, ".") == 0 || strcmp(filename, "..") == 0 ||
        strchr(filename, '/') != NULL || strchr(filename, '\\') != NULL) {
        return 0;
    }

    length = strlen(filename);
    return length <= MAX_FILENAME_SIZE;
}

/* Returns only the final filename part from a full or relative path. */
const char *filename_from_path(const char *path)
{
    const char *last_slash;
    const char *last_backslash;
    const char *filename;

    if (path == NULL || path[0] == '\0') {
        return NULL;
    }

    last_slash = strrchr(path, '/');
    last_backslash = strrchr(path, '\\');
    filename = path;

    if (last_slash != NULL) {
        filename = last_slash + 1U;
    }
    if (last_backslash != NULL && last_backslash + 1U > filename) {
        filename = last_backslash + 1U;
    }

    return filename[0] == '\0' ? NULL : filename;
}

/* Creates a folder if it does not already exist. */
int create_folder(const char *path)
{
    if (mkdir(path, 0755) == 0 || errno == EEXIST) {
        return 0;
    }

    return -1;
}

/* Checks both the IPv4 address and UDP port of two endpoints. */
int same_address(const struct sockaddr_in *first,
                 const struct sockaddr_in *second)
{
    return first != NULL && second != NULL &&
           first->sin_family == second->sin_family &&
           first->sin_port == second->sin_port &&
           first->sin_addr.s_addr == second->sin_addr.s_addr;
}

/* Waits for one UDP packet and returns -2 when the wait times out. */
ssize_t receive_with_timeout(int socket_fd, void *buffer, size_t buffer_size,
                             struct sockaddr_in *sender, int timeout_ms)
{
    struct pollfd descriptor;
    socklen_t sender_size = sizeof(*sender);
    int poll_result;

    descriptor.fd = socket_fd;
    descriptor.events = POLLIN;
    descriptor.revents = 0;

    do {
        poll_result = poll(&descriptor, 1U, timeout_ms);
    } while (poll_result < 0 && errno == EINTR);

    if (poll_result == 0) {
        errno = EAGAIN;
        return -2;                                         /* -2 is used only to mean timeout. */
    }
    if (poll_result < 0) {
        return -1;
    }

    return recvfrom(socket_fd, buffer, buffer_size, 0,
                    (struct sockaddr *)sender, &sender_size);
}

/* Builds and sends an ERROR packet to a client or server endpoint. */
int send_error_packet(int socket_fd, const struct sockaddr_in *receiver,
                      uint16_t error_code, const char *message)
{
    uint8_t packet[4U + MAX_ERROR_MESSAGE + 1U];
    size_t packet_length;

    packet_length = build_error(packet, sizeof(packet), error_code, message);
    if (packet_length == 0U) {
        errno = EINVAL;
        return -1;
    }

    return sendto(socket_fd, packet, packet_length, 0,
                  (const struct sockaddr *)receiver, sizeof(*receiver)) ==
                   (ssize_t)packet_length ? 0 : -1;
}

/* Converts an IPv4 address and port into text for status messages. */
void address_to_text(const struct sockaddr_in *address, char *text,
                     size_t text_size)
{
    char ip_address[INET_ADDRSTRLEN] = "?";

    if (text == NULL || text_size == 0U) {
        return;
    }

    if (address == NULL ||
        inet_ntop(AF_INET, &address->sin_addr,
                  ip_address, sizeof(ip_address)) == NULL) {
        snprintf(text, text_size, "?:?");
        return;
    }

    snprintf(text, text_size, "%s:%u",
             ip_address, ntohs(address->sin_port));
}
