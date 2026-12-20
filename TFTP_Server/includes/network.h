#ifndef NETWORK_H
#define NETWORK_H

#include "tftp.h"

#include <netinet/in.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

const char *mode_name(TransferMode mode);
int mode_from_name(const char *name, TransferMode *mode);
size_t mode_block_size(TransferMode mode);

int valid_filename(const char *filename);
const char *filename_from_path(const char *path);
int create_folder(const char *path);

int same_address(const struct sockaddr_in *first,
                 const struct sockaddr_in *second);
ssize_t receive_with_timeout(int socket_fd, void *buffer, size_t buffer_size,
                             struct sockaddr_in *sender, int timeout_ms);
int send_error_packet(int socket_fd, const struct sockaddr_in *receiver,
                      uint16_t error_code, const char *message);
void address_to_text(const struct sockaddr_in *address, char *text,
                     size_t text_size);

#endif
