# Networked Kayles

A two-player [Kayles](https://en.wikipedia.org/wiki/Kayles) game over UDP — single-process, single-threaded, event-driven server with a CLI client. Implemented in C for the *Computer Networks* (SIK) course at MIMUW.

## Problem

Kayles is a combinatorial game on a row of pawns. Players take alternating turns; on each turn a player knocks down either one pawn or two adjacent pawns. Whoever knocks down the last pawn wins.

The assignment specifies a custom application-layer protocol on top of UDP/IPv4:

- A **server** maintains many concurrent games as a state machine. It must be **single-threaded, single-process, and may not use `poll`/`select`** — only blocking `recvfrom` with socket-level timeouts.
- A **client** sends one datagram, waits up to `client_timeout` seconds for a reply, prints it, and exits.
- A player is identified by a 32-bit ID; a player can play multiple games simultaneously, including against themselves.
- The server keeps at most one game in `WAITING_FOR_OPPONENT`; a `MSG_JOIN` either creates that game or pairs the new player with the waiter.
- Wins, surrenders, and player timeouts all transition the game into a terminal `WIN_A` / `WIN_B` state, which the server retains for `server_timeout` seconds.
- Malformed datagrams must be answered with `MSG_WRONG_MSG`, including the offset of the first byte the server could not interpret.

## Tech stack

| Layer       | Choice                                   |
|-------------|------------------------------------------|
| Language    | C (gnu17)                                |
| Networking  | POSIX BSD sockets, UDP/IPv4              |
| Concurrency | Single-threaded state machine, `SO_RCVTIMEO` for time slicing |
| Build       | GNU Make                                 |
| Tests       | Bash (CLI) + Python 3 (raw UDP wire tests) |
| Toolchain   | gcc, `-Wall -Wextra -O2`                 |

No third-party networking libraries — only `<sys/socket.h>`, `<arpa/inet.h>`, `<netdb.h>`.

## Project structure

```
kayles-mimuw/
├── Makefile               # Builds kayles_client and kayles_server at repo root
├── README.md
├── src/
│   ├── kayles_server.c    # State machine: game registry, move logic, timeouts
│   ├── kayles_client.c    # Argument parsing, datagram send, response pretty-print
│   ├── kayles_common.c    # Shared bitmap helpers and wire-size table
│   ├── kayles_common.h    # Protocol constants, game_state_t, client_msg_t
│   ├── common.c / .h      # Generic socket helpers (port/host parsing, sockaddr_in)
│   └── err.c   / .h       # Centralized fatal/syserr/error reporting
└── tests/
    ├── run.sh             # Builds, then runs CLI + wire suites
    ├── test_cli.sh        # Argument-validation matrix (bad flags ⇒ exit 1)
    └── test_wire.py       # Black-box protocol tests over a real UDP socket
```

## Build & run

```bash
make                  # produces ./kayles_client and ./kayles_server
make clean            # removes binaries and the build/ object directory
```

Start a server:

```bash
./kayles_server -r 11101111011111 -a 0.0.0.0 -p 12345 -t 30
```

Send a `MSG_JOIN` (type=0) as player 1:

```bash
./kayles_client -a 127.0.0.1 -p 12345 -m 0/1 -t 5
```

Knock down pawn 3 in game 0 as player 1 (`MSG_MOVE_1`, type=1):

```bash
./kayles_client -a 127.0.0.1 -p 12345 -m 1/1/0/3 -t 5
```

`-m` is a slash-separated list of decimal field values in protocol order: `msg_type/player_id[/game_id[/pawn]]`. The client refuses to send if the field count doesn't match the message type.

### Server flags

| Flag | Meaning                                                        |
|------|----------------------------------------------------------------|
| `-r` | Initial pawn row, e.g. `11101111011111` (must start and end with `1`, length 1–256) |
| `-a` | Bind address or hostname (`0.0.0.0` for all interfaces)         |
| `-p` | UDP port; `0` means OS-assigned                                |
| `-t` | Per-player inactivity timeout in seconds (1–99)                |

### Client flags

| Flag | Meaning                                |
|------|----------------------------------------|
| `-a` | Server address or hostname             |
| `-p` | Server port (1–65535)                  |
| `-m` | Message specification (see above)      |
| `-t` | Reply timeout in seconds (1–99)        |

## Key design

**Single-threaded state machine, no `poll`/`select`.** The server runs one `recvfrom` loop. The receive socket has `SO_RCVTIMEO` set to one second; each timeout tick is just an opportunity to expire stale games. Per-game work happens only in response to a datagram, so the program is a pure event-driven automaton — exactly what the assignment requires.

**Game registry as a singly-linked list.** Games are looked up by `game_id` linearly. A separate `waiting` pointer references the unique `WAITING_FOR_OPPONENT` game, so `MSG_JOIN` is O(1). The monotonic `next_game_id` counter prevents reuse; once it hits `UINT32_MAX` the registry stops creating new games (the spec says: ignore `MSG_JOIN` if no new game can be made).

**Pawn row as a bitmap.** The state stores `floor(max_pawn/8) + 1` bytes. Pawn 0 is the most significant bit of byte 0 (network bit order, matching the wire format). All pawn bit operations live in `kayles_common.c`, so server and client use the same encoding.

**Strict wire-format validation.** `decode_client_msg` returns `-1` on success or the **byte index of the first unparseable byte** on failure — that index becomes the `error_index` field of the `MSG_WRONG_MSG` reply. Length, type, `player_id != 0`, and game-context checks are layered so the reported index always points at a meaningful byte (e.g. position 1 for a zero `player_id`, position 0 for unknown `msg_type`).

**Move legality is separate from message validity.** A move with an out-of-range `pawn` is a *valid* message but an *illegal* move — the spec mandates this distinction. Illegal moves don't change state; the server still replies with the current `MSG_GAME_STATE`, so a client polling with `MSG_KEEP_ALIVE` always learns the truth.

**Timeouts as part of message handling.** Every received datagram triggers a sweep that:
1. Marks finished games for deletion `server_timeout` seconds after their last activity.
2. Loses the game for any player who hasn't sent a valid datagram in `server_timeout` seconds (the other player wins).
3. Drops a stale `WAITING_FOR_OPPONENT` game if player A went silent.

This works because the second-resolution `SO_RCVTIMEO` ticks guarantee the sweep runs at least once per second even when no client speaks.

**Defensive client-side parsing.** The client validates the `-m` spec fully before opening a socket, so malformed input never produces network noise. Field counts, ranges (`pawn` ≤ 255, `player_id` ≠ 0, `port` 1–65535), and message-type-specific arity are all checked.

## How to test

```bash
bash tests/run.sh
```

This builds the project and runs:

- **`tests/test_cli.sh`** — 27 argument-validation cases. Bad flags, out-of-range numbers, malformed `-r`, malformed `-m` — all must exit with code 1.
- **`tests/test_wire.py`** — black-box protocol tests. Spawns the real server, sends raw UDP datagrams from a Python socket, asserts byte-exact `MSG_GAME_STATE` and `MSG_WRONG_MSG` replies, and exercises the full join → move → win → timeout lifecycle.

Both suites pass on Linux and macOS.

## Key concepts demonstrated

- **Custom binary protocol design and parsing**, including network-byte-order serialization and explicit error-index reporting on malformed input.
- **Event-driven server architecture** under a hard constraint (no threads, no `poll`/`select`, single process) — driven purely by `recvfrom` with a socket-level timeout.
- **Game state machine** with terminal states and grace-period retention for late-arriving keep-alives.
- **Defensive UDP handling**: no assumptions about datagram length, sender, or ordering; per-message sender address tracked for replies.
- **Clean separation of concerns**: protocol constants and bitmap operations in a shared TU, generic socket helpers isolated from game logic.
- **Black-box wire testing** alongside unit-style CLI testing, both runnable via a single entry point.
