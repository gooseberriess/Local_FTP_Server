#include "client.h"
#include "client_config.h"
#include "network.h"
#include "packet.h"
#include "transfer.h"

#include <arpa/inet.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

/* Describes which packet must complete the client's initial handshake. */
typedef enum {
    EXPECT_DATA_BLOCK_1,
    EXPECT_ACK_BLOCK_0
} InitialReply;

/* Creates the UDP socket used for one get or put operation. */
static int create_transfer_socket(void)
{
    return socket(AF_INET, SOCK_DGRAM, 0);                 /* Linux chooses the client's temporary port. */
}

/* Displays an ERROR packet received during the initial handshake. */
static int show_initial_error(const uint8_t *packet, size_t packet_length)
{
    uint16_t error_code;
    char message[MAX_ERROR_MESSAGE + 1U];

    if (read_error(packet, packet_length, &error_code,
                   message, sizeof(message)) == 0) {
        fprintf(stderr, "TFTP error %u: %s\n", error_code, message);
    } else {
        fprintf(stderr, "Received a malformed ERROR packet\n");
    }

    return -1;
}

/* Checks whether a packet is the DATA 1 or ACK 0 expected after a request. */
static int correct_initial_reply(const uint8_t *packet, size_t packet_length,
                                 InitialReply expected_reply)
{
    uint16_t opcode;

    if (read_opcode(packet, packet_length, &opcode) != 0) {
        return 0;
    }

    if (expected_reply == EXPECT_DATA_BLOCK_1 && opcode == OP_DATA) {
        uint16_t block_number;
        const uint8_t *data;
        size_t data_length;

        return read_data(packet, packet_length, &block_number,
                         &data, &data_length) == 0 && block_number == 1U;
    }

    if (expected_reply == EXPECT_ACK_BLOCK_0 && opcode == OP_ACK) {
        uint16_t block_number;

        return read_ack(packet, packet_length, &block_number) == 0 &&
               block_number == 0U;
    }

    return 0;
}

/*
 * Sends RRQ or WRQ to the server's common port. The source port of the first
 * valid reply becomes the server transfer port for the rest of the operation.
 */
static int wait_for_initial_reply(int socket_fd,
                                  const struct sockaddr_in *server,
                                  const uint8_t *request,
                                  size_t request_length,
                                  InitialReply expected_reply,
                                  uint8_t *reply,
                                  ssize_t *reply_length,
                                  struct sockaddr_in *transfer_address)
{
    int attempt;

    for (attempt = 0; attempt <= MAX_RETRIES; ++attempt) {
        if (sendto(socket_fd, request, request_length, 0,
                   (const struct sockaddr *)server, sizeof(*server)) !=
            (ssize_t)request_length) {
            perror("send request");
            return -1;
        }

        for (;;) {
            struct sockaddr_in sender;
            ssize_t received_length;
            uint16_t opcode;

            received_length = receive_with_timeout(
                socket_fd, reply, MAX_PACKET_SIZE, &sender,
                TIMEOUT_MILLISECONDS);

            if (received_length == -2) {
                break;                                     /* Send the RRQ or WRQ again. */
            }
            if (received_length < 0) {
                perror("receive initial reply");
                return -1;
            }

            /* A reply may use a new port, but it must come from the server IP. */
            if (sender.sin_addr.s_addr != server->sin_addr.s_addr) {
                continue;
            }

            if (read_opcode(reply, (size_t)received_length, &opcode) != 0) {
                continue;
            }

            if (opcode == OP_ERROR) {
                return show_initial_error(reply, (size_t)received_length);
            }

            if (correct_initial_reply(reply, (size_t)received_length,
                                      expected_reply)) {
                *reply_length = received_length;
                *transfer_address = sender;                /* Save the child process's UDP port. */
                return 0;
            }
        }
    }

    fprintf(stderr, "The server did not answer the request\n");
    return -1;
}

/* Validates and stores the IPv4 address entered with the connect command. */
int set_server_address(ClientState *client, const char *ip_address)
{
    struct sockaddr_in server;

    memset(&server, 0, sizeof(server));
    server.sin_family = AF_INET;
    server.sin_port = htons(client->server_port);

    if (inet_pton(AF_INET, ip_address, &server.sin_addr) != 1) {
        fprintf(stderr, "Invalid IPv4 address: %s\n", ip_address);
        return -1;
    }

    client->server_address = server;
    client->connected = 1;
    printf("Server address set to %s:%u\n",
           ip_address, client->server_port);
    printf("Note: UDP does not create a permanent connection here.\n");
    return 0;
}

/* Requests a server file and stores it inside the client's client_files folder. */
int get_file_from_server(const ClientState *client, const char *filename)
{
    char local_path[512];
    uint8_t request[MAX_REQUEST_SIZE];
    uint8_t first_data[MAX_PACKET_SIZE];
    size_t request_length;
    ssize_t first_data_length = 0;
    struct sockaddr_in transfer_address;
    FILE *file = NULL;
    int socket_fd = -1;
    int result = -1;

    if (!valid_filename(filename)) {
        fprintf(stderr, "get requires a filename without a directory path\n");
        return -1;
    }

    if (create_folder(CLIENT_FOLDER) != 0) {
        perror("create client_files folder");
        return -1;
    }

    if (snprintf(local_path, sizeof(local_path), "%s/%s",
                 CLIENT_FOLDER, filename) >= (int)sizeof(local_path)) {
        fprintf(stderr, "Local path is too long\n");
        return -1;
    }

    file = fopen(local_path, "wb");
    if (file == NULL) {
        perror("create local file");
        return -1;
    }

    socket_fd = create_transfer_socket();
    if (socket_fd < 0) {
        perror("create UDP socket");
        goto cleanup;
    }

    request_length = build_request(request, sizeof(request), OP_RRQ,
                                   filename, client->mode);
    if (request_length == 0U) {
        fprintf(stderr, "Unable to build RRQ packet\n");
        goto cleanup;
    }

    if (wait_for_initial_reply(socket_fd, &client->server_address,
                               request, request_length,
                               EXPECT_DATA_BLOCK_1,
                               first_data, &first_data_length,
                               &transfer_address) != 0) {
        goto cleanup;
    }

    if (receive_file(socket_fd, &transfer_address, file, client->mode,
                     0U, first_data, first_data_length) != 0) {
        goto cleanup;
    }

    printf("Downloaded %s into %s\n", filename, local_path);
    result = 0;

cleanup:
    if (socket_fd >= 0) {
        close(socket_fd);
    }
    if (file != NULL) {
        fclose(file);
    }
    if (result != 0) {
        remove(local_path);                                /* Do not keep an incomplete download. */
    }

    return result;
}

/* Uploads a local file using only its final filename on the server. */
int put_file_on_server(const ClientState *client, const char *path)
{
    const char *server_filename = filename_from_path(path);
    uint8_t request[MAX_REQUEST_SIZE];
    uint8_t ack_packet[MAX_PACKET_SIZE];
    size_t request_length;
    ssize_t ack_length = 0;
    struct sockaddr_in transfer_address;
    FILE *file = NULL;
    int socket_fd = -1;
    int result = -1;

    if (server_filename == NULL || !valid_filename(server_filename)) {
        fprintf(stderr, "Unable to obtain a valid filename from the path\n");
        return -1;
    }

    file = fopen(path, "rb");
    if (file == NULL) {
        perror("open local file");
        return -1;
    }

    socket_fd = create_transfer_socket();
    if (socket_fd < 0) {
        perror("create UDP socket");
        goto cleanup;
    }

    request_length = build_request(request, sizeof(request), OP_WRQ,
                                   server_filename, client->mode);
    if (request_length == 0U) {
        fprintf(stderr, "Unable to build WRQ packet\n");
        goto cleanup;
    }

    if (wait_for_initial_reply(socket_fd, &client->server_address,
                               request, request_length,
                               EXPECT_ACK_BLOCK_0,
                               ack_packet, &ack_length,
                               &transfer_address) != 0) {
        goto cleanup;
    }
    (void)ack_length;

    if (send_file(socket_fd, &transfer_address, file,
                  client->mode) != 0) {
        goto cleanup;
    }

    printf("Uploaded %s as server file %s\n", path, server_filename);
    result = 0;

cleanup:
    if (socket_fd >= 0) {
        close(socket_fd);
    }
    if (file != NULL) {
        fclose(file);
    }

    return result;
}
