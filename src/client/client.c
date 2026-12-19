/**
 * @file client.c
 * @brief Implements the interactive and scripted P2P client commands.
 */

#include "config.h"
#include "client_session.h"
#include "peer_server.h"
#include "protocol.h"

#include <arpa/inet.h>
#include <errno.h>
#include <inttypes.h>
#include <openssl/crypto.h>
#include <poll.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>

#define DEFAULT_CONFIG "config.txt"
#define DEFAULT_PEER_PORT 9001U

typedef struct {
    const char *ip;
    const char *config;
    const char *index;
    const char *downloads;
    uint16_t server_port;
    uint16_t peer_port;
} ClientOptions;

enum input_result { INPUT_END, INPUT_EMPTY, INPUT_ERROR, INPUT_CONTROL_FAILURE, INPUT_INVALID, INPUT_OK };

typedef struct {
    int control_failure_fd;
    ClientSignals *signals;
} InputContext;

/**
 * @brief Prints the client's options and defaults.
 * @param stream Output stream.
 * @param program Executable name.
 */
static void print_usage(FILE *stream, const char *program)
{
    fprintf(stream, "Usage: %s [--server IPv4] [--port 1..65535]\n"
                    "       [--peer-port 1..65535] [--config PATH]\n"
                    "       [--index PATH] [--downloads DIRECTORY]\n"
                    "       %s --help\n"
                    "Defaults: server %s:%u, peer port %u, config %s\n",
            program, program, DEFAULT_SERVER_IP, DEFAULT_SERVER_PORT,
            DEFAULT_PEER_PORT, DEFAULT_CONFIG);
}

/** @brief Prints the available client commands. */
static void print_commands(void)
{
    puts("register USER    Create an account\n"
         "login USER       Log in and publish saved shares\n"
         "logout           Log out and release the client ID\n"
         "share PATH       Save a local file and advertise it when logged in\n"
         "unshare NAME     Remove an advertisement and its local catalog entry\n"
         "shares           List local files as pending or announced\n"
         "search NAME      Find peers that share the exact filename\n"
         "download NUMBER  Download a result from the latest search\n"
         "help             Show commands\n"
         "quit             Close the connection and exit");
}

/**
 * @brief Parses a nonzero decimal TCP port.
 * @param text NUL-terminated argument.
 * @param[out] port Parsed port in host byte order.
 * @return true when the number is valid.
 */
static bool parse_port(const char *text, uint16_t *port)
{
    uint64_t value;
    if (!protocol_parse_uint64(text, UINT16_MAX, &value) || value == 0)
        return false;
    *port = (uint16_t)value;
    return true;
}

/**
 * @brief Applies validated command-line option values.
 * @param argc Argument count.
 * @param argv Command-line arguments.
 * @param[in,out] options Default options replaced where flags are supplied.
 * @return true for a valid option list.
 */
static bool parse_options(int argc, char **argv, ClientOptions *options)
{
    for (int i = 1; i < argc; i += 2) {
        if (i + 1 == argc)
            return false;
        const char *option = argv[i];
        const char *value = argv[i + 1];
        if (strcmp(option, "--server") == 0)
            options->ip = value;
        else if (strcmp(option, "--config") == 0)
            options->config = value;
        else if (strcmp(option, "--index") == 0)
            options->index = value;
        else if (strcmp(option, "--downloads") == 0)
            options->downloads = value;
        else if (strcmp(option, "--port") == 0) {
            if (!parse_port(value, &options->server_port))
                return false;
        } else if (strcmp(option, "--peer-port") == 0) {
            if (!parse_port(value, &options->peer_port))
                return false;
        } else {
            return false;
        }
    }
    return true;
}

/**
 * @brief Reads one command or password line while monitoring cancellation.
 * @param[in,out] line Reusable input storage.
 * @param[in,out] capacity Allocated size of line, in bytes.
 * @param input Context for control failure and signal notifications.
 * @return The input outcome.
 * @note Consume the rest of a line after detecting an embedded NUL so it
 * cannot become a new command.
 */
static enum input_result read_input_line(char **line, size_t *capacity, const InputContext *input)
{
    size_t length = 0;
    bool invalid = false;
    int byte;
    for (;;) {
        struct pollfd descriptors[3] = {
            {STDIN_FILENO, POLLIN, 0}, {input->control_failure_fd, POLLIN, 0},
            {client_signals_fd(input->signals), POLLIN, 0}
        };
        int ready;
        do {
            ready = poll(descriptors, 3, -1);
        } while (ready < 0 && errno == EINTR);
        if (ready < 0)
            return INPUT_ERROR;
        if (descriptors[2].revents != 0) {
            errno = ECANCELED;
            return INPUT_ERROR;
        }
        if (descriptors[1].revents != 0)
            return INPUT_CONTROL_FAILURE;
        if (descriptors[0].revents & POLLNVAL) {
            errno = EBADF;
            return INPUT_ERROR;
        }
        byte = getchar();
        if (byte == '\n' || byte == EOF)
            break;
        if (byte == '\0')
            invalid = true;
        if (invalid)
            continue;
        if (*capacity == 0 || length == *capacity - 1) {
            if (*capacity > SIZE_MAX / 2) {
                errno = EOVERFLOW;
                return INPUT_ERROR;
            }
            size_t grown = *capacity == 0 ? 128 : *capacity * 2;
            char *buffer = malloc(grown);
            if (buffer == NULL)
                return INPUT_ERROR;
            if (*line != NULL) {
                memcpy(buffer, *line, length);
                OPENSSL_cleanse(*line, length);
                free(*line);
            }
            *line = buffer;
            *capacity = grown;
        }
        (*line)[length++] = (char)byte;
    }
    if (byte == EOF && ferror(stdin))
        return INPUT_ERROR;
    if (invalid)
        return INPUT_INVALID;
    if (length == 0)
        return byte == EOF ? INPUT_END : INPUT_EMPTY;
    if (byte == '\n' && (*line)[length - 1] == '\r')
        --length;
    (*line)[length] = '\0';
    return INPUT_OK;
}

/**
 * @brief Reads one password and restores terminal echo afterward.
 * @param[in,out] password Reusable password storage.
 * @param[in,out] capacity Allocated size of password, in bytes.
 * @param interactive Whether input comes from a terminal.
 * @param input Context for control failure and signal notifications.
 * @return The input outcome.
 */
static enum input_result read_password(char **password, size_t *capacity, bool interactive,
                                       const InputContext *input)
{
    if (!interactive)
        return read_input_line(password, capacity, input);

    struct termios terminal_settings;
    if (tcgetattr(STDIN_FILENO, &terminal_settings) < 0)
        return INPUT_ERROR;
    struct termios hidden = terminal_settings;
    hidden.c_lflag &= ~(ECHO | ECHONL);
    if (tcsetattr(STDIN_FILENO, TCSAFLUSH, &hidden) < 0)
        return INPUT_ERROR;

    fputs("Password: ", stdout);
    fflush(stdout);
    enum input_result result = read_input_line(password, capacity, input);
    int error = errno;
    /* Discard a partly entered password before restoring terminal echo. */
    if (client_signals_number(input->signals) != 0)
        tcflush(STDIN_FILENO, TCIFLUSH);
    int restored;
    do {
        restored = tcsetattr(STDIN_FILENO, TCSANOW, &terminal_settings);
    } while (restored < 0 && errno == EINTR);
    if (restored < 0)
        return INPUT_ERROR;
    putchar('\n');
    errno = error;
    return result;
}

/**
 * @brief Builds and sends one REGISTER or LOGIN request.
 * @param control_session Current control session.
 * @param registering true for REGISTER, false for LOGIN.
 * @param username CLI username argument.
 * @param interactive Whether to prompt for a password.
 * @param context Context for terminal input and cancellation.
 * @return The request outcome.
 */
static enum request_result run_account_command(ClientSession *control_session, bool registering,
                                           const char *username, bool interactive, const InputContext *context)
{
    bool username_valid = protocol_valid_username(username);
    char *password = NULL;
    size_t capacity = 0;
    enum input_result input = INPUT_INVALID;
    /* Scripted account commands with a username carry a separate password line. */
    if (username_valid || (!interactive && username != NULL))
        input = read_password(&password, &capacity, interactive, context);
    if (input != INPUT_OK || !username_valid || !protocol_valid_password(password)) {
        if (password != NULL) {
            OPENSSL_cleanse(password, capacity);
            free(password);
        }
        if (input == INPUT_CONTROL_FAILURE)
            return REQUEST_FAILED;
        if (input == INPUT_ERROR) {
            if (client_signals_number(context->signals) == 0)
                perror("Reading password");
            return REQUEST_FAILED;
        }
        if (input == INPUT_END) {
            fputs("Missing password.\n", stderr);
            return REQUEST_FAILED;
        }
        if (!username_valid)
            fputs("Username must contain letters, digits, or underscores.\n", stderr);
        else
            fprintf(stderr, "Password must contain at least %u printable ASCII characters without spaces.\n",
                    PASSWORD_MIN);
        return REQUEST_REJECTED;
    }

    const char *command = registering ? CMD_REGISTER : CMD_LOGIN;
    size_t length = strlen(command) + strlen(username) + strlen(password) + sizeof("  " CRLF);
    char *request = malloc(length);
    if (request != NULL)
        snprintf(request, length, "%s %s %s" CRLF, command, username, password);
    OPENSSL_cleanse(password, capacity);
    free(password);
    if (request == NULL) {
        perror("Preparing account request");
        return REQUEST_FAILED;
    }
    enum request_result result = client_session_account(control_session, request, length, registering);
    free(request);
    return result;
}

/**
 * @brief Runs the CLI on a persistent control connection.
 * @param control_session Current control session.
 * @param client_id Local numeric client ID.
 * @param peer_port Local peer listening port.
 * @param signals Client cancellation controller.
 * @return EXIT_SUCCESS after quit or normal EOF, otherwise EXIT_FAILURE.
 */
static int run_client(ClientSession *control_session, uint32_t client_id, uint16_t peer_port, ClientSignals *signals)
{
    bool interactive = isatty(STDIN_FILENO);
    InputContext input_context = {client_session_failure_fd(control_session), signals};
    if (interactive) {
        printf("Connected with client ID %" PRIu32 ". Peer listener on port %u.\n"
               "Type 'help' for commands.\n", client_id, (unsigned)peer_port);
    }

    char *line = NULL;
    size_t capacity = 0;
    int exit_status = EXIT_FAILURE;
    for (;;) {
        if (interactive) {
            fputs("p2p> ", stdout);
            fflush(stdout);
        }
        enum input_result input = read_input_line(&line, &capacity, &input_context);
        if (input == INPUT_END) {
            exit_status = client_session_failed(control_session) ? EXIT_FAILURE : EXIT_SUCCESS;
            break;
        }
        if (input == INPUT_CONTROL_FAILURE)
            break;
        if (input == INPUT_ERROR) {
            if (client_signals_number(signals) == 0)
                perror("Reading command");
            break;
        }
        if (input == INPUT_INVALID) {
            fputs("Invalid input line.\n", stderr);
            continue;
        }
        if (input == INPUT_EMPTY || *line == '\0')
            continue;
        if (client_session_failed(control_session))
            break;

        char *argument = strchr(line, ' ');
        if (argument != NULL) {
            *argument = '\0';
            ++argument;
        }
        bool registering = strcmp(line, "register") == 0;
        enum request_result result = REQUEST_REJECTED;
        if (registering || strcmp(line, "login") == 0) {
            result = run_account_command(control_session, registering, argument, interactive, &input_context);
        } else if (strcmp(line, "share") == 0) {
            result = client_session_share(control_session, argument);
        } else if (strcmp(line, "unshare") == 0) {
            result = client_session_unshare(control_session, argument);
        } else if (strcmp(line, "search") == 0) {
            result = client_session_search(control_session, argument);
        } else if (strcmp(line, "download") == 0) {
            result = client_session_download(control_session, argument);
        } else if (argument != NULL) {
            fputs("Unexpected argument. Type 'help' for commands.\n", stderr);
        } else if (strcmp(line, "logout") == 0) {
            result = client_session_logout(control_session);
        } else if (strcmp(line, "shares") == 0) {
            client_session_list_shares(control_session);
        } else if (strcmp(line, "help") == 0) {
            print_commands();
        } else if (strcmp(line, "quit") == 0) {
            exit_status = EXIT_SUCCESS;
            break;
        } else {
            fputs("Unknown command. Type 'help' for commands.\n", stderr);
        }
        if (result == REQUEST_FAILED)
            break;
    }
    free(line);
    return exit_status;
}

/**
 * @brief Starts the client, runs the CLI, and releases owned resources.
 * @param argc Argument count.
 * @param argv Command-line arguments.
 * @return Process exit status, or 128 plus the handled signal number.
 */
int main(int argc, char **argv)
{
    ClientOptions options = {DEFAULT_SERVER_IP, DEFAULT_CONFIG, "index.txt", ".",
                              DEFAULT_SERVER_PORT, DEFAULT_PEER_PORT};
    if (argc == 2 && strcmp(argv[1], "--help") == 0) {
        print_usage(stdout, argv[0]);
        print_commands();
        return EXIT_SUCCESS;
    }
    if (!parse_options(argc, argv, &options)) {
        print_usage(stderr, argv[0]);
        return EXIT_FAILURE;
    }

    struct in_addr address;
    if (inet_pton(AF_INET, options.ip, &address) != 1) {
        fputs("Invalid server IPv4 address.\n", stderr);
        return EXIT_FAILURE;
    }

    ClientSignals *signals = client_signals_start();
    if (signals == NULL) {
        perror("Preparing client signals");
        return EXIT_FAILURE;
    }
    int result = EXIT_FAILURE;
    int peer_listener = -1, control_fd = -1;
    SharedIndex *index = NULL;
    PeerServer *peer_server = NULL;
    ClientSession *control_session = NULL;
    uint32_t client_id;
    if (config_load_client_id(options.config, &client_id) != 0) {
        fprintf(stderr, "Client ID file %s: %s\n", options.config, strerror(errno));
        goto cleanup;
    }
    peer_listener = peer_server_open_listener(options.peer_port);
    if (peer_listener < 0) {
        fprintf(stderr, "Starting peer listener on port %u: %s\n",
                (unsigned)options.peer_port, strerror(errno));
        goto cleanup;
    }

    index = shared_index_load(options.index);
    if (index == NULL) {
        fprintf(stderr, "Shared-file index %s: %s\n", options.index, strerror(errno));
        goto cleanup;
    }
    control_fd = file_connect_ipv4(options.ip, options.server_port, signals);
    if (control_fd < 0) {
        fprintf(stderr, "Connecting to %s:%u: %s\n", options.ip,
                (unsigned)options.server_port, strerror(errno));
        goto cleanup;
    }

    setvbuf(stdout, NULL, _IOLBF, 0);
    /* Input polling must see every byte, including redirected multi-line input. */
    setvbuf(stdin, NULL, _IONBF, 0);
    peer_server = peer_server_start(peer_listener, index, client_id);
    if (peer_server == NULL) {
        perror("Starting peer workers");
        goto cleanup;
    }
    const DownloadPaths downloads = {options.downloads, options.config, options.index};
    control_session = client_session_start(control_fd, client_id, options.peer_port, index, &downloads, signals);
    if (control_session == NULL) {
        if (errno != EPROTO)
            perror("Starting control session");
        goto cleanup;
    }
    result = run_client(control_session, client_id, options.peer_port, signals);
cleanup:
    client_session_stop(control_session);
    peer_server_stop(peer_server);
    client_signals_close_socket(signals, control_fd);
    shared_index_destroy(index);
    if (peer_listener >= 0)
        close(peer_listener);
    int number = client_signals_stop(signals);
    if (number != 0)
        return 128 + number;
    return result;
}
