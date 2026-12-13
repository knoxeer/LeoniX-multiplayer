# project: TheVild
# Проверки реестра объектов и области интереса сервера совместной игры без сети: python tests/server_test.py
import importlib.util
import pathlib
import struct
import sys
import time
import types

spec = importlib.util.spec_from_file_location("relay", pathlib.Path(__file__).resolve().parent.parent / "server" / "leonix_coop_server.py")
relay = importlib.util.module_from_spec(spec)
spec.loader.exec_module(relay)

failed = 0


def check(ok, name):
    global failed
    print(("PASS " if ok else "FAIL ") + name)
    failed += 0 if ok else 1


class Wire:
    def __init__(self):
        self.sent = []

    def sendto(self, data, addr):
        self.sent.append((addr, bytes(data)))

    def take(self):
        out, self.sent = self.sent, []
        return out


args = types.SimpleNamespace(max_members=8, max_sessions=10, max_players=0, name="t", mode="m", language="l", url="", chat_file="", report_dir="")
server = relay.Relay(args)
wire = Wire()
server.connection_made(wire)
SID = 123456
VER = bytes(32)
A, B, C = ("10.0.0.1", 1), ("10.0.0.2", 2), ("10.0.0.3", 3)


def packet(kind, *rest):
    return relay.MAGIC + bytes([kind]) + b"".join(rest)


def join(addr, create=False):
    server.datagram_received(packet(relay.CREATE if create else relay.JOIN, struct.pack("<I", SID), VER), addr)


def where(mid, addr, x, y=0, z=0):
    server.datagram_received(packet(relay.WHERE, struct.pack("<IBiii", SID, mid, x, y, z)), addr)


def claim(mid, addr, number, flags, epoch, x, y=0, z=0):
    server.datagram_received(packet(relay.CLAIM, struct.pack("<IBIBHiii", SID, mid, number, flags, epoch, x, y, z)), addr)


def owners(sent, addr=None):
    out = []
    for target, data in sent:
        if data[4] == relay.OWNER and (addr is None or target == addr):
            count = data[9]
            for i in range(count):
                out.append(struct.unpack_from("<IBH", data, 10 + i * 7))
    return out


join(A, True)
join(B)
join(C)
wire.take()
session = server.sessions[SID]
where(1, A, 0)
where(2, B, 100)
where(3, C, 2000)

# Область интереса: близкий получает каждый кадр, дальний — раз в секунду.
near = packet(relay.NEAR, struct.pack("<IB", SID, 1), b"frame")
server.datagram_received(near, A)
server.datagram_received(near, A)
got = wire.take()
check(sum(1 for addr, _ in got if addr == B) == 2 and sum(1 for addr, _ in got if addr == C) == 1,
      "near frames reach close players every time and far players once a second")
for member in session.members.values():
    member.pos_at -= 10  # места устарели — шлём всем
server.datagram_received(near, A)
check(sum(1 for addr, _ in wire.take() if addr == C) == 1, "a player whose place is unknown gets every frame")
where(1, A, 0)
where(2, B, 100)
where(3, C, 2000)

# Реестр: заявка за рулём, спор, передача брошенной машины.
claim(1, A, 77, 1, 1, 0)
check(owners(wire.take()) == [(77, 1, 1)] * 3, "a driver claim registers the car and tells everyone")
claim(2, B, 77, 1, 1, 0)
check(owners(wire.take(), B) == [(77, 1, 1)], "a weaker simultaneous claim is refused and told the winner")
claim(2, B, 77, 1, 3, 0)
check(owners(wire.take()) == [(77, 2, 3)] * 3, "a stronger claim takes the car")
claim(2, B, 77, 0, 3, 0)  # вышел из машины, она стоит
wire.take()
where(2, B, 1000)       # ушёл далеко
where(1, A, 20)
server.balance(session)
check(owners(wire.take()) == [(77, 1, 4)] * 3, "a parked car left far behind goes to the nearest player")
server.drop(session, 1, "left")
wire.take()
server.balance(session)
check(owners(wire.take()) == [(77, 0, 5)] * 2, "with nobody near, the car of a leaver waits without an owner")
where(3, C, 30)
server.balance(session)
check(owners(wire.take()) == [(77, 3, 6)] * 2, "an ownerless car goes to the first player who comes near")
claim(3, C, 77, 2, 6, 30)
check(owners(wire.take()) == [(77, 255, 6)] * 2, "the owner removes a car that is gone")
join(A)
check(not owners(wire.take(), A), "an empty registry sends nothing to a newcomer")
claim(3, C, 88, 1, 1, 40)
wire.take()
server.drop(session, 1, "left")
wire.take()
join(A)
check(owners(wire.take(), A) == [(88, 3, 1)], "a newcomer gets the whole registry: whose cars are where")
check(relay.wins(1, 2, 65535, 1) and not relay.wins(5, 2, 5, 1) and relay.wins(5, 1, 5, 2), "epochs wrap and ties go to the lower member")

import json
import tempfile
folder = tempfile.mkdtemp()
server.report_dir = folder
text = "nick=Тест member=2\n[LeoniX] mp: in 15/s".encode()
server.datagram_received(packet(relay.REPORT, struct.pack("<IBH", SID, 2, len(text)), text), B)
server.datagram_received(packet(relay.REPORT, struct.pack("<IBH", SID, 2, 5000), b"x"), B)  # длина не сходится
files = list(pathlib.Path(folder).glob("*.jsonl"))
saved = [json.loads(line) for line in files[0].read_text(encoding="utf-8").splitlines()] if files else []
check(len(saved) == 1 and saved[0]["member"] == 2 and saved[0]["text"].endswith("in 15/s") and "ip" not in saved[0],
      "sync log pieces are saved per day without the player's address")

check("t" in saved[0] if saved else False, "a sync log piece carries the server time in milliseconds")

# Журнал сервера: статистика кадров каждого игрока и смены владельцев — в server-ДАТА.jsonl.
server.trace_stats()  # счёт с нуля
for _ in range(3):
    server.datagram_received(packet(relay.NEAR, struct.pack("<IB", SID, 2), b"frame"), B)
claim(2, B, 91, 1, 1, 0)
server.trace_stats()
trace = list(pathlib.Path(folder).glob("server-*.jsonl"))
lines = [json.loads(line) for line in trace[0].read_text(encoding="utf-8").splitlines()] if trace else []
stats = [e for e in lines if e["kind"] == "stats" and e["member"] == 2]
check(stats and stats[-1]["frames"] == 3 and stats[-1]["claims"] == 1 and "t" in stats[-1], "the server writes each player's frame statistics")
check(any(e["kind"] == "owner" and e["car"] == 91 and e["owner"] == 2 for e in lines), "the server writes owner changes")
server.trace_stats()
lines = [json.loads(line) for line in trace[0].read_text(encoding="utf-8").splitlines()]
check([e for e in lines if e["kind"] == "stats" and e["member"] == 2][-1]["frames"] == 0, "frame statistics start again after each record")

# Настройки синхронизации: каждый новичок получает один и тот же набор №1043.
fixed_server = relay.Relay(types.SimpleNamespace(**{**vars(args), "report_dir": tempfile.mkdtemp()}))
fixed_wire = Wire()
fixed_server.connection_made(fixed_wire)
fixed_server.datagram_received(packet(relay.CREATE, struct.pack("<I", SID), VER), A)
fixed_server.datagram_received(packet(relay.JOIN, struct.pack("<I", SID), VER), B)
sent_sets = [data for addr, data in fixed_wire.take() if data[4] == relay.TUNE]
check(len(sent_sets) == 2 and all(data.endswith(relay.sync_packet(SID)) for data in sent_sets)
      and struct.unpack_from("<IIB", relay.sync_packet(SID)) == (SID, 1044, 12), "every newcomer gets sync set 1044")

# Скин: сервер запоминает модель и вещи по постоянному ключу игрока и отдаёт их при входе.
skin_dir = tempfile.mkdtemp()
skin_server = relay.Relay(types.SimpleNamespace(**{**vars(args), "report_dir": skin_dir}))
skin_wire = Wire()
skin_server.connection_made(skin_wire)
player_key = bytes(range(1, 17))
def skin_query(what, body, addr=A):
    data = packet(relay.QUERY, bytes([what]), body)
    skin_server.datagram_received(data + bytes(256 - len(data)), addr)
    return [d for _, d in skin_wire.take()]
got = skin_query(4, player_key)
check(len(got) == 1 and got[0][4] == relay.SKIN and got[0][5] == 0, "an unknown player key has no skin")
saved = skin_query(5, player_key + struct.pack("<QB", 0x17E47FD641C94862, 2) + struct.pack("<2I", 7, 9))
check(len(saved) == 1 and saved[0][4] == relay.SAVED and saved[0][5] == 1, "the server remembers a skin")
got = skin_query(4, player_key, B)
check(len(got) == 1 and got[0][5] == 1 and struct.unpack_from("<QB", got[0], 6) == (0x17E47FD641C94862, 2) and
      struct.unpack_from("<2I", got[0], 15) == (7, 9), "the remembered model and clothes come back, from any address")
check(all(len(d) <= 256 for d in got), "the skin answer is never bigger than the question")
check(skin_query(4, bytes(range(2, 18)))[0][5] == 0, "another key does not get someone else's skin")
check(skin_query(5, player_key + struct.pack("<QB", 0, 0))[0][5] == 0, "an empty model is not remembered")
skin_server.skins.flush(force=True)
again_skins = relay.Skins(str(pathlib.Path(skin_dir) / "skins.json"))
check(again_skins.get(player_key)["model"] == 0x17E47FD641C94862, "skins survive a server restart")
spam = [skin_query(5, player_key + struct.pack("<QB", 5, 0), C)[0][5] for _ in range(12)]
check(spam.count(1) <= 7 and spam[-1] == 0, "one address cannot save skins too often")

# Большая сессия: 50 входят, 51-й получает «сессия заполнена»; больше 50 мест сервер не даёт.
big_args = types.SimpleNamespace(**{**vars(args), "max_members": 60})
big = relay.Relay(big_args)
big_wire = Wire()
big.connection_made(big_wire)
check(big.max_members == 50, "a session holds at most 50 players")
BIG = 654321
for i in range(51):
    big.datagram_received(packet(relay.CREATE if i == 0 else relay.JOIN, struct.pack("<I", BIG), VER), (f"10.1.0.{i + 1}", 5000 + i))
check(len(big.sessions[BIG].members) == 50, "50 players get into one session")
last = [d for a, d in big_wire.take() if a == ("10.1.0.51", 5050)]
check(len(last) == 1 and last[0][4] == relay.ERROR and last[0][5] == relay.E_FULL, "the 51st player hears the session is full")

# Список убийств: слушатель сообщает о смерти, все слушатели получают KILLED, а после перезапуска сервера
# новый слушатель сразу получает последние убийства.
import tempfile
kill_dir = tempfile.mkdtemp()
kill_args = types.SimpleNamespace(**{**vars(args), "chat_file": str(pathlib.Path(kill_dir) / "chat.jsonl")})


def kill_server():
    relay_ = relay.Relay(kill_args)
    wire_ = Wire()
    relay_.connection_made(wire_)
    return relay_, wire_


def subscribe(relay_, wire_, addr, uid):
    relay_.datagram_received(relay.MAGIC + bytes([relay.LISTEN]) + uid + bytes(4) + bytes(7), addr)
    cookie = [d for a, d in wire_.take() if a == addr and d[4] == relay.HELLO][0][5:9]
    relay_.datagram_received(relay.MAGIC + bytes([relay.LISTEN]) + uid + cookie + bytes(7), addr)
    return cookie


k_server, k_wire = kill_server()
uid_a, uid_b = bytes([1] * 16), bytes([2] * 16)
cookie_a = subscribe(k_server, k_wire, A, uid_a)
subscribe(k_server, k_wire, B, uid_b)
k_wire.take()
nick = lambda s: bytes([len(s.encode())]) + s.encode()
k_server.datagram_received(relay.MAGIC + bytes([relay.KILL]) + uid_a + cookie_a + nick("Vild") + nick("Бот 03") +
                           struct.pack("<I", 0x3053EF4E), A)
got = [(a, d) for a, d in k_wire.take() if d[4] == relay.KILLED]
check({a for a, _ in got} == {A, B}, "every listener hears about a kill")
check(got and b"Vild" in got[0][1] and "Бот 03".encode() in got[0][1] and got[0][1].endswith(struct.pack("<I", 0x3053EF4E)),
      "the kill line carries killer, victim and weapon")
k_server.datagram_received(relay.MAGIC + bytes([relay.KILL]) + uid_a + bytes(4) + nick("x") + nick("y") + bytes(4), A)
check(not [d for _, d in k_wire.take() if d[4] == relay.KILLED], "a kill report without the right cookie is ignored")
again, again_wire = kill_server()
subscribe(again, again_wire, C, bytes([3] * 16))
kept = [d for a, d in again_wire.take() if a == C and d[4] == relay.KILLED]
check(len(kept) == 1 and "Бот 03".encode() in kept[0], "after a server restart a new listener gets the last kills")

# the computer number: kept with the player, shown to nobody else, ignored by a stranger
m_server, m_wire = kill_server()
m_server.datagram_received(packet(relay.CREATE, struct.pack("<I", SID), VER), A)
who = bytes(range(16))
ident = packet(relay.IDENT, struct.pack("<IB", SID, 1), who)
m_wire.take()
m_server.datagram_received(ident, B)
check(m_server.sessions[SID].members[1].machine == "", "a computer number from another address is ignored")
m_server.datagram_received(ident, A)
check(m_server.sessions[SID].members[1].machine == who.hex(), "the server keeps the player's computer number")
check(not [d for _, d in m_wire.take() if who in d], "the computer number is sent to nobody")

# only players with a nickname of their own stay
n_server, n_wire = kill_server()


def presence(mid, name, addr):
    raw_name = name.encode()
    n_server.datagram_received(packet(relay.PRESENCE, struct.pack("<IBB", SID, mid, len(raw_name)), raw_name), addr)


def enter(addr, create=False):
    n_server.datagram_received(packet(relay.CREATE if create else relay.JOIN, struct.pack("<I", SID), VER), addr)
    return n_server.sessions[SID].member_of(addr)


def told(code, addr):
    return any(a == addr and d[4] == relay.ERROR and d[5] == code for a, d in n_wire.take())


presence(enter(A, True), "Knoxeer", A)
check(n_server.sessions[SID].members[1].nick == b"Knoxeer", "a player with an own nickname stays")
for bad in ("Player", "player_25979", "Player 3", ""):
    mid = enter(B)
    n_wire.take()
    presence(mid, bad, B)
    check(told(relay.E_NICK, B) and not n_server.sessions[SID].member_of(B), f"refused without an own nickname: {bad!r}")
mid = enter(B)
n_wire.take()
presence(mid, "KNOXEER", B)
check(told(relay.E_NICK_TAKEN, B) and not n_server.sessions[SID].member_of(B), "a taken nickname is refused, capitals or not")
presence(1, "Knoxeer", A)
check(n_server.sessions[SID].member_of(A) == 1, "sending the same nickname again changes nothing")
again_addr = (A[0], A[1] + 1)
n_server.sessions[SID].members[1].seen -= relay.NICK_STALE + 1
mid = enter(again_addr)
presence(mid, "Knoxeer", again_addr)
check(not n_server.sessions[SID].member_of(A) and n_server.sessions[SID].member_of(again_addr) == mid,
      "the same player reconnecting replaces the silent connection")

print(f"RESULT server checks, {failed} failed")
sys.exit(1 if failed else 0)
