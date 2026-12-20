#ifndef TFTP_H
#define TFTP_H

#include <stddef.h>
#include <stdint.h>

#define DATA_SIZE 512U
#define MAX_PACKET_SIZE (4U + DATA_SIZE)
#define MAX_REQUEST_SIZE 1024U
#define MAX_FILENAME_SIZE 255U
#define MAX_ERROR_MESSAGE 255U
#define DEFAULT_SERVER_PORT 1069U
#define TIMEOUT_MILLISECONDS 2000
#define MAX_RETRIES 5

/* These mode numbers match the project specification. */
typedef enum {
    MODE_NORMAL = 0,
    MODE_OCTET = 1,
    MODE_NETASCII = 2
} TransferMode;

typedef enum {
    OP_RRQ = 1,
    OP_WRQ = 2,
    OP_DATA = 3,
    OP_ACK = 4,
    OP_ERROR = 5
} OpCode;

typedef enum {
    ERROR_NOT_DEFINED = 0,
    ERROR_FILE_NOT_FOUND = 1,
    ERROR_ACCESS_VIOLATION = 2,
    ERROR_DISK_FULL = 3,
    ERROR_ILLEGAL_OPERATION = 4,
    ERROR_UNKNOWN_TRANSFER_ID = 5,
    ERROR_FILE_EXISTS = 6,
    ERROR_NO_SUCH_USER = 7
} ErrorCode;

typedef struct {
    OpCode opcode;
    char filename[MAX_FILENAME_SIZE + 1U];
    TransferMode mode;
} RequestPacket;

#endif
