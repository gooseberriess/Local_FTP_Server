#include "server.h"
#include "server_config.h"
#include "network.h"
#include "packet.h"

#include <arpa/inet.h>
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

/* Stores enough information to identify a repeated initial request. */
typedef struct {
    int used;
    pid_t child_pid;
    struct sockaddr_in client;
    RequestPacket request;
} ActiveTransfer;

static volatile sig_atomic_t child_finished = 0;
static ActiveTransfer active_transfers[MAX_ACTIVE_TRANSFERS];

/* Records that a child changed state; waitpid is called later in normal code. */
static void child_signal_handler(int signal_number)
{
    (void)signal_number;
    child_finished = 1;
}

/* Marks the active-transfer entry belonging to a finished child as free. */
static void remove_transfer(pid_t child_pid)
{
    size_t index;

    for (index = 0U; index < MAX_ACTIVE_TRANSFERS; ++index) {
        if (active_transfers[index].used &&
            active_transfers[index].child_pid == child_pid) {
            active_transfers[index].used = 0;
            return;
        }
    }
}

/* Collects finished child processes so they do not remain as zombies. */
static void collect_finished_children(void)
{
    pid_t child_pid;

    child_finished = 0;
    while ((child_pid = waitpid(-1, NULL, WNOHANG)) > 0) {
        remove_transfer(child_pid);
    }
}

/* Checks whether a newly received request already has a running child. */
static int request_is_already_active(const struct sockaddr_in *client,
                                     const RequestPacket *request)
{
    size_t index;

    for (index = 0U; index < MAX_ACTIVE_TRANSFERS; ++index) {
        ActiveTransfer *transfer = &active_transfers[index];

        if (transfer->used && same_address(&transfer->client, client) &&
            transfer->request.opcode == request->opcode &&
            transfer->request.mode == request->mode &&
            strcmp(transfer->request.filename, request->filename) == 0) {
            return 1;
        }
    }

    return 0;
}

/* Returns an unused entry where information about a new child can be stored. */
static ActiveTransfer *get_free_transfer_entry(void)
{
    size_t index;

    for (index = 0U; index < MAX_ACTIVE_TRANSFERS; ++index) {
        if (!active_transfers[index].used) {
            return &active_transfers[index];
        }
    }

    return NULL;
}

/* Installs the SIGCHLD handler used to clean up completed child processes. */
static int install_child_handler(void)
{
    struct sigaction action;

    memset(&action, 0, sizeof(action));
    action.sa_handler = child_signal_handler;
    sigemptyset(&action.sa_mask);
    action.sa_flags = SA_NOCLDSTOP;

    return sigaction(SIGCHLD, &action, NULL);
}

/* Creates the permanent UDP socket that receives all RRQ and WRQ packets. */
static int create_listening_socket(uint16_t listen_port)
{
    int socket_fd;
    struct sockaddr_in server_address;

    socket_fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (socket_fd < 0) {
        return -1;
    }

    memset(&server_address, 0, sizeof(server_address));
    server_address.sin_family = AF_INET;
    server_address.sin_addr.s_addr = htonl(INADDR_ANY);
    server_address.sin_port = htons(listen_port);

    if (bind(socket_fd, (struct sockaddr *)&server_address,
             sizeof(server_address)) != 0) {
        close(socket_fd);
        return -1;
    }

    return socket_fd;
}

/*
 * Finds an available UDP transfer port. The socket is bound before fork so
 * two requests cannot accidentally receive the same port.
 */
static int create_transfer_socket(uint16_t *next_port,
                                  uint16_t *selected_port)
{
    unsigned int attempt;
    unsigned int number_of_ports =
        LAST_TRANSFER_PORT - FIRST_TRANSFER_PORT + 1U;

    for (attempt = 0U; attempt < number_of_ports; ++attempt) {
        int socket_fd;
        struct sockaddr_in address;
        uint16_t candidate = *next_port;

        if (candidate == LAST_TRANSFER_PORT) {
            *next_port = FIRST_TRANSFER_PORT;
        } else {
            *next_port = (uint16_t)(candidate + 1U);
        }

        socket_fd = socket(AF_INET, SOCK_DGRAM, 0);
        if (socket_fd < 0) {
            return -1;
        }

        memset(&address, 0, sizeof(address));
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_ANY);
        address.sin_port = htons(candidate);

        if (bind(socket_fd, (struct sockaddr *)&address,
                 sizeof(address)) == 0) {
            *selected_port = candidate;
            return socket_fd;
        }

        close(socket_fd);
        if (errno != EADDRINUSE && errno != EACCES) {
            return -1;
        }
    }

    errno = EADDRINUSE;
    return -1;
}

/*
 * Runs forever on the common request port. Every valid request receives a
 * separate child process and a transfer port beginning at 20000.
 */
int run_server(uint16_t listen_port)
{
    int listening_socket;
    uint16_t next_transfer_port = FIRST_TRANSFER_PORT;

    if (create_folder(SERVER_FOLDER) != 0) {
        perror("create server_files folder");
        return -1;
    }

    if (install_child_handler() != 0) {
        perror("install child handler");
        return -1;
    }

    listening_socket = create_listening_socket(listen_port);
    if (listening_socket < 0) {
        perror("create server socket");
        return -1;
    }

    setvbuf(stdout, NULL, _IOLBF, 0U);                     /* Prints each status line immediately. */
    printf("TFTP server listening on UDP port %u\n", listen_port);
    printf("Files sent and received from: ./%s\n", SERVER_FOLDER);
    printf("Transfer ports: %u to %u\n",
           FIRST_TRANSFER_PORT, LAST_TRANSFER_PORT);

    for (;;) {
        uint8_t packet[MAX_REQUEST_SIZE];
        struct sockaddr_in client;
        socklen_t client_size = sizeof(client);
        ssize_t packet_length;
        RequestPacket request;
        ActiveTransfer *transfer_entry;
        int transfer_socket;
        uint16_t transfer_port;
        pid_t child_pid;
        char client_text[64];

        if (child_finished) {
            collect_finished_children();
        }

        packet_length = recvfrom(listening_socket, packet, sizeof(packet), 0,
                                 (struct sockaddr *)&client, &client_size);
        if (packet_length < 0) {
            if (errno == EINTR) {
                continue;
            }
            perror("receive request");
            continue;
        }

        if (read_request(packet, (size_t)packet_length, &request) != 0 ||
            !valid_filename(request.filename)) {
            (void)send_error_packet(listening_socket, &client,
                                    ERROR_ILLEGAL_OPERATION,
                                    "Invalid request or filename");
            continue;
        }

        if (child_finished) {
            collect_finished_children();
        }

        /* The running child will retransmit DATA 1 or ACK 0 after its timeout. */
        if (request_is_already_active(&client, &request)) {
            continue;
        }

        transfer_entry = get_free_transfer_entry();
        if (transfer_entry == NULL) {
            (void)send_error_packet(listening_socket, &client,
                                    ERROR_NOT_DEFINED,
                                    "Server is busy");
            continue;
        }

        transfer_socket = create_transfer_socket(&next_transfer_port,
                                                  &transfer_port);
        if (transfer_socket < 0) {
            perror("create transfer socket");
            (void)send_error_packet(listening_socket, &client,
                                    ERROR_NOT_DEFINED,
                                    "No transfer port is available");
            continue;
        }

        child_pid = fork();
        if (child_pid < 0) {
            perror("fork");
            close(transfer_socket);
            (void)send_error_packet(listening_socket, &client,
                                    ERROR_NOT_DEFINED,
                                    "Unable to create child process");
            continue;
        }

        if (child_pid == 0) {
            close(listening_socket);                       /* The child uses only its transfer socket. */
            handle_request(transfer_socket, transfer_port,
                           &client, &request);
            close(transfer_socket);
            _exit(EXIT_SUCCESS);
        }

        close(transfer_socket);                            /* The parent continues using only the common socket. */
        transfer_entry->used = 1;
        transfer_entry->child_pid = child_pid;
        transfer_entry->client = client;
        transfer_entry->request = request;

        address_to_text(&client, client_text, sizeof(client_text));
        printf("%s request from %s: %s, child %ld, transfer port %u\n",
               request.opcode == OP_RRQ ? "GET" : "PUT",
               client_text, request.filename, (long)child_pid,
               transfer_port);
    }
}
