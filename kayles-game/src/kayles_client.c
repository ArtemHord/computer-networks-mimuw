#include <arpa/inet.h>
#include <errno.h>
#include <getopt.h>
#include <inttypes.h>
#include <limits.h>
#include <netdb.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>
#include <unistd.h>

#include "common.h"
#include "err.h"
#include "kayles_common.h"

typedef struct {
    const char *address;
    uint16_t    port;
    int         timeout;
    size_t      wire_len;
    uint8_t     wire[MSG_MOVE_SIZE];
} client_config_t;

static int parse_client_timeout(const char *s) {
    char *end;
    errno = 0;
    long v = strtol(s, &end, 10);
    if (errno != 0 || *end != '\0' || v < 1 || v > 99) {
        fatal("%s is not a valid client timeout (1-99)", s);
    }
    return (int)v;
}

static uint16_t parse_client_port(const char *s) {
    uint16_t p = read_port(s);
    if (p == 0) {
        fatal("client port must be 1-65535");
    }
    return p;
}

// Parses a decimal non-negative integer that fits into a uint32_t.
static uint32_t parse_u32(const char *s, const char *field) {
    if (*s == '\0') {
        fatal("empty value for field %s", field);
    }
    char *end;
    errno = 0;
    unsigned long long v = strtoull(s, &end, 10);
    if (errno != 0 || *end != '\0' || v > UINT32_MAX) {
        fatal("%s is not a valid value for %s", s, field);
    }
    return (uint32_t)v;
}

static uint8_t parse_u8(const char *s, const char *field) {
    uint32_t v = parse_u32(s, field);
    if (v > UINT8_MAX) {
        fatal("%s is out of range for %s (0-255)", s, field);
    }
    return (uint8_t)v;
}

// Splits input on '/' in-place. Returns the number of produced tokens,
// writing pointers into tokens[]. Caller provides a mutable copy of the input.
static size_t split_slash(char *s, char **tokens, size_t max_tokens) {
    size_t n = 0;
    tokens[n++] = s;
    for (char *p = s; *p != '\0'; p++) {
        if (*p == '/') {
            *p = '\0';
            if (n >= max_tokens) {
                fatal("too many fields in -m message");
            }
            tokens[n++] = p + 1;
        }
    }
    return n;
}

static void encode_message(const char *spec, client_config_t *cfg) {
    char *copy = strdup(spec);
    if (copy == NULL) {
        syserr("strdup");
    }
    char *tok[5] = {0};
    size_t n = split_slash(copy, tok, 5);
    if (n < 2) {
        fatal("message must contain at least msg_type/player_id");
    }
    uint8_t msg_type = parse_u8(tok[0], "msg_type");
    int expected = expected_client_msg_size(msg_type);
    if (expected < 0) {
        fatal("unknown msg_type %u", msg_type);
    }
    uint32_t player_id = parse_u32(tok[1], "player_id");
    if (player_id == 0) {
        fatal("player_id must be non-zero");
    }

    size_t need_fields;
    switch (msg_type) {
        case MSG_JOIN:                      need_fields = 2; break;
        case MSG_KEEP_ALIVE: case MSG_GIVE_UP: need_fields = 3; break;
        case MSG_MOVE_1:     case MSG_MOVE_2:  need_fields = 4; break;
        default: need_fields = 0; break;
    }
    if (n != need_fields) {
        fatal("msg_type %u expects %zu fields, got %zu", msg_type, need_fields, n);
    }

    cfg->wire[0] = msg_type;
    uint32_t be = htonl(player_id);
    memcpy(cfg->wire + 1, &be, 4);
    if (msg_type != MSG_JOIN) {
        uint32_t game_id = parse_u32(tok[2], "game_id");
        be = htonl(game_id);
        memcpy(cfg->wire + 5, &be, 4);
    }
    if (msg_type == MSG_MOVE_1 || msg_type == MSG_MOVE_2) {
        cfg->wire[9] = parse_u8(tok[3], "pawn");
    }
    cfg->wire_len = (size_t)expected;
    free(copy);
}

static void parse_client_args(int argc, char **argv, client_config_t *cfg) {
    const char *a_str = NULL, *p_str = NULL, *m_str = NULL, *t_str = NULL;
    int opt;
    while ((opt = getopt(argc, argv, "a:p:m:t:")) != -1) {
        switch (opt) {
            case 'a': a_str = optarg; break;
            case 'p': p_str = optarg; break;
            case 'm': m_str = optarg; break;
            case 't': t_str = optarg; break;
            default:
                fatal("usage: %s -a address -p port -m message -t timeout", argv[0]);
        }
    }
    if (optind != argc) {
        fatal("unexpected positional argument: %s", argv[optind]);
    }
    if (!a_str || !p_str || !m_str || !t_str) {
        fatal("missing required option (need -a, -p, -m, -t)");
    }
    cfg->address = a_str;
    cfg->port    = parse_client_port(p_str);
    cfg->timeout = parse_client_timeout(t_str);
    encode_message(m_str, cfg);
}

static const char *status_name(uint8_t status) {
    switch (status) {
        case STATUS_WAITING: return "WAITING_FOR_OPPONENT";
        case STATUS_TURN_A:  return "TURN_A";
        case STATUS_TURN_B:  return "TURN_B";
        case STATUS_WIN_A:   return "WIN_A";
        case STATUS_WIN_B:   return "WIN_B";
        default:             return "UNKNOWN";
    }
}

static void print_game_state(const uint8_t *buf, size_t n) {
    if (n < GAME_STATE_HEADER_SIZE + 1) {
        printf("Malformed MSG_GAME_STATE (len=%zu)\n", n);
        return;
    }
    uint32_t game_id, pa, pb;
    memcpy(&game_id, buf + 0, 4); game_id = ntohl(game_id);
    memcpy(&pa,      buf + 4, 4); pa = ntohl(pa);
    memcpy(&pb,      buf + 8, 4); pb = ntohl(pb);
    uint8_t status   = buf[12];
    uint8_t max_pawn = buf[13];

    size_t expected = GAME_STATE_HEADER_SIZE + pawn_row_bytes(max_pawn);
    if (n < expected) {
        printf("Malformed MSG_GAME_STATE: too short (%zu < %zu)\n", n, expected);
        return;
    }

    printf("GAME_STATE\n");
    printf("  game_id: %" PRIu32 "\n", game_id);
    printf("  player_a_id: %" PRIu32 "\n", pa);
    if (pb == 0) {
        printf("  player_b_id: (none)\n");
    } else {
        printf("  player_b_id: %" PRIu32 "\n", pb);
    }
    printf("  status: %s\n", status_name(status));
    printf("  max_pawn: %u\n", max_pawn);
    printf("  pawn_row: ");
    const uint8_t *row = buf + GAME_STATE_HEADER_SIZE;
    for (unsigned i = 0; i <= max_pawn; i++) {
        putchar((row[i / 8] & (0x80u >> (i % 8))) ? '1' : '0');
    }
    putchar('\n');
}

static void print_wrong_msg(const uint8_t *buf, size_t n) {
    if (n < WRONG_MSG_SIZE) {
        printf("Malformed MSG_WRONG_MSG (len=%zu)\n", n);
        return;
    }
    printf("WRONG_MSG\n");
    printf("  error_index: %u\n", buf[13]);
    printf("  orig_bytes: ");
    for (size_t i = 0; i < WRONG_MSG_ORIG_BYTES; i++) {
        printf("%02x", buf[i]);
    }
    putchar('\n');
}

static void print_response(const uint8_t *buf, size_t n) {
    if (n == WRONG_MSG_SIZE && buf[12] == STATUS_WRONG) {
        print_wrong_msg(buf, n);
    } else {
        print_game_state(buf, n);
    }
}

static int create_client_socket(const client_config_t *cfg) {
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        syserr("socket");
    }
    struct timeval tv = { .tv_sec = cfg->timeout, .tv_usec = 0 };
    if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) < 0) {
        syserr("setsockopt SO_RCVTIMEO");
    }
    struct sockaddr_in server = get_server_address(cfg->address, cfg->port);
    if (connect(fd, (const struct sockaddr *)&server, sizeof(server)) < 0) {
        syserr("connect");
    }
    return fd;
}

int main(int argc, char **argv) {
    client_config_t cfg = {0};
    parse_client_args(argc, argv, &cfg);

    int fd = create_client_socket(&cfg);
    ssize_t sent = send(fd, cfg.wire, cfg.wire_len, 0);
    if (sent < 0) {
        syserr("send");
    }
    if ((size_t)sent != cfg.wire_len) {
        fatal("short send: %zd of %zu", sent, cfg.wire_len);
    }

    uint8_t buf[1500];
    ssize_t got = recv(fd, buf, sizeof(buf), 0);
    if (got < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            printf("No response received from server within %d s\n",
                   cfg.timeout);
        } else if (errno == ECONNREFUSED) {
            // ICMP port unreachable from the server host: treat as no response.
            printf("No response from server (port unreachable)\n");
        } else {
            syserr("recv");
        }
        close(fd);
        return 0;
    }
    print_response(buf, (size_t)got);
    close(fd);
    return 0;
}
