# LeoniX Multiplayer

The multiplayer mod of LeoniX, a free fan project: a Windows x64 DLL, a relay server and bot players.

The mod is loaded into the game by [LeoniX Launcher](https://github.com/knoxeer/LeoniX-launcher), which can also replace it with a new build while the game is running. Ready downloads: [leonix-multiplayer.com](https://leonix-multiplayer.com).

## Contents

- [Features](#features)
- [Controls](#controls)
- [How it works](#how-it-works)
- [Building](#building)
- [Running a server](#running-a-server)
- [Bots](#bots)
- [Settings and logs](#settings-and-logs)
- [Project layout](#project-layout)
- [Known limitations](#known-limitations)

## Features

### Players
- Up to 50 players on a server
- Other players appear in your game with their character model, nickname, pose, weapon, aim, health, wanted level and clothes
- Character selection before spawning; the server remembers your model and outfit
- Player list, kill feed with weapon, and an online counter

### Vehicles
- Driver and passenger seats, ownership that moves with the driver, abandoned vehicles
- Vehicle damage and explosions
- Remote cars are driven by the game physics, so wheels turn and suspension works
- Snapshot buffer with adaptive delay, smooth interpolation and short prediction when packets are late
- Teleport correction only when a copy drifts too far; far-away cars are placed by coordinates because the game does not simulate physics there

### World
- Time of day and weather come from the session host
- Shared pedestrians
- Events and damage between players are acknowledged, so they are not lost with a dropped packet

### Chat and voice
- Global text chat with history, shared with the launcher
- Push-to-talk voice chat using the Opus codec, up to four speakers at once

### Interface
- Coop menu with teleport to friends
- Right click on the big map to move to your waypoint
- FPS counter, player list and join log on screen
- Keyboard and gamepad support
- The in-game interface is in English

## Controls

| Key | Gamepad | Action |
|---|---|---|
| `T` | | write in chat (`Enter` sends, `Esc` cancels) |
| `K` (hold) | | talk |
| `F11` | `RB` + D-pad right | open or close the menu |
| `F8` | `LB` + `RB` + `Y` | turn off active effects and cancel the running operation |
| `F9` | | record your driving route (used to test vehicle sync with a bot) |
| Right click on the map | | move to your waypoint |
| `A` / `D`, arrows | D-pad, `LB` / `RB` | choose a character (`Enter` or `A` confirms) |

## How it works

```
game  ->  mod  ->  UDP  ->  relay server  ->  UDP  ->  other mods  ->  their games
```

- **Network thread.** Networking runs apart from the game tick: the game only puts messages in and takes them out.
- **Relay, not a simulation.** The server connects the players of one session and forwards their packets. It cannot decrypt game data or chat sent inside a session.
- **Encryption.** Session packets use AES-256-GCM with a key derived from the session password (PBKDF2-SHA256). The password itself is never sent. The public server uses a well-known password, so there the encryption only keeps out stray packets, not other people.
- **Area of interest.** Players closer than 424 m get every movement frame; farther players get one per second.
- **Vehicle sync.** A received state goes into a snapshot buffer. Every game frame the mod takes the target pose from it and gives the copy a velocity and a turn rate that bring it there. The wheel animation fix is described in [WHEEL_SYNC_FIX.md](WHEEL_SYNC_FIX.md).

Default server port: **UDP 27015**.

## Building

You need Windows x64, Visual Studio C++ Build Tools with the Windows SDK, CMake and Python 3.

```powershell
powershell -ExecutionPolicy Bypass -File .\build.ps1 -Test
```

Add `-Clean` to rebuild everything. The mod appears in `bin\LeoniX Multiplayer.dll`. Without `-Test` the tests are built but not run.

The tests cover the runtime, a network and interpolation bench without the game, wheel logic and hot reload. Server tests:

```powershell
python tests\server_test.py
```

```powershell
python tests\bots_test.py
```

## Running a server

Python 3.8 or newer, standard library only.

```bash
python3 server/leonix_coop_server.py --port 27015 --name "My server" --max-members 50
```

| Option | Default | Meaning |
|---|---|---|
| `--bind` | `0.0.0.0` | address to listen on |
| `--port` | `27015` | UDP port |
| `--max-members` | `5` | players per session, up to 50 |
| `--max-sessions` | `500` | sessions on the server |
| `--max-players` | `0` | players on the whole server, 0 means no limit |
| `--name`, `--mode`, `--language` | | shown in the launcher's server list |
| `--url` | | website shown in the server rules |
| `--password` | | password needed to join (or `LEONIX_SERVER_PASSWORD`) |
| `--chat-file` | | keep the chat history and recent kills on disk |
| `--report-dir` | | save players' sync logs, one file per day |
| `--skin-file` | | where to remember character models |
| `--announce host[:port]` | | add this server to a public server list |
| `--master` | | also keep that public server list |

Open the UDP port in your firewall. On Linux, `server/protect-server.sh` limits how many game packets one address may send.

If you keep `--report-dir` or `--chat-file`, you store data about your players, so tell them.

## Bots

Bots join a server like real players: they walk or drive around the spawn point, can shoot at players or run into them, and can be hit.

```bash
python3 server/leonix_bots.py --host 127.0.0.1 --port 27015 --count 10
```

On Windows they use built-in encryption; on Linux install the `cryptography` package.

## Settings and logs

Files are in the game folder:

| File | What it is |
|---|---|
| `mods\LeoniXMultiplayer\preferences.ini` | settings, reread while the game runs |
| `mods\LeoniXMultiplayer\coop.ini` | server and session settings |
| `mods\LeoniXMultiplayer\car_route.txt` | the recorded test route |
| `bin\LeoniX.log` | mod log; `mp car:` lines show sync error, delay and speed |

Settings useful for testing vehicle sync:

| Setting | Meaning |
|---|---|
| `coop_net_delay`, `coop_net_jitter`, `coop_net_loss` | give the test bot a bad connection: ms, ms, percent |
| `coop_car_wheel_radius_cm` | wheel radius used for wheel motion |
| `coop_car_freeze`, `coop_car_bot_exact` | alternative ways to move the test bot's car |

## Project layout

| Path | What is inside |
|---|---|
| `src/coop.cpp` | other players, vehicles, the game side of the session |
| `src/coop_net.cpp`, `coop_net.h` | protocol, encryption, snapshot buffer, car controller |
| `src/coop_body.cpp` | pose, weapon, health, clothes |
| `src/coop_crowd.cpp`, `coop_damage.cpp`, `coop_world.cpp` | pedestrians, vehicle damage, time and weather |
| `src/lobby.cpp`, `lobby_net.cpp`, `voice.cpp` | chat and voice |
| `src/menu.cpp`, `pause.cpp`, `status_bar.cpp`, `killfeed.cpp`, `console.cpp` | menus and on-screen panels |
| `src/skins.cpp`, `wardrobe_inventory.cpp` | character and clothes |
| `src/wheel_sync.h` | wheel animation of remote cars |
| `server` | relay server, bots, server protection |
| `tests` | tests |
| `tools` | build helper and sync log report |
| `lib` | Opus 1.5.2, already built ([licence](lib/OPUS-LICENSE.txt)) |

`tools/sync_report.py --fetch` reads logs from your own server: set `LEONIX_SSH_SERVER` (`user@host`) and, if needed, `LEONIX_SSH_KEY`.

## Known limitations

- No shared collision physics between two players
- No shared road traffic
- Colour and tuning of other players' cars are not synchronized
- Steering of remote cars is estimated from how they turn
- The first seconds after getting into a car can be rough while the game loads physics around you
- Recent vehicle changes were tested with a bot; changing drivers between two real players still needs testing

## Disclaimer

LeoniX is an unofficial, free fan project, provided "as is". It is not affiliated with or endorsed by the developers or publishers of any game. All trademarks belong to their owners.

License: MIT. The Opus library has its own BSD licence.
