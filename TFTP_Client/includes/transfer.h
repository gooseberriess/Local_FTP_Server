#ifndef TRANSFER_H
#define TRANSFER_H

#include "tftp.h"

#include <netinet/in.h>
#include <stdio.h>
#include <stdint.h>
#include <sys/types.h>

int send_file(int socket_fd, const struct sockaddr_in *receiver,
              FILE *file, TransferMode mode);

int receive_file(int socket_fd, const struct sockaddr_in *sender,
                 FILE *file, TransferMode mode, uint16_t last_ack_block,
                 const uint8_t *first_packet, ssize_t first_packet_length);

#endif
