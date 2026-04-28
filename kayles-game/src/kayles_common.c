#include "kayles_common.h"

size_t pawn_row_bytes(uint8_t max_pawn) {
    return (size_t)(max_pawn / 8) + 1;
}

size_t game_state_msg_size(uint8_t max_pawn) {
    return GAME_STATE_HEADER_SIZE + pawn_row_bytes(max_pawn);
}

int expected_client_msg_size(uint8_t msg_type) {
    switch (msg_type) {
        case MSG_JOIN:       return MSG_JOIN_SIZE;
        case MSG_MOVE_1:
        case MSG_MOVE_2:     return MSG_MOVE_SIZE;
        case MSG_KEEP_ALIVE: return MSG_KEEP_ALIVE_SIZE;
        case MSG_GIVE_UP:    return MSG_GIVE_UP_SIZE;
        default:             return -1;
    }
}

// Pawn 0 is the most significant bit of the first byte.
static uint8_t pawn_mask(uint8_t pawn) {
    return (uint8_t)(0x80u >> (pawn % 8));
}

bool pawn_is_set(const uint8_t *row, uint8_t pawn) {
    return (row[pawn / 8] & pawn_mask(pawn)) != 0;
}

void pawn_set(uint8_t *row, uint8_t pawn) {
    row[pawn / 8] |= pawn_mask(pawn);
}

void pawn_clear(uint8_t *row, uint8_t pawn) {
    row[pawn / 8] &= (uint8_t)~pawn_mask(pawn);
}

bool any_pawn_set(const uint8_t *row, uint8_t max_pawn) {
    size_t bytes = pawn_row_bytes(max_pawn);
    for (size_t i = 0; i < bytes; i++) {
        if (row[i] != 0) {
            return true;
        }
    }
    return false;
}
