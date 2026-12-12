# project: TheVild
# Боты против настоящего сервера на этой машине: python3 tests/bots_test.py (нужен пакет cryptography).
# Сервер слушает 127.0.0.1:27999, 30 ботов входят в общую игру, а «игрок»-наблюдатель расшифровывает их кадры.
import asyncio
import math
import importlib.util
import pathlib
import struct
import sys
import types

root = pathlib.Path(__file__).resolve().parent.parent / "server"


def load(name, file):
    spec = importlib.util.spec_from_file_location(name, root / file)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


relay = load("relay", "leonix_coop_server.py")
bots = load("bots", "leonix_bots.py")
failed = 0


def check(ok, name):
    global failed
    print(("PASS " if ok else "FAIL ") + name)
    failed += 0 if ok else 1


check(bots.model_key("adder") == 0xB2106F480E0DA5D6 and bots.model_key("POLICE") == 0xB1A8EE377AEDB639, "model keys match the mod")


class Watcher(asyncio.DatagramProtocol):
    """Игрок, который только смотрит: входит в общую игру и читает кадры движения."""

    def __init__(self, cipher, verifier):
        self.cipher, self.verifier = cipher, verifier
        self.member, self.transport = 0, None
        self.seen, self.nicks, self.cars, self.roster = {}, {}, set(), []

    def connection_made(self, transport):
        self.transport = transport
        transport.sendto(bots.MAGIC + struct.pack("<BI", bots.CREATE, bots.PUBLIC_SESSION) + self.verifier)

    def datagram_received(self, data, addr):
        kind = data[4]
        if kind == bots.WELCOME:
            self.member = data[9]
        elif kind == bots.ROSTER:
            self.roster = list(data[11:])
        elif kind == bots.NEAR:
            head, blob = data[:10], data[10:]
            plain = self.cipher.decrypt(blob[:12], blob[12:], head)
            sender = data[9]
            self.seen[sender] = self.seen.get(sender, 0) + 1
            if plain[0] == bots.KIND_COMPACT and plain[1] & 0x80:
                ped, size = struct.unpack_from("<QB", plain, 6)
                self.nicks[sender] = plain[15:15 + size].decode()
                if plain[1] & bots.FLAG_VEHICLE:
                    self.cars.add(sender)


async def scenario():
    loop = asyncio.get_running_loop()
    args = types.SimpleNamespace(max_members=40, max_sessions=10, max_players=40, name="t", mode="m", language="l", url="",
                                 chat_file="", report_dir="")
    server = relay.Relay(args)
    await loop.create_datagram_endpoint(lambda: server, local_addr=("127.0.0.1", 27999))
    fleet = bots.Fleet(types.SimpleNamespace(host="127.0.0.1", port=27999, count=30, rate=10.0))
    task = asyncio.create_task(fleet.run())
    key, verifier = bots.derive(bots.PUBLIC_PASSWORD, bots.PUBLIC_SESSION)
    watcher = Watcher(bots.AESGCM(key), verifier)
    await loop.create_datagram_endpoint(lambda: watcher, remote_addr=("127.0.0.1", 27999), local_addr=("127.0.0.200", 0))
    await asyncio.sleep(6)
    check(sum(1 for b in fleet.bots if b.member) == 30, "all 30 bots get into the public game")
    check(len(server.sessions[bots.PUBLIC_SESSION].members) == 31, "the server counts them as players (30 bots + watcher)")
    check(len(watcher.seen) == 30, f"the watcher gets movement from every bot ({len(watcher.seen)})")
    rates = sorted(watcher.seen.values())
    check(rates and rates[0] >= 25, f"each bot sends about 10 frames a second (fewest {rates[0] if rates else 0} in ~4 s)")
    check(len(watcher.cars) == 15, f"half of the bots drive ({len(watcher.cars)})")
    check({b.nick for b in fleet.bots} == set(watcher.nicks.values()), "key frames carry the bot nicks")
    check(not any("Бот" in n or "Bot" in n for n in watcher.nicks.values()), "no nick gives the bots away")
    check(len(set(watcher.nicks.values())) == 30, "every bot has its own nick")
    far = max(math.hypot(b.x - bots.SPAWN[0], b.y - bots.SPAWN[1]) for b in fleet.bots)
    check(far < bots.DRIVE_AREA + 15, f"bots stay around the spawn point (farthest {far:.0f} m)")
    check(len({round(b.speed, 1) for b in fleet.bots}) > 5, "bots move at different speeds, some stand still")
    # Попадание: «игрок» шлёт событие EV_HIT по боту — бот подтверждает его, как мод.
    target = fleet.bots[0]
    event = struct.pack("<BIIIBB", bots.KIND_EVENT, 77, 1, 1, bots.EV_HIT, 7) + struct.pack("<BHI", target.member, 250, 0)
    head = bots.MAGIC + struct.pack("<BIB", bots.DATA, bots.PUBLIC_SESSION, watcher.member)
    nonce = struct.pack("<IQ", 5, 1)
    acks = []
    original = watcher.datagram_received

    def spy(data, addr):
        if data[4] == bots.DATA and data[9] == target.member:
            plain = watcher.cipher.decrypt(data[10:22], data[22:], data[:10])
            if plain[0] == bots.KIND_ACK:
                acks.append(struct.unpack_from("<BIBI", plain, 1))
        original(data, addr)

    watcher.datagram_received = spy
    watcher.transport.sendto(head + nonce + watcher.cipher.encrypt(nonce, event, head))
    await asyncio.sleep(0.5)
    check((watcher.member, 77, 1, 1) in acks, "a bot acknowledges events")
    check(fleet.kills == 1, "a hit for more than its health kills the bot")
    kills = []

    def spy2(data, addr):
        if data[4] == bots.DATA and data[9] == target.member:
            plain = watcher.cipher.decrypt(data[10:22], data[22:], data[:10])
            if plain[0] == bots.KIND_EVENT and plain[13] == bots.EV_KILL:
                kills.append(struct.unpack_from("<BI", plain, 15))
        spy(data, addr)

    watcher.datagram_received = spy2
    await asyncio.sleep(1.2)
    check(kills and kills[0] == (watcher.member, 0), f"the killed bot tells everyone who killed it ({len(kills)} copies)")
    check(any(target.nick.encode() in p for p in server.kills.items), "the bot's death goes into the server's kill list")
    # Хозяин — бот (они вошли первыми), а наблюдатель — человек: боты выходят и возвращаются, хозяином становится он.
    session = server.sessions[bots.PUBLIC_SESSION]
    await asyncio.sleep(7)
    check(session.host == watcher.member, "after: the player hosts the session")
    check(sum(1 for b in fleet.bots if b.member) == 30, "all 30 bots came back")
    task.cancel()


asyncio.run(scenario())
print(f"RESULT bot checks, {failed} failed")
sys.exit(1 if failed else 0)
