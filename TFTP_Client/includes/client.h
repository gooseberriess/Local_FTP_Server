#ifndef CLIENT_H
#define CLIENT_H

#include "tftp.h"

#include <netinet/in.h>
#include <stdint.h>

typedef struct {
    int connected;
    struct sockaddr_in server_address;
    uint16_t server_port;
    TransferMode mode;
} ClientState;

void print_commands(void);
int command_loop(ClientState *client);
int set_server_address(ClientState *client, const char *ip_address);
int get_file_from_server(const ClientState *client, const char *filename);
int put_file_on_server(const ClientState *client, const char *path);

#endif
