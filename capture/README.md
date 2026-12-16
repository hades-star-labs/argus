# capture

Records the game's traffic with its server, decrypted, and turns recordings into rebuilt matches, replays and saves for
the simulator. A .NET program on the game's own `Logic.dll` (`data/managed/`), with Python servers for the viewers.
The pilot records its own visits; this tool records a game client played by hand.

| Command | Does |
|---|---|
| `make capture-build` | builds it |
| `make capture-test` | checks the handshake, the decoding and the withheld messages with a fake client and server, offline |
| `make capture-record` | records a client on this machine into `~/hades-captures`, or `INTO=<folder>` under it, until Ctrl+C |
| `make capture MODE=rebuild ARGS='--in /captures/<session> --star <id>'` | replays the star through the game's logic, compares every checksum the client sent, and writes the replay beside the recording |
| the same with `--pack /captures/<folder>` | also writes saves of the star for the simulator |
| `make capture MODE=decode ARGS='--in /captures/<session>'` | the session's messages as JSON |
| `make capture MODE=show ARGS='--in /captures/<session>/<file>.bin'` | one message |
| `make replay SESSION=<session> REPLAY_STAR=<id>` | the replay viewer on port 6943 |
| `make simulator` | the simulator on port 7100 |

`/captures` is `~/hades-captures`.

## Recording

`make capture-record` listens on the game's two ports of this machine and passes the traffic to the real server, which
it looks up without the hosts file. The client reaches it while the hosts file has the line
`127.0.0.1 prod.hadesstar.com`. Take that line out afterwards, or the game cannot connect once the recorder stops.
Intercepting the traffic may break the game's terms of service.

## The viewers

`replay/` holds the servers (`serve.py`, `sim_serve.py`) and the simulator's page; the map is drawn by
`viewer/viewer.js`, which the home star viewer shares. They answer on this machine only, because replays name other
players.

The simulator plays a Dark Red Star, or a recorded Quantum Star flare-up from the moment you take your Battleship over,
with the game's own logic. A change to the orders rewinds the run to the first tick where they differ.

## What is never written

- The login, its result, the key handshake and the device-linking messages are listed in a session's index and never
  saved (`Session.WithheldTypes` in `Proxy.cs`). `make capture-test` checks that the password is in no file. The one
  exception is `--keep-login` (`LoginKeeper.cs`), which saves the login of an account the pilot is to play.
- The startup key is read from `client_lib.dll` in memory, and never printed or saved.

Recordings, and everything made from them, stay in `~/hades-captures`: they hold other players' names and chat.

## The protocol

- **Transport:** TCP to `prod.hadesstar.com`, port 13990 or 25565, no TLS.
- **Frame:** a ushort length, or `0xFFFF` and an int32 length, then the payload, AES encrypted.
- **Payload:** a ushort message type, then the fields as .NET's `BinaryWriter` writes them.
- **Keys:** a connection starts on the startup key. The client sends an RSA public key (10099), and the server answers
  with the session key wrapped to it (20044). The recorder puts its own RSA key in between.
- **Lockstep:** the client asks for a command (10052) and runs it only when the server schedules it for a tick (20001),
  never ticking past the server's latest checkpoint (20000). The rebuild replays the same commands at the same ticks.
