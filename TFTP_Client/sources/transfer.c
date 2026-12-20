#include "transfer.h"
#include "network.h"
#include "packet.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>

/* Keeps one converted netascii byte when it does not fit in the current block. */
typedef struct {
    FILE *file;
    int has_pending_byte;
    uint8_t pending_byte;
} NetasciiReader;

/* Remembers a carriage return when its following byte is in the next block. */
typedef struct {
    FILE *file;
    int has_pending_cr;
} NetasciiWriter;

/* Creates and sends an ACK packet for the supplied block number. */
static int send_ack(int socket_fd, const struct sockaddr_in *receiver,
                    uint16_t block_number)
{
    uint8_t packet[4];
    size_t packet_length;

    packet_length = build_ack(packet, sizeof(packet), block_number);
    if (packet_length == 0U) {
        errno = EINVAL;
        return -1;
    }

    return sendto(socket_fd, packet, packet_length, 0,
                  (const struct sockaddr *)receiver, sizeof(*receiver)) ==
                   (ssize_t)packet_length ? 0 : -1;
}

/* Reads one block while converting Linux text into standard netascii bytes. */
static ssize_t read_netascii_block(NetasciiReader *reader,
                                   uint8_t *output, size_t output_size)
{
    size_t written = 0U;

    while (written < output_size) {
        int character;

        if (reader->has_pending_byte) {
            output[written++] = reader->pending_byte;
            reader->has_pending_byte = 0;
            continue;
        }

        character = fgetc(reader->file);
        if (character == EOF) {
            if (ferror(reader->file)) {
                return -1;
            }
            break;
        }

        /* Netascii sends LF as CR-LF and a plain CR as CR-NUL. */
        if ((uint8_t)character == (uint8_t)'\n') {
            output[written++] = (uint8_t)'\r';
            if (written < output_size) {
                output[written++] = (uint8_t)'\n';
            } else {
                reader->has_pending_byte = 1;
                reader->pending_byte = (uint8_t)'\n';
            }
        } else if ((uint8_t)character == (uint8_t)'\r') {
            output[written++] = (uint8_t)'\r';
            if (written < output_size) {
                output[written++] = 0U;
            } else {
                reader->has_pending_byte = 1;
                reader->pending_byte = 0U;
            }
        } else {
            output[written++] = (uint8_t)character;
        }
    }

    return (ssize_t)written;
}

/* Reads the next DATA payload using raw or netascii mode. */
static ssize_t read_file_block(FILE *file, TransferMode mode,
                               NetasciiReader *reader,
                               uint8_t *output, size_t block_size)
{
    size_t bytes_read;

    if (mode == MODE_NETASCII) {
        return read_netascii_block(reader, output, block_size);
    }

    bytes_read = fread(output, 1U, block_size, file);
    if (bytes_read < block_size && ferror(file)) {
        return -1;
    }

    return (ssize_t)bytes_read;
}

/* Writes one byte and returns a normal success or failure value. */
static int write_byte(FILE *file, uint8_t value)
{
    return fputc((int)value, file) == EOF ? -1 : 0;
}

/* Converts one received netascii block back into normal Linux text. */
static int write_netascii_block(NetasciiWriter *writer,
                                const uint8_t *data, size_t data_length,
                                int final_block)
{
    size_t index;

    for (index = 0U; index < data_length; ++index) {
        uint8_t value = data[index];

        if (writer->has_pending_cr) {
            writer->has_pending_cr = 0;

            if (value == (uint8_t)'\n') {
                if (write_byte(writer->file, (uint8_t)'\n') != 0) {
                    return -1;
                }
                continue;
            }

            if (value == 0U) {
                if (write_byte(writer->file, (uint8_t)'\r') != 0) {
                    return -1;
                }
                continue;
            }

            /* An unexpected byte after CR is preserved instead of discarded. */
            if (write_byte(writer->file, (uint8_t)'\r') != 0) {
                return -1;
            }
        }

        if (value == (uint8_t)'\r') {
            writer->has_pending_cr = 1;
        } else if (write_byte(writer->file, value) != 0) {
            return -1;
        }
    }

    if (final_block && writer->has_pending_cr) {
        writer->has_pending_cr = 0;
        if (write_byte(writer->file, (uint8_t)'\r') != 0) {
            return -1;
        }
    }

    return 0;
}

/* Writes one received DATA payload using raw or netascii mode. */
static int write_file_block(FILE *file, TransferMode mode,
                            NetasciiWriter *writer,
                            const uint8_t *data, size_t data_length,
                            int final_block)
{
    if (mode == MODE_NETASCII) {
        return write_netascii_block(writer, data, data_length, final_block);
    }

    if (data_length > 0U &&
        fwrite(data, 1U, data_length, file) != data_length) {
        return -1;
    }

    return 0;
}

/* Displays an ERROR packet received from the other side of the transfer. */
static int show_remote_error(const uint8_t *packet, size_t packet_length)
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

/*
 * Sends a complete file using stop-and-wait communication. One DATA packet is
 * sent at a time and is kept in memory until its matching ACK is received.
 */
int send_file(int socket_fd, const struct sockaddr_in *receiver,
              FILE *file, TransferMode mode)
{
    uint8_t file_data[DATA_SIZE];
    uint8_t data_packet[MAX_PACKET_SIZE];
    uint8_t response[MAX_PACKET_SIZE];
    uint16_t block_number = 1U;
    size_t block_size = mode_block_size(mode);
    NetasciiReader reader = {file, 0, 0U};

    if (receiver == NULL || file == NULL || block_size == 0U) {
        errno = EINVAL;
        return -1;
    }

    for (;;) {
        ssize_t data_length;
        size_t packet_length;
        int attempt;
        int acknowledged = 0;

        data_length = read_file_block(file, mode, &reader,
                                      file_data, block_size);
        if (data_length < 0) {
            perror("read file");
            return -1;
        }

        packet_length = build_data(data_packet, sizeof(data_packet),
                                   block_number, file_data,
                                   (size_t)data_length);
        if (packet_length == 0U) {
            return -1;
        }

        /* A timeout causes this same DATA packet to be sent again. */
        for (attempt = 0;
             attempt <= MAX_RETRIES && !acknowledged;
             ++attempt) {
            if (sendto(socket_fd, data_packet, packet_length, 0,
                       (const struct sockaddr *)receiver,
                       sizeof(*receiver)) != (ssize_t)packet_length) {
                perror("send DATA");
                return -1;
            }

            for (;;) {
                struct sockaddr_in sender;
                ssize_t received_length;
                uint16_t opcode;

                received_length = receive_with_timeout(
                    socket_fd, response, sizeof(response), &sender,
                    TIMEOUT_MILLISECONDS);

                if (received_length == -2) {
                    break;                                  /* Leave the inner loop and resend DATA. */
                }
                if (received_length < 0) {
                    perror("receive ACK");
                    return -1;
                }

                if (!same_address(&sender, receiver)) {
                    (void)send_error_packet(socket_fd, &sender,
                                            ERROR_UNKNOWN_TRANSFER_ID,
                                            "Unknown transfer ID");
                    continue;
                }

                if (read_opcode(response, (size_t)received_length,
                                &opcode) != 0) {
                    continue;
                }

                if (opcode == OP_ERROR) {
                    return show_remote_error(response,
                                             (size_t)received_length);
                }

                if (opcode == OP_ACK) {
                    uint16_t acknowledged_block;

                    if (read_ack(response, (size_t)received_length,
                                 &acknowledged_block) != 0) {
                        continue;
                    }

                    if (acknowledged_block == block_number) {
                        acknowledged = 1;
                        break;
                    }

                    /* An older ACK is ignored while waiting for the current ACK. */
                }
            }
        }

        if (!acknowledged) {
            fprintf(stderr, "Timed out waiting for ACK block %u\n",
                    block_number);
            return -1;
        }

        /* A short DATA packet, including a zero-byte packet, ends the file. */
        if ((size_t)data_length < block_size) {
            return 0;
        }

        block_number = (uint16_t)(block_number + 1U);
    }
}

/*
 * Receives a complete file and acknowledges each DATA block. first_packet is
 * used by a client because DATA block 1 also completes its RRQ handshake.
 */
int receive_file(int socket_fd, const struct sockaddr_in *sender,
                 FILE *file, TransferMode mode, uint16_t last_ack_block,
                 const uint8_t *first_packet, ssize_t first_packet_length)
{
    uint8_t packet[MAX_PACKET_SIZE];
    uint16_t expected_block = (uint16_t)(last_ack_block + 1U);
    size_t block_size = mode_block_size(mode);
    int timeouts = 0;
    int use_first_packet = first_packet != NULL && first_packet_length > 0;
    NetasciiWriter writer = {file, 0};

    if (sender == NULL || file == NULL || block_size == 0U ||
        (first_packet == NULL && first_packet_length > 0)) {
        errno = EINVAL;
        return -1;
    }

    for (;;) {
        const uint8_t *current_packet;
        ssize_t current_length;
        struct sockaddr_in packet_sender;
        uint16_t opcode;

        if (use_first_packet) {
            current_packet = first_packet;
            current_length = first_packet_length;
            use_first_packet = 0;
        } else {
            current_length = receive_with_timeout(
                socket_fd, packet, sizeof(packet), &packet_sender,
                TIMEOUT_MILLISECONDS);

            if (current_length == -2) {
                if (++timeouts > MAX_RETRIES) {
                    fprintf(stderr, "Timed out waiting for DATA block %u\n",
                            expected_block);
                    return -1;
                }

                /* Re-sending the last ACK asks the sender to resend its DATA. */
                if (send_ack(socket_fd, sender, last_ack_block) != 0) {
                    perror("resend ACK");
                    return -1;
                }
                continue;
            }

            if (current_length < 0) {
                perror("receive DATA");
                return -1;
            }

            if (!same_address(&packet_sender, sender)) {
                (void)send_error_packet(socket_fd, &packet_sender,
                                        ERROR_UNKNOWN_TRANSFER_ID,
                                        "Unknown transfer ID");
                continue;
            }

            current_packet = packet;
        }

        if (read_opcode(current_packet, (size_t)current_length,
                        &opcode) != 0) {
            (void)send_error_packet(socket_fd, sender,
                                    ERROR_ILLEGAL_OPERATION,
                                    "Malformed packet");
            return -1;
        }

        if (opcode == OP_ERROR) {
            return show_remote_error(current_packet,
                                     (size_t)current_length);
        }

        if (opcode != OP_DATA) {
            (void)send_error_packet(socket_fd, sender,
                                    ERROR_ILLEGAL_OPERATION,
                                    "Expected DATA packet");
            return -1;
        }

        {
            uint16_t block_number;
            const uint8_t *data;
            size_t data_length;
            int final_block;

            if (read_data(current_packet, (size_t)current_length,
                          &block_number, &data, &data_length) != 0 ||
                data_length > block_size) {
                (void)send_error_packet(socket_fd, sender,
                                        ERROR_ILLEGAL_OPERATION,
                                        "Invalid DATA packet");
                return -1;
            }

            if (block_number == last_ack_block) {
                (void)send_ack(socket_fd, sender, last_ack_block);   /* The previous ACK may have been lost. */
                continue;
            }

            if (block_number != expected_block) {
                (void)send_ack(socket_fd, sender, last_ack_block);
                continue;
            }

            final_block = data_length < block_size;
            if (write_file_block(file, mode, &writer,
                                 data, data_length, final_block) != 0) {
                (void)send_error_packet(socket_fd, sender,
                                        ERROR_DISK_FULL,
                                        "Unable to write file");
                return -1;
            }

            if (fflush(file) != 0) {
                (void)send_error_packet(socket_fd, sender,
                                        ERROR_DISK_FULL,
                                        "Unable to save file");
                return -1;
            }

            if (send_ack(socket_fd, sender, block_number) != 0) {
                perror("send ACK");
                return -1;
            }

            timeouts = 0;
            last_ack_block = block_number;
            expected_block = (uint16_t)(expected_block + 1U);

            if (final_block) {
                return 0;
            }
        }
    }
}
