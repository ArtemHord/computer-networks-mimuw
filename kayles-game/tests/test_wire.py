#!/usr/bin/env python3
"""
Wire-format and game-flow tests for the Kayles server.

Each test group opens a fresh server on a free UDP port via ServerCtx, sends
raw UDP datagrams from Python, decodes the reply bytes, and asserts on the
decoded values. Pass/fail are printed; process exit code equals number of
failures.
"""
import socket
import struct
import subprocess
import sys
import time

PASS = 0
FAIL = 0


def check(name, ok, detail=""):
    global PASS, FAIL
    if ok:
        print(f"  PASS {name}")
        PASS += 1
    else:
        print(f"  FAIL {name}: {detail}")
        FAIL += 1


def find_free_port():
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def pack_join(pid):
    return b"\x00" + struct.pack(">I", pid)


def pack_move(mtype, pid, gid, pawn):
    return bytes([mtype]) + struct.pack(">II", pid, gid) + bytes([pawn])


def pack_keep(pid, gid):
    return b"\x03" + struct.pack(">II", pid, gid)


def pack_giveup(pid, gid):
    return b"\x04" + struct.pack(">II", pid, gid)


def query(port, payload, timeout=2.0):
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        s.settimeout(timeout)
        s.sendto(payload, ("127.0.0.1", port))
        try:
            data, _ = s.recvfrom(4096)
            return data
        except socket.timeout:
            return None


def decode(data):
    if data is None:
        return None
    if len(data) == 14 and data[12] == 255:
        return {"kind": "WRONG", "err": data[13], "orig": bytes(data[:12])}
    gid, pa, pb = struct.unpack(">III", data[:12])
    status, mp = data[12], data[13]
    row = data[14:]
    bits = "".join(str((row[i // 8] >> (7 - i % 8)) & 1) for i in range(mp + 1))
    return {
        "kind": "STATE", "game_id": gid, "a": pa, "b": pb,
        "status": status, "max_pawn": mp, "row": bits, "raw_row": row,
    }


class ServerCtx:
    def __init__(self, pawn_row="11111", timeout=30):
        self.port = find_free_port()
        self.args = ["./kayles_server", "-r", pawn_row, "-a", "127.0.0.1",
                     "-p", str(self.port), "-t", str(timeout)]

    def __enter__(self):
        self.proc = subprocess.Popen(
            self.args, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL
        )
        time.sleep(0.3)
        return self

    def __exit__(self, *a):
        self.proc.terminate()
        try:
            self.proc.wait(timeout=2)
        except subprocess.TimeoutExpired:
            self.proc.kill()
            self.proc.wait()


# -------- tests --------

def test_wire_format():
    print("[wire format]")
    with ServerCtx(pawn_row="11101111011111") as s:
        d = decode(query(s.port, pack_join(1)))
        check("JOIN returns GAME_STATE", d and d["kind"] == "STATE")
        check("game_id = 0",          d["game_id"] == 0)
        check("player_a_id = 1",      d["a"] == 1)
        check("player_b_id = 0",      d["b"] == 0)
        check("status = WAITING (0)", d["status"] == 0)
        check("max_pawn = 13",        d["max_pawn"] == 13)
        check("pawn_row bits",        d["row"] == "11101111011111",
              f"got {d['row']}")
        check("padding bits zeroed",  d["raw_row"][-1] & 0x03 == 0,
              f"last byte 0x{d['raw_row'][-1]:02x}")

    with ServerCtx(pawn_row="1") as s:
        d = decode(query(s.port, pack_join(7)))
        check("single-pawn row size = 1", len(d["raw_row"]) == 1)
        check("single-pawn row = 10000000", d["raw_row"][0] == 0x80)


def test_validation():
    print("[validation]")
    with ServerCtx() as s:
        d = decode(query(s.port, b""))
        check("empty datagram -> err_idx 0", d["kind"] == "WRONG" and d["err"] == 0)

        d = decode(query(s.port, b"\xff\x00\x00\x00\x01"))
        check("unknown type -> err_idx 0", d["kind"] == "WRONG" and d["err"] == 0)

        d = decode(query(s.port, b"\x00\x00\x00\x00"))  # JOIN, 4 bytes
        check("JOIN too short -> err_idx 4", d["kind"] == "WRONG" and d["err"] == 4)

        d = decode(query(s.port, b"\x00\x00\x00\x00\x01\xaa"))  # JOIN, 6 bytes
        check("JOIN too long -> err_idx 5", d["kind"] == "WRONG" and d["err"] == 5)

        d = decode(query(s.port, pack_join(0)))
        check("JOIN pid = 0 -> err_idx 1", d["kind"] == "WRONG" and d["err"] == 1)

        d = decode(query(s.port, b"\x01" + struct.pack(">I", 1) + struct.pack(">I", 0)))
        check("MOVE_1 too short (9 bytes) -> err_idx 9",
              d["kind"] == "WRONG" and d["err"] == 9)

        # Create game 0 so we can test context errors.
        query(s.port, pack_join(100))
        query(s.port, pack_join(200))

        d = decode(query(s.port, pack_keep(100, 999)))
        check("KEEP bad game_id -> err_idx 5", d["kind"] == "WRONG" and d["err"] == 5)

        d = decode(query(s.port, pack_keep(999, 0)))
        check("KEEP foreign player -> err_idx 5", d["kind"] == "WRONG" and d["err"] == 5)

        # First 12 bytes of client msg must be echoed in WRONG_MSG, padded with zeros.
        payload = b"\x00\x00\x00\x00"  # short JOIN
        d = decode(query(s.port, payload))
        check("WRONG_MSG echoes first bytes, rest zeroed",
              d["orig"] == payload + b"\x00" * 8)


def test_game_flow():
    print("[game flow]")
    with ServerCtx(pawn_row="111") as s:
        query(s.port, pack_join(1))
        query(s.port, pack_join(2))
        d = decode(query(s.port, pack_move(1, 2, 0, 0)))  # B MOVE_1 pawn 0
        check("B MOVE_1 -> TURN_A, row=011",
              d["status"] == 1 and d["row"] == "011")
        d = decode(query(s.port, pack_move(2, 1, 0, 1)))  # A MOVE_2 pawns 1,2
        check("A MOVE_2 -> WIN_A, row=000",
              d["status"] == 3 and d["row"] == "000")
        d = decode(query(s.port, pack_giveup(1, 0)))
        check("GIVE_UP after WIN -> state unchanged", d["status"] == 3)
        d = decode(query(s.port, pack_keep(2, 0)))
        check("KEEP after WIN -> returns WIN state", d["status"] == 3)


def test_give_up():
    print("[give up]")
    with ServerCtx(pawn_row="11") as s:
        query(s.port, pack_join(1))
        query(s.port, pack_join(2))  # status TURN_B
        d = decode(query(s.port, pack_giveup(2, 0)))
        check("B GIVE_UP on own turn -> WIN_A", d["status"] == 3)
    with ServerCtx(pawn_row="11") as s:
        query(s.port, pack_join(1))
        query(s.port, pack_join(2))
        d = decode(query(s.port, pack_giveup(1, 0)))  # A on B's turn
        check("A GIVE_UP off-turn -> illegal (no change)",
              d["status"] == 2 and d["row"] == "11")


def test_multiple_games():
    print("[multiple games]")
    with ServerCtx() as s:
        d1 = decode(query(s.port, pack_join(1)))
        d2 = decode(query(s.port, pack_join(2)))
        d3 = decode(query(s.port, pack_join(3)))
        d4 = decode(query(s.port, pack_join(4)))
        check("JOIN 1 -> game 0 WAITING",  d1["game_id"] == 0 and d1["status"] == 0)
        check("JOIN 2 -> game 0 TURN_B",   d2["game_id"] == 0 and d2["status"] == 2)
        check("JOIN 3 -> game 1 WAITING",  d3["game_id"] == 1 and d3["status"] == 0)
        check("JOIN 4 -> game 1 TURN_B",   d4["game_id"] == 1 and d4["status"] == 2)


def test_same_player_both_sides():
    print("[same player A and B]")
    with ServerCtx() as s:
        query(s.port, pack_join(777))
        d = decode(query(s.port, pack_join(777)))
        check("pid 777 as A and B", d["a"] == 777 and d["b"] == 777 and d["status"] == 2)


def test_illegal_moves():
    print("[illegal moves]")
    with ServerCtx(pawn_row="111") as s:
        query(s.port, pack_join(1))
        query(s.port, pack_join(2))  # TURN_B
        d = decode(query(s.port, pack_move(1, 1, 0, 0)))
        check("A moves on B's turn -> no change",
              d["status"] == 2 and d["row"] == "111")
        d = decode(query(s.port, pack_move(2, 2, 0, 2)))
        check("MOVE_2 at last pawn -> no change",
              d["status"] == 2 and d["row"] == "111")
        d = decode(query(s.port, pack_move(1, 2, 0, 99)))
        check("MOVE_1 pawn > max -> legal msg, illegal move",
              d["status"] == 2 and d["row"] == "111")
        query(s.port, pack_move(1, 2, 0, 0))  # B knocks 0 -> row=011, TURN_A
        d = decode(query(s.port, pack_move(2, 1, 0, 0)))
        check("MOVE_2 over missing pawn -> no change",
              d["status"] == 1 and d["row"] == "011")


def test_waiting_timeout():
    print("[waiting timeout]")
    with ServerCtx(timeout=2) as s:
        d = decode(query(s.port, pack_join(1)))
        check("initial WAITING game 0", d["game_id"] == 0 and d["status"] == 0)
        time.sleep(3)
        d = decode(query(s.port, pack_join(2)))
        check("after WAITING timeout, JOIN creates NEW game",
              d["game_id"] == 1 and d["status"] == 0)


def test_turn_timeout():
    print("[turn timeout]")
    with ServerCtx(timeout=2) as s:
        query(s.port, pack_join(1))
        query(s.port, pack_join(2))  # TURN_B
        last = None
        # A keepalives every 1s while B stays silent for > 2s.
        for _ in range(3):
            time.sleep(1)
            last = decode(query(s.port, pack_keep(1, 0)))
        check("B silent > timeout -> WIN_A", last["status"] == 3)


def test_keep_alive_refreshes():
    print("[keep-alive refreshes activity]")
    with ServerCtx(timeout=3) as s:
        query(s.port, pack_join(1))
        query(s.port, pack_join(2))
        # Both send keepalives every 1s for 4s -> game must stay TURN_B.
        for _ in range(4):
            time.sleep(1)
            query(s.port, pack_keep(1, 0))
            d = decode(query(s.port, pack_keep(2, 0)))
        check("game kept alive via KEEP_ALIVE", d["status"] == 2)


def main():
    tests = [
        test_wire_format,
        test_validation,
        test_game_flow,
        test_give_up,
        test_multiple_games,
        test_same_player_both_sides,
        test_illegal_moves,
        test_waiting_timeout,
        test_turn_timeout,
        test_keep_alive_refreshes,
    ]
    for t in tests:
        t()
    total = PASS + FAIL
    print(f"\nWire summary: {PASS}/{total} passed")
    sys.exit(FAIL)


if __name__ == "__main__":
    main()
