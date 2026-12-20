#ifndef PACKET_H
#define PACKET_H

#include "tftp.h"

#include <stddef.h>
#include <stdint.h>

size_t build_request(uint8_t *packet, size_t packet_size, OpCode opcode,
                     const char *filename, TransferMode mode);
int read_request(const uint8_t *packet, size_t packet_length,
                 RequestPacket *request);

size_t build_data(uint8_t *packet, size_t packet_size, uint16_t block_number,
                  const uint8_t *data, size_t data_length);
int read_data(const uint8_t *packet, size_t packet_length,
              uint16_t *block_number, const uint8_t **data,
              size_t *data_length);

size_t build_ack(uint8_t *packet, size_t packet_size, uint16_t block_number);
int read_ack(const uint8_t *packet, size_t packet_length,
             uint16_t *block_number);

size_t build_error(uint8_t *packet, size_t packet_size, uint16_t error_code,
                   const char *message);
int read_error(const uint8_t *packet, size_t packet_length,
               uint16_t *error_code, char *message, size_t message_size);

int read_opcode(const uint8_t *packet, size_t packet_length,
                uint16_t *opcode);

#endif
