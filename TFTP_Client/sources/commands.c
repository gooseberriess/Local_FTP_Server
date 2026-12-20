#include "client.h"
#include "network.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Moves a pointer past any spaces at the beginning of a string. */
static char *skip_spaces(char *text)
{
    while (*text != '\0' && isspace((unsigned char)*text)) {
        ++text;
    }

    return text;
}

/* Removes spaces and the newline character from the end of a string. */
static void remove_trailing_spaces(char *text)
{
    size_t length = strlen(text);

    while (length > 0U && isspace((unsigned char)text[length - 1U])) {
        text[--length] = '\0';
    }
}

/* Displays all commands supported by the interactive client. */
void print_commands(void)
{
    puts("Commands:");
    puts("  connect <IPv4-address>");
    puts("  get <filename>");
    puts("  put <full-or-relative-file-path>");
    puts("  mode <0|1|2>");
    puts("  help");
    puts("  bye");
}

/* Reads and performs client commands until the user enters bye. */
int command_loop(ClientState *client)
{
    char line[1024];

    for (;;) {
        char *command;
        char *argument;
        char *separator;

        printf("tftp> ");
        fflush(stdout);

        if (fgets(line, sizeof(line), stdin) == NULL) {
            putchar('\n');
            break;
        }

        remove_trailing_spaces(line);
        command = skip_spaces(line);
        if (*command == '\0') {
            continue;
        }

        separator = command;
        while (*separator != '\0' &&
               !isspace((unsigned char)*separator)) {
            ++separator;
        }

        if (*separator != '\0') {
            *separator++ = '\0';                           /* Splits the command word from its argument. */
        }

        argument = skip_spaces(separator);
        remove_trailing_spaces(argument);

        if (strcmp(command, "connect") == 0) {
            if (*argument == '\0') {
                puts("Usage: connect <IPv4-address>");
            } else {
                (void)set_server_address(client, argument);
            }
        } else if (strcmp(command, "get") == 0) {
            if (!client->connected) {
                puts("Use connect <IPv4-address> first.");
            } else if (*argument == '\0') {
                puts("Usage: get <filename>");
            } else {
                (void)get_file_from_server(client, argument);
            }
        } else if (strcmp(command, "put") == 0) {
            if (!client->connected) {
                puts("Use connect <IPv4-address> first.");
            } else if (*argument == '\0') {
                puts("Usage: put <file-path>");
            } else {
                (void)put_file_on_server(client, argument);
            }
        } else if (strcmp(command, "mode") == 0) {
            char *end;
            long selected_mode;

            selected_mode = strtol(argument, &end, 10);
            if (*argument == '\0' || *end != '\0' ||
                selected_mode < 0L || selected_mode > 2L) {
                puts("Mode must be 0, 1, or 2.");
            } else {
                client->mode = (TransferMode)selected_mode;
                printf("Mode set to %ld (%s).\n",
                       selected_mode, mode_name(client->mode));
            }
        } else if (strcmp(command, "help") == 0) {
            print_commands();
        } else if (strcmp(command, "bye") == 0) {
            break;
        } else {
            printf("Unknown command: %s\n", command);
            print_commands();
        }
    }

    return 0;
}
