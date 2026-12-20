#ifndef SERVER_H
#define SERVER_H

#include "tftp.h"

#include <netinet/in.h>
#include <stdint.h>

int run_server(uint16_t listen_port);
void handle_request(int transfer_socket, uint16_t transfer_port,
                    const struct sockaddr_in *client,
                    const RequestPacket *request);

#endif
