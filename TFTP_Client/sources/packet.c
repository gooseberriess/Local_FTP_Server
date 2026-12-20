#include "packet.h"
#include "network.h"

#include <arpa/inet.h>
#include <string.h>

/* Stores a 16-bit number in the packet using network byte order. */
static void put_16(uint8_t *destination, uint16_t value)
{
    uint16_t network_value = htons(value);                 /* UDP packets use network byte order. */
    memcpy(destination, &network_value, sizeof(network_value));
}

/* Reads a 16-bit number from the packet and converts it to host byte order. */
static uint16_t get_16(const uint8_t *source)
{
    uint16_t network_value;

    memcpy(&network_value, source, sizeof(network_value));
    return ntohs(network_value);
}

/* Reads only the opcode from the beginning of any TFTP packet. */
int read_opcode(const uint8_t *packet, size_t packet_length,
                uint16_t *opcode)
{
    if (packet == NULL || opcode == NULL || packet_length < 2U) {
        return -1;
    }

    *opcode = get_16(packet);
    return 0;
}

/* Builds an RRQ or WRQ packet containing a filename and transfer mode. */
size_t build_request(uint8_t *packet, size_t packet_size, OpCode opcode,
                     const char *filename, TransferMode mode)
{
    const char *selected_mode = mode_name(mode);
    size_t filename_length;
    size_t mode_length;
    size_t required_size;

    if (packet == NULL || filename == NULL || selected_mode == NULL ||
        (opcode != OP_RRQ && opcode != OP_WRQ)) {
        return 0U;
    }

    filename_length = strlen(filename);
    mode_length = strlen(selected_mode);
    required_size = 2U + filename_length + 1U + mode_length + 1U;

    if (filename_length == 0U || required_size > packet_size) {
        return 0U;
    }

    put_16(packet, (uint16_t)opcode);
    memcpy(packet + 2U, filename, filename_length + 1U);    /* Includes the required zero byte. */
    memcpy(packet + 3U + filename_length,
           selected_mode, mode_length + 1U);               /* Includes the required zero byte. */

    return required_size;
}

/* Checks an RRQ or WRQ packet and copies its fields into RequestPacket. */
int read_request(const uint8_t *packet, size_t packet_length,
                 RequestPacket *request)
{
    uint16_t opcode;
    const uint8_t *filename_start;
    const uint8_t *filename_end;
    const uint8_t *mode_start;
    const uint8_t *mode_end;
    size_t filename_length;
    size_t mode_length;
    char mode_text[32];

    if (packet == NULL || request == NULL || packet_length < 4U ||
        read_opcode(packet, packet_length, &opcode) != 0 ||
        (opcode != OP_RRQ && opcode != OP_WRQ)) {
        return -1;
    }

    /* memchr is used because the packet fields are separated by zero bytes. */
    filename_start = packet + 2U;
    filename_end = memchr(filename_start, '\0', packet_length - 2U);
    if (filename_end == NULL || filename_end == filename_start) {
        return -1;
    }

    mode_start = filename_end + 1U;
    if (mode_start >= packet + packet_length) {
        return -1;
    }

    mode_end = memchr(mode_start, '\0',
                      (size_t)((packet + packet_length) - mode_start));
    if (mode_end == NULL || mode_end == mode_start ||
        mode_end + 1U != packet + packet_length) {
        return -1;
    }

    filename_length = (size_t)(filename_end - filename_start);
    mode_length = (size_t)(mode_end - mode_start);
    if (filename_length > MAX_FILENAME_SIZE || mode_length >= sizeof(mode_text)) {
        return -1;
    }

    memcpy(request->filename, filename_start, filename_length);
    request->filename[filename_length] = '\0';

    memcpy(mode_text, mode_start, mode_length);
    mode_text[mode_length] = '\0';

    if (mode_from_name(mode_text, &request->mode) != 0) {
        return -1;
    }

    request->opcode = (OpCode)opcode;
    return 0;
}

/* Builds a DATA packet with a block number and up to 512 data bytes. */
size_t build_data(uint8_t *packet, size_t packet_size, uint16_t block_number,
                  const uint8_t *data, size_t data_length)
{
    if (packet == NULL || data_length > DATA_SIZE ||
        packet_size < 4U + data_length ||
        (data == NULL && data_length != 0U)) {
        return 0U;
    }

    put_16(packet, OP_DATA);
    put_16(packet + 2U, block_number);

    if (data_length > 0U) {
        memcpy(packet + 4U, data, data_length);
    }

    return 4U + data_length;
}

/* Validates a DATA packet and returns pointers to its block number and data. */
int read_data(const uint8_t *packet, size_t packet_length,
              uint16_t *block_number, const uint8_t **data,
              size_t *data_length)
{
    uint16_t opcode;

    if (packet == NULL || block_number == NULL || data == NULL ||
        data_length == NULL || packet_length < 4U ||
        packet_length > MAX_PACKET_SIZE ||
        read_opcode(packet, packet_length, &opcode) != 0 ||
        opcode != OP_DATA) {
        return -1;
    }

    *block_number = get_16(packet + 2U);
    *data = packet + 4U;
    *data_length = packet_length - 4U;
    return 0;
}

/* Builds the four-byte ACK packet for a specific block number. */
size_t build_ack(uint8_t *packet, size_t packet_size, uint16_t block_number)
{
    if (packet == NULL || packet_size < 4U) {
        return 0U;
    }

    put_16(packet, OP_ACK);
    put_16(packet + 2U, block_number);
    return 4U;
}

/* Validates an ACK packet and returns the acknowledged block number. */
int read_ack(const uint8_t *packet, size_t packet_length,
             uint16_t *block_number)
{
    uint16_t opcode;

    if (packet == NULL || block_number == NULL || packet_length != 4U ||
        read_opcode(packet, packet_length, &opcode) != 0 ||
        opcode != OP_ACK) {
        return -1;
    }

    *block_number = get_16(packet + 2U);
    return 0;
}

/* Builds an ERROR packet containing an error code and readable message. */
size_t build_error(uint8_t *packet, size_t packet_size, uint16_t error_code,
                   const char *message)
{
    size_t message_length;
    size_t required_size;

    if (packet == NULL || message == NULL) {
        return 0U;
    }

    message_length = strlen(message);
    required_size = 4U + message_length + 1U;
    if (required_size > packet_size) {
        return 0U;
    }

    put_16(packet, OP_ERROR);
    put_16(packet + 2U, error_code);
    memcpy(packet + 4U, message, message_length + 1U);      /* Includes the final zero byte. */

    return required_size;
}

/* Validates an ERROR packet and copies its error code and message. */
int read_error(const uint8_t *packet, size_t packet_length,
               uint16_t *error_code, char *message, size_t message_size)
{
    uint16_t opcode;
    const uint8_t *zero_byte;
    size_t message_length;

    if (packet == NULL || error_code == NULL || message == NULL ||
        message_size == 0U || packet_length < 5U ||
        read_opcode(packet, packet_length, &opcode) != 0 ||
        opcode != OP_ERROR) {
        return -1;
    }

    zero_byte = memchr(packet + 4U, '\0', packet_length - 4U);
    if (zero_byte == NULL || zero_byte + 1U != packet + packet_length) {
        return -1;
    }

    message_length = (size_t)(zero_byte - (packet + 4U));
    if (message_length >= message_size) {
        message_length = message_size - 1U;
    }

    *error_code = get_16(packet + 2U);
    memcpy(message, packet + 4U, message_length);
    message[message_length] = '\0';
    return 0;
}
