# harness

A .NET program that loads the game's own `Logic.dll` and data tables and runs them: star maps, duels and whole Red Star
runs, as the reference for the wiki's fight model and behind the simulator. The game's assemblies stay in
`data/managed/` and are never copied into the repository, the wiki or an image.

It is fixed at game 6.600.1, the last build with .NET assemblies, so it plays the game as it was before 6.625.

| Command | Does |
|---|---|
| `make harness-build` | builds it, and gathers the folder it reads (`.cache/gamedata`) |
| `make harness MODE=<mode> ARGS='<level> <dark> <seed> ...'` | runs one mode |
| `make lab` | plays a whole star with scripted players and writes its replay to `~/hades-lab`; `STAR=drs` or `rs`, `LEVEL`, `SEED`, and `FLEET=<strategy>,...` |
| `make replay FILE=<replay>` | watches it |
| `make simulator` | the simulator: the same runs, with orders you give ([capture/README.md](../capture/README.md)) |

The same arguments always give the same output, so a refactor is checked by comparing a replay from before and after.
The strategies in `strategies/` are described in [strategies/README.md](strategies/README.md). Generated ones live in
`data/strategies/`, recorded spawn plans in `data/spawn-plans/`.

## Modes and options

It has six modes, each taking the star level, `1` for a Dark Red Star (`0` for a Red Star) and a map seed:

- `map` generates the star with the game's own map generator and lists every sector's ships. For each dock point a Destroyer can take at each artifact planet, it also lists how far the other docks are, which is where `STANDOFF_CHANCE` in `build_site.py` comes from.
- `run` also puts a player Battleship at the entry and sends it to the artifact sectors, nearest first. The game's own logic plays out every fight, tick by tick (20 ticks a second), and the harness logs kills, activations, big hits and how each sector ended. With `--ships` it plays up to the star's own limit of Battleships a player (`MaxBattleshipsPerPlayer`) at once, and with `--replay` it records the run for the replay viewer (`capture/README.md`).
- `export` writes generated maps, one JSON object a line, for the fight model: `export <level> <dark> <first seed> <count>`.
- `duel` first empties the star: no Cerberus ships, Destroyers or timed spawns. It then places only the ships named in `--guards` in the top level artifact sector nearest the entry, with the map generator's own placement, and fights them there. A Destroyer among them spawns at the star at `--destroyer-at` seconds and flies to that sector's planet, as the game's own do.
- `travel` empties the star the same way. It lists how far the nearest dock of every sector is from the main dock of every other sector, which is where `TELEPORT_REACH` in `build_site.py` comes from. It then times a flight of 1, 2 and 3 hexes from the entry and one Teleport.
- `cross` empties the star and, for every straight line of three sectors with docks at both ends and asteroid fields in the middle, places the `--guards` in the middle sector and flies a Battleship from one end to the other. It logs the damage taken on the way, which is where `CROSS_EXPOSURE` comes from. The Battleship uses no activated modules. With `--stay` it stays docked next to the guards instead, which is how Bomber rockets from the sector next door were measured.

The scripted player is simple. It fires EMP, Suspend and the other activated modules as soon as an enemy is in weapon range. Repair Drone and Decoy Drone go out once the hull drops below `--hurt`, and Decoy Drone also whenever a Hydra shares the sector. A player cannot order a Battleship into empty space, so when nothing is in range it chases by docking somewhere: at the dock nearest the orbit for a ship circling the sector centre (a Storm), at the dock an enemy is already flying to (a fleeing Bomber), otherwise at the dock nearest the enemy. With `--teleport chase` it uses Teleport for those moves whenever Teleport is ready. While a Destroyer is close, `--destroyer` decides where the Battleship sits: `stay` where it is, `standoff` at a dock inside weapon range but outside the Destroyer's death blast, skimming past it when no dock fits, or `skim` always. With `--tele-finish on`, once a Destroyer is the last enemy and will die within Teleport's wind-up, it starts Teleport for the next target.

With several Battleships, each one works on its own step at the same time, and they share the list of targets. A Battleship never takes work in a sector another one is in or working on, because Solitude only works for a Battleship alone in its sector. The Battleship that takes a Bomber's sector hunts every Bomber in it. A Battleship with nowhere free to go asks again each second, and a destroyed Battleship's unfinished sectors go back to the others. One Battleship plays as it did before fleets were added, apart from the module rules below.

Two rules of play apply to the scripted player and to the fight model alike. While a Hydra or Hydraling has the Battleship among its weapon targets (in the fight model, while one is in the fight), no drone but the Decoy goes out, because every other drone in its sector adds to the damage it deals (AddDPSPerTarget, counted over the whole sector up to 8 other ships, 4 in a White Star and 2 in a Blue Star). EMP, Alpha Shield and Suspend each blunt the enemy's attack, so they go off one at a time where overlapping would waste one: EMP waits while Alpha Shield is up, Alpha Shield while EMP holds the enemies, and Suspend while either is on. EMP goes first.

Destroyers fly to a Battleship and dock beside it, so one dying next to the ship takes it into the blast even when other enemies are left. With `--tele-finish on`, the scripted player then teleports to a dock in the same sector clear of the blast, once the Destroyer will die within about 1.5 s of Teleport's wind-up ending. Without `--tele-finish` the play is unchanged.

| Option | Default | Meaning |
|---|---|---|
| `--bs` | `7` | Battleship level |
| `--modules` | `MassBattery:14,PassiveShield:14,...` | Fitted modules as `Name:level` (game data names). With `--ships`, one loadout per Battleship separated by `\|`; later ships repeat the last |
| `--guards` | none | `duel` and `cross` only: the guards as `Name[:count]`, for example `DarkHydra,DarkDestroyer` |
| `--sectors` | `top` | `top` for artifact sectors at the star's own level, `all` for every artifact sector |
| `--bombers` | `ignore` | `first` to hunt every Bomber covering a sector before fighting its guards; `all` to hunt every Bomber covering any target sector before taking any sector |
| `--ships` | `1` | `run` only: Battleships played at once, up to the star's limit |
| `--replay` | none | `run` only: write the run to this file for the replay viewer, for example `/lab/drs11-12345.json` |
| `--teleport` | `chase` | `never` to fly every chase instead of using Teleport |
| `--destroyer` | `stay` | `standoff` or `skim` to keep out of a Destroyer's death blast; `avoid` to fight it, then step out of the blast or Teleport clear of it in its last seconds |
| `--strategies` | none | `run` only: strategy files, one per Battleship (`/data/strategies/<star type>/<name>.json`); they replace `--bombers`, `--teleport`, `--destroyer`, `--tele-finish`, `--hurt`, `--chase-after`, `--depart-now`, `--modules-when`, `--recover` and `--approach` |
| `--depart-now` | `1` | Seconds after a move order at which the scripted player presses Depart now, as players do; `off` waits the game's 9 s |
| `--spawns` | none | `run` only: a spawn plan (`/data/spawn-plans/<file>.json`) with the server's extra spawns for this star type and level |
| `--modules-when` | `contact` | `threat` to keep EMP, Suspend, Alpha Shield and Barrier for 3 or more enemies in range, a heavy ship or a hurt hull |
| `--recover` | `off` | `on` to refill the shield at a quiet dock and repair before each new target |
| `--approach` | `planet` | `edge` to dock 1,200 to 2,200 from a planet sector's centre instead of on the planet |
| `--tele-finish` | `off` | `on` to Teleport on as the last enemy, a Destroyer, dies |
| `--destroyer-at` | `90` | `duel` only: seconds before a Destroyer spawns at the star |
| `--hurt` | `0.5` | Hull fraction that sends out Repair Drone and Decoy Drone |
| `--cap`, `--step-cap` | `1800`, `600` | Seconds before the whole run, or one sector, is abandoned |
| `--supernova` | `on` | A Red Star explodes at the end of its lifetime (`solar_system_gen_data` `Lifetime`, 600 s at every Dark Red Star level), destroying every ship in it but those docked at the stargate. `on` starts that countdown at the run's start, sends ships whose work is done to the stargate, and runs until 5 s after the explosion; the result line then reports `done` only when the work finished before it. `off` runs without it |
| `--trace` | off | Print the Battleship's state every N seconds |
| `--stay` | off | `cross` only: instead of flying through, stay docked at one end for N seconds and log every rocket fired and hit taken |
| `--big-hit` | `1500` | Log any single tick that takes at least this much hull and shield |
