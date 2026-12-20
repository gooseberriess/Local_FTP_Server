#include "server.h"
#include "server_config.h"
#include "network.h"
#include "packet.h"
#include "transfer.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

/* Sends ACK block 0 to tell a WRQ client that the upload may begin. */
static int send_ack_zero(int socket_fd, const struct sockaddr_in *client)
{
    uint8_t packet[4];
    size_t packet_length;

    packet_length = build_ack(packet, sizeof(packet), 0U);
    if (packet_length == 0U) {
        return -1;
    }

    return sendto(socket_fd, packet, packet_length, 0,
                  (const struct sockaddr *)client, sizeof(*client)) ==
                   (ssize_t)packet_length ? 0 : -1;
}

/* Combines the fixed server folder and requested filename into one path. */
static int make_server_path(char *path, size_t path_size,
                            const char *filename)
{
    int written = snprintf(path, path_size, "%s/%s",
                           SERVER_FOLDER, filename);

    return written >= 0 && (size_t)written < path_size ? 0 : -1;
}

/* Opens and sends a file requested by an RRQ packet. */
static void process_read_request(int socket_fd,
                                 const struct sockaddr_in *client,
                                 const RequestPacket *request)
{
    char path[512];
    FILE *file;

    if (make_server_path(path, sizeof(path), request->filename) != 0) {
        (void)send_error_packet(socket_fd, client,
                                ERROR_ACCESS_VIOLATION,
                                "File path is too long");
        return;
    }

    file = fopen(path, "rb");
    if (file == NULL) {
        uint16_t error_code = errno == ENOENT ?
                              ERROR_FILE_NOT_FOUND :
                              ERROR_ACCESS_VIOLATION;
        (void)send_error_packet(socket_fd, client, error_code,
                                errno == ENOENT ?
                                "File not found" : "Unable to open file");
        return;
    }

    (void)send_file(socket_fd, client, file, request->mode);
    fclose(file);
}

/* Creates a file for WRQ and receives all DATA packets into that same folder. */
static void process_write_request(int socket_fd,
                                  const struct sockaddr_in *client,
                                  const RequestPacket *request)
{
    char path[512];
    FILE *file;
    int transfer_result;

    if (make_server_path(path, sizeof(path), request->filename) != 0) {
        (void)send_error_packet(socket_fd, client,
                                ERROR_ACCESS_VIOLATION,
                                "File path is too long");
        return;
    }

    if (access(path, F_OK) == 0) {
        (void)send_error_packet(socket_fd, client,
                                ERROR_FILE_EXISTS,
                                "File already exists");
        return;
    }

    file = fopen(path, "wb");
    if (file == NULL) {
        (void)send_error_packet(socket_fd, client,
                                errno == ENOSPC ? ERROR_DISK_FULL :
                                                 ERROR_ACCESS_VIOLATION,
                                "Unable to create file");
        return;
    }

    if (send_ack_zero(socket_fd, client) != 0) {
        perror("send ACK block 0");
        fclose(file);
        remove(path);
        return;
    }

    transfer_result = receive_file(socket_fd, client, file,
                                   request->mode, 0U, NULL, 0);
    fclose(file);

    if (transfer_result != 0) {
        remove(path);                                      /* Do not keep an incomplete upload. */
    }
}

/* Handles one RRQ or WRQ inside the child process assigned to that client. */
void handle_request(int transfer_socket, uint16_t transfer_port,
                    const struct sockaddr_in *client,
                    const RequestPacket *request)
{
    (void)transfer_port;

    if (request->opcode == OP_RRQ) {
        process_read_request(transfer_socket, client, request);
    } else if (request->opcode == OP_WRQ) {
        process_write_request(transfer_socket, client, request);
    } else {
        (void)send_error_packet(transfer_socket, client,
                                ERROR_ILLEGAL_OPERATION,
                                "Unsupported request");
    }
}
