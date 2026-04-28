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
#include <time.h>
#include <unistd.h>

#include "common.h"
#include "err.h"
#include "kayles_common.h"

// Maximum size of a datagram we need to accept. Any client message longer than
// MSG_MOVE_SIZE is oversized, but we still read up to this buffer to detect it.
#define RECV_BUF_SIZE 1500

typedef struct {
    const char *pawn_row_str;
    const char *address;
    uint16_t    port;
    int         timeout;
    uint8_t     max_pawn;
    uint8_t     initial_row[MAX_PAWN_BYTES];
} server_config_t;

typedef struct server_game {
    game_state_t state;
    time_t       last_activity_a;
    time_t       last_activity_b;
    time_t       finished_at;
    struct server_game *next;
} server_game_t;

typedef struct {
    server_game_t *games;          // singly linked list head
    server_game_t *waiting;        // current WAITING_FOR_OPPONENT game, or NULL
    uint32_t       next_game_id;   // monotonic counter
    bool           game_id_exhausted;
    int            timeout;
    uint8_t        max_pawn;
    const uint8_t *initial_row;
} game_registry_t;

static server_game_t *registry_find(game_registry_t *reg, uint32_t game_id) {
    for (server_game_t *g = reg->games; g != NULL; g = g->next) {
        if (g->state.game_id == game_id) {
            return g;
        }
    }
    return NULL;
}

static server_game_t *registry_create_waiting(game_registry_t *reg,
                                              uint32_t player_a_id,
                                              time_t now) {
    if (reg->game_id_exhausted) {
        return NULL;
    }
    server_game_t *g = calloc(1, sizeof(*g));
    if (g == NULL) {
        return NULL;
    }
    g->state.game_id = reg->next_game_id;
    g->state.player_a_id = player_a_id;
    g->state.player_b_id = 0;
    g->state.status = STATUS_WAITING;
    g->state.max_pawn = reg->max_pawn;
    memcpy(g->state.pawn_row, reg->initial_row, pawn_row_bytes(reg->max_pawn));
    g->last_activity_a = now;
    g->last_activity_b = 0;
    g->next = reg->games;
    reg->games = g;
    reg->waiting = g;
    if (reg->next_game_id == UINT32_MAX) {
        reg->game_id_exhausted = true;
    } else {
        reg->next_game_id++;
    }
    return g;
}

static int parse_timeout(const char *s) {
    char *end;
    errno = 0;
    long v = strtol(s, &end, 10);
    if (errno != 0 || *end != '\0' || v < 1 || v > 99) {
        fatal("%s is not a valid timeout (1-99)", s);
    }
    return (int)v;
}

static void parse_pawn_row(const char *s, server_config_t *cfg) {
    size_t len = strlen(s);
    if (len < 1 || len > MAX_PAWNS) {
        fatal("pawn_row length %zu is out of range (1-%d)", len, MAX_PAWNS);
    }
    if (s[0] != '1' || s[len - 1] != '1') {
        fatal("pawn_row must start and end with '1'");
    }
    memset(cfg->initial_row, 0, sizeof(cfg->initial_row));
    for (size_t i = 0; i < len; i++) {
        if (s[i] == '1') {
            pawn_set(cfg->initial_row, (uint8_t)i);
        } else if (s[i] != '0') {
            fatal("pawn_row may contain only '0' and '1'");
        }
    }
    cfg->max_pawn = (uint8_t)(len - 1);
    cfg->pawn_row_str = s;
}

static void parse_server_args(int argc, char **argv, server_config_t *cfg) {
    const char *r_str = NULL;
    const char *a_str = NULL;
    const char *p_str = NULL;
    const char *t_str = NULL;
    int opt;
    while ((opt = getopt(argc, argv, "r:a:p:t:")) != -1) {
        switch (opt) {
            case 'r': r_str = optarg; break;
            case 'a': a_str = optarg; break;
            case 'p': p_str = optarg; break;
            case 't': t_str = optarg; break;
            default:
                fatal("usage: %s -r pawn_row -a address -p port -t timeout", argv[0]);
        }
    }
    if (optind != argc) {
        fatal("unexpected positional argument: %s", argv[optind]);
    }
    if (!r_str || !a_str || !p_str || !t_str) {
        fatal("missing required option (need -r, -a, -p, -t)");
    }
    parse_pawn_row(r_str, cfg);
    cfg->address = a_str;
    cfg->port = read_port(p_str);
    cfg->timeout = parse_timeout(t_str);
}

// Parses a client datagram into msg. Returns -1 when valid at wire-format
// level, or the byte index of the first unparseable byte when invalid. This
// function does NOT check game context (existence, player membership); that
// is resolved later once the game list is available.
static int decode_client_msg(const uint8_t *buf, ssize_t n, client_msg_t *msg) {
    if (n < 1) {
        return 0;
    }
    uint8_t type = buf[0];
    int expected = expected_client_msg_size(type);
    if (expected < 0) {
        return 0;
    }
    if (n < expected) {
        return (int)n;
    }
    if (n > expected) {
        return expected;
    }

    msg->msg_type = type;
    uint32_t tmp32;
    memcpy(&tmp32, buf + 1, 4);
    msg->player_id = ntohl(tmp32);
    if (msg->player_id == 0) {
        return 1;
    }
    if (type == MSG_JOIN) {
        msg->game_id = 0;
        msg->pawn = 0;
        return -1;
    }
    memcpy(&tmp32, buf + 5, 4);
    msg->game_id = ntohl(tmp32);
    msg->pawn = (type == MSG_MOVE_1 || type == MSG_MOVE_2) ? buf[9] : 0;
    return -1;
}

static void send_game_state(int sockfd, const game_state_t *state,
                            const struct sockaddr_in *to) {
    uint8_t out[GAME_STATE_HEADER_SIZE + MAX_PAWN_BYTES];
    size_t row_bytes = pawn_row_bytes(state->max_pawn);
    size_t total = GAME_STATE_HEADER_SIZE + row_bytes;

    uint32_t be;
    be = htonl(state->game_id);     memcpy(out + 0, &be, 4);
    be = htonl(state->player_a_id); memcpy(out + 4, &be, 4);
    be = htonl(state->player_b_id); memcpy(out + 8, &be, 4);
    out[12] = state->status;
    out[13] = state->max_pawn;
    memcpy(out + 14, state->pawn_row, row_bytes);

    ssize_t sent = sendto(sockfd, out, total, 0,
                          (const struct sockaddr *)to, sizeof(*to));
    if (sent < 0) {
        syserr("sendto");
    }
    if ((size_t)sent != total) {
        fatal("incomplete sendto");
    }
}


static void send_wrong_msg(int sockfd, const uint8_t *orig, ssize_t orig_len,
                           uint8_t error_index,
                           const struct sockaddr_in *to) {
    uint8_t out[WRONG_MSG_SIZE] = {0};
    size_t copy = (orig_len > WRONG_MSG_ORIG_BYTES) ? WRONG_MSG_ORIG_BYTES
                                                    : (size_t)orig_len;
    if (orig_len > 0) {
        memcpy(out, orig, copy);
    }
    out[12] = STATUS_WRONG;
    out[13] = error_index;

    ssize_t sent = sendto(sockfd, out, sizeof(out), 0,
                          (const struct sockaddr *)to, sizeof(*to));
    if (sent < 0) {
        syserr("sendto");
    }
    if ((size_t)sent != sizeof(out)) {
        fatal("incomplete sendto");
    }
}


// Returns true if player participates in the given game.
static bool game_has_player(const server_game_t *g, uint32_t player_id) {
    return g->state.player_a_id == player_id
        || g->state.player_b_id == player_id;
}

static void handle_join(int sockfd, game_registry_t *reg,
                        const client_msg_t *msg, time_t now,
                        const struct sockaddr_in *from) {
    if (reg->waiting == NULL) {
        server_game_t *g = registry_create_waiting(reg, msg->player_id, now);
        if (g == NULL) {
            // Out of memory / IDs exhausted — ignore per spec.
            return;
        }
        send_game_state(sockfd, &g->state, from);
        return;
    }
   server_game_t *g = reg->waiting;
g->state.player_b_id = msg->player_id;
g->state.status = STATUS_TURN_B;
g->last_activity_b = now;
if (g->state.player_a_id == msg->player_id) {
    g->last_activity_a = now;
}
reg->waiting = NULL;
send_game_state(sockfd, &g->state, from);
}

// Returns the id (A or B) of the player whose turn it is, or 0 when the game
// is not in a turn state.
static uint32_t current_turn_player(const server_game_t *g) {
    switch (g->state.status) {
        case STATUS_TURN_A: return g->state.player_a_id;
        case STATUS_TURN_B: return g->state.player_b_id;
        default:            return 0;
    }
}

static bool status_is_turn_a(uint8_t status) { return status == STATUS_TURN_A; }

static void finish_game(server_game_t *g, uint8_t status, time_t now) {
    g->state.status = status;
    g->finished_at = now;
}

// Applies a move; returns true if the move was legal and state changed.
static bool try_apply_move(server_game_t *g, uint8_t msg_type,
                           uint32_t player_id, uint8_t pawn, time_t now) {
    uint32_t turn_player = current_turn_player(g);
    if (turn_player == 0 || player_id != turn_player) {
        return false;
    }
    uint8_t max_p = g->state.max_pawn;
    if (pawn > max_p) {
        return false;
    }
    if (!pawn_is_set(g->state.pawn_row, pawn)) {
        return false;
    }
    if (msg_type == MSG_MOVE_2) {
        if (pawn == max_p) {
            return false;
        }
        if (!pawn_is_set(g->state.pawn_row, (uint8_t)(pawn + 1))) {
            return false;
        }
        pawn_clear(g->state.pawn_row, (uint8_t)(pawn + 1));
    }
    pawn_clear(g->state.pawn_row, pawn);

    bool was_a_turn = status_is_turn_a(g->state.status);
    if (!any_pawn_set(g->state.pawn_row, max_p)) {
        finish_game(g, was_a_turn ? STATUS_WIN_A : STATUS_WIN_B, now);
    } else {
        g->state.status = was_a_turn ? STATUS_TURN_B : STATUS_TURN_A;
    }
    return true;
}


static bool game_is_finished(uint8_t status) {
    return status == STATUS_WIN_A || status == STATUS_WIN_B;
}

static void registry_remove(game_registry_t *reg, server_game_t *target) {
    server_game_t **link = &reg->games;
    while (*link != NULL) {
        if (*link == target) {
            *link = target->next;
            if (reg->waiting == target) {
                reg->waiting = NULL;
            }
            free(target);
            return;
        }
        link = &(*link)->next;
    }
}

// Advances timed-out games: deletes WAITING ones whose player A went silent,
// turns stalled players into losers during active play, and evicts finished
// games after the retention window.
static void cleanup_timeouts(game_registry_t *reg, time_t now) {
    int t = reg->timeout;
    server_game_t *g = reg->games;
    while (g != NULL) {
        server_game_t *next = g->next;
        if (g->state.status == STATUS_WAITING) {
            if (now - g->last_activity_a >= t) {
                registry_remove(reg, g);
            }
        } else if (g->state.status == STATUS_TURN_A) {
            if (now - g->last_activity_a >= t) {
                finish_game(g, STATUS_WIN_B, now);
            } else if (now - g->last_activity_b >= t) {
                finish_game(g, STATUS_WIN_A, now);
            }
        } else if (g->state.status == STATUS_TURN_B) {
            if (now - g->last_activity_b >= t) {
                finish_game(g, STATUS_WIN_A, now);
            } else if (now - g->last_activity_a >= t) {
                finish_game(g, STATUS_WIN_B, now);
            }
        } else if (game_is_finished(g->state.status)) {
            if (now - g->finished_at >= t) {
                registry_remove(reg, g);
            }
        }
        g = next;
    }
}

static bool try_apply_give_up(server_game_t *g, uint32_t player_id, time_t now) {
    uint32_t turn_player = current_turn_player(g);
    if (turn_player == 0 || player_id != turn_player) {
        return false;
    }
    finish_game(g, status_is_turn_a(g->state.status) ? STATUS_WIN_B
                                                     : STATUS_WIN_A,
                now);
    return true;
}


static void handle_message(int sockfd, game_registry_t *reg,
                           const uint8_t *buf, ssize_t n,
                           const struct sockaddr_in *from, time_t now) {
    client_msg_t msg = {0};
    int err_idx = decode_client_msg(buf, n, &msg);
    if (err_idx >= 0) {
        send_wrong_msg(sockfd, buf, n, (uint8_t)err_idx, from);
        return;
    }

    if (msg.msg_type == MSG_JOIN) {
        handle_join(sockfd, reg, &msg, now, from);
        return;
    }

    // Non-JOIN: must reference an existing game where player participates.
    server_game_t *g = registry_find(reg, msg.game_id);
    if (g == NULL || !game_has_player(g, msg.player_id)) {
        send_wrong_msg(sockfd, buf, n, 5, from);
        return;
    }

    // Update activity timestamp for this player on this game.
   if (msg.player_id == g->state.player_a_id) {
    g->last_activity_a = now;
   }
   if (msg.player_id == g->state.player_b_id) {
       g->last_activity_b = now;
   }
   if (game_is_finished(g->state.status)) {
       g->finished_at = now;
   }
   
   switch (msg.msg_type) {
       case MSG_MOVE_1:
       case MSG_MOVE_2:
           try_apply_move(g, msg.msg_type, msg.player_id, msg.pawn, now);
           break;
       case MSG_GIVE_UP:
           try_apply_give_up(g, msg.player_id, now);
           break;
   
    }
    send_game_state(sockfd, &g->state, from);
}

static int create_server_socket(const server_config_t *cfg) {
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        syserr("socket");
    }

    // Poll with a 1-second blocking timeout so the main loop can run
    // timeout-cleanup passes even when traffic is idle.
    struct timeval tv = { .tv_sec = 1, .tv_usec = 0 };
    if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) < 0) {
        syserr("setsockopt SO_RCVTIMEO");
    }

    struct sockaddr_in bind_addr = get_server_address(cfg->address, cfg->port);
    if (bind(fd, (struct sockaddr *)&bind_addr, sizeof(bind_addr)) < 0) {
        syserr("bind");
    }
    return fd;
}

int main(int argc, char **argv) {
    server_config_t cfg = {0};
    parse_server_args(argc, argv, &cfg);

    int sockfd = create_server_socket(&cfg);

    game_registry_t reg = {
        .timeout     = cfg.timeout,
        .max_pawn    = cfg.max_pawn,
        .initial_row = cfg.initial_row,
    };

    uint8_t buf[RECV_BUF_SIZE];
    struct sockaddr_in client_addr;
    for (;;) {
        socklen_t addr_len = sizeof(client_addr);
        ssize_t n = recvfrom(sockfd, buf, sizeof(buf), 0,
                             (struct sockaddr *)&client_addr, &addr_len);
        time_t now = time(NULL);
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
                cleanup_timeouts(&reg, now);
                continue;
            }
            syserr("recvfrom");
        }
        cleanup_timeouts(&reg, now);
        handle_message(sockfd, &reg, buf, n, &client_addr, now);
    }
    // Not reached.
}
