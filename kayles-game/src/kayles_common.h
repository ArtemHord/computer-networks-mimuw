#ifndef KAYLES_COMMON_H
#define KAYLES_COMMON_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Client-to-server message types
#define MSG_JOIN       0
#define MSG_MOVE_1     1
#define MSG_MOVE_2     2
#define MSG_KEEP_ALIVE 3
#define MSG_GIVE_UP    4

// Game statuses
#define STATUS_WAITING 0
#define STATUS_TURN_A  1
#define STATUS_TURN_B  2
#define STATUS_WIN_A   3
#define STATUS_WIN_B   4
#define STATUS_WRONG   255

// Pawn limits
#define MAX_PAWNS      256
#define MAX_PAWN_BYTES ((MAX_PAWNS / 8) + 1)

// Wire sizes: client to server
#define MSG_JOIN_SIZE       5
#define MSG_MOVE_SIZE       10
#define MSG_KEEP_ALIVE_SIZE 9
#define MSG_GIVE_UP_SIZE    9

// Wire sizes: server to client
#define GAME_STATE_HEADER_SIZE 14
#define WRONG_MSG_SIZE         14
#define WRONG_MSG_ORIG_BYTES   12

typedef struct {
    uint32_t game_id;
    uint32_t player_a_id;
    uint32_t player_b_id;
    uint8_t  status;
    uint8_t  max_pawn;
    uint8_t  pawn_row[MAX_PAWN_BYTES];
} game_state_t;

typedef struct {
    uint8_t  msg_type;
    uint32_t player_id;
    uint32_t game_id;
    uint8_t  pawn;
} client_msg_t;

size_t pawn_row_bytes(uint8_t max_pawn);
size_t game_state_msg_size(uint8_t max_pawn);

// Returns expected size of a client message of given type, or -1 if unknown.
int expected_client_msg_size(uint8_t msg_type);

bool pawn_is_set(const uint8_t *row, uint8_t pawn);
void pawn_set(uint8_t *row, uint8_t pawn);
void pawn_clear(uint8_t *row, uint8_t pawn);
bool any_pawn_set(const uint8_t *row, uint8_t max_pawn);

#endif
