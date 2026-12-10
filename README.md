# GridBots

Write a script for a robot, then watch it fight three others on a 40x40 grid. You never control the
robot during a match. Only your script does. GridBots can also evolve scripts automatically: it
mutates a champion script over thousands of generations and keeps the changes that win.

This README is written for QA testers. It lists every feature, the full script language, every
setting, every file the program writes, and a test guide with expected results.

Contents

[What's new in this version](#whats-new-in-this-version)

1. [Components](#1-components)
2. [Build and self-tests](#2-build-and-self-tests)
3. [Quick start](#3-quick-start)
4. [Game rules](#4-game-rules)
5. [Script language reference](#5-script-language-reference)
6. [Command line reference](#6-command-line-reference)
7. [Windows GUI reference](#7-windows-gui-reference)
8. [Maps](#8-maps)
9. [Evolution](#9-evolution)
10. [Settings reference](#10-settings-reference)
11. [Run folder and file formats](#11-run-folder-and-file-formats)
12. [QA test guide](#12-qa-test-guide)
13. [Known behaviors that are not bugs](#13-known-behaviors-that-are-not-bugs)
14. [Source layout](#14-source-layout)

---

## What's new in this version

**Shockwave, snare, bomb, harvester and shield** (newest)

- Five more build types, for 13 in all. Rules in section 4.1, settings in section 10.
  - `build shockwave` hits every enemy within `shockwave_range` tiles (default 2, a square) for
    `attack_damage`, with no tile ahead and no facing needed. Walls block it; `defend` and shields
    stop it. It also destroys enemy turrets, chargers, bombs and harvesters in range.
    `shockwave_max` per battle (default 8).
  - `build snare` lays a hidden snare on the tile ahead. An enemy that steps on it is rooted for
    `snare_ticks` ticks (default 3): it cannot move or use a portal. Its `seen` becomes `SNARE`.
  - `build bomb` puts a bomb on the tile ahead that goes off `bomb_fuse` ticks later (default 3) and
    hits every enemy within `bomb_range` (default 1). Scans see it as `BOMB`; one attack defuses it.
  - `build harvester` puts a harvester on the tile ahead that feeds its builder `harvester_rate`
    energy a tick (default 4) from anywhere on the map, `start_energy` in all, then disappears.
    `harvester_total` per battle (default 1). `harvestor` is accepted as a spelling.
  - `build shield` puts a shield on the builder that takes the next hit of any kind, or expires after
    `shield_ticks` ticks (default 10). The new read-only value `isshielded` is 1 while it is up.
- Mutation can write all five, compare `seen` with `SNARE`, `BOMB` and `HARVESTER`, and test
  `isshielded` (section 9.8).
- Drawn in the GUI and the replay viewer: shockwave and bomb blasts as squares showing their reach,
  snares as an X in the owner's color, bombs as dark circles that turn orange on their last tick,
  harvesters as gold boxes that drain, a cyan ring around a shielded robot, a violet box around a
  snared one. The GUI's robot cards show `[shd N t]` and `[snared N t]`, and `gridbots run` prints a
  fourth table with these types (section 12, D2).

**protective.gb, a defensive sample bot**

- `bots/protective.gb` builds a harvester, walls itself in on its first ticks while the aggressive bots
  fight, breaks out at tick 150 (or when one enemy is left), then hunts with shockwaves and shields.
  In mazes with `build_cost = 20` it outscores hunter, challenger and champion in every mix tested
  (section 3).
- The Evolve tab's `Start from...` menu lists it as a sample starting script.
- **Starting scripts over the size limits.** `New run` in the GUI now offers to raise `max_statements`
  and `max_depth` when a starting script exceeds them, and `gridbots evolve` prints a note. Before, such
  a run rejected almost every mutant. The default `max_statements` is now 300, so `protective.gb` (225 statements) fits without raising it.

**Portals**

- `build portal` sends its builder to a random free tile within `portal_range` tiles (default 2) of a
  random living enemy, facing that enemy, never a wall, battery, robot, mine, turret, charger, tripwire, or the tile where a
  decoy is about to appear. `portal_range = 0` lands anywhere on the arena. It costs `build_cost`,
  needs no tile ahead, and each robot may use `portal_max` of them per battle (default 4).
- It is meant for mazes, where a robot can circle the same corridors for a whole battle. In tests,
  landing near an enemy more than doubled kills, landing anywhere did not help, and evolution adopted
  portals once the robot arrived facing its target. See 4.1 for the rules and
  9.8 for the numbers.
- Drawn in the GUI and the replay viewer as a ring at both ends of the jump with a dotted line between.
  The CLI building table and the GUI robot cards count portals used.

**Evolution**

- **`build_types` defaults to `auto`.** Mutation now writes whichever build types `build_allowed`
  permits, so the GUI's Builds chips control scripts and evolution together. Before, a separate hidden
  list (`wall, mine, turret`) limited mutation, and a run that deleted its decoy or charger code could
  never get it back. An explicit list still works and only narrows the choice. Runs made earlier keep
  the list saved in their `settings.cfg`. See 9.8.
- **Opponents can be named.** `outsider` and `holdout` accept a bot name such as `builder`, found as
  `builder.gb` in a `bots` folder (current folder, next to the program, and for the GUI the repo's
  `bots` folder). Before, only the four sample names and explicit paths worked, and an unknown name
  turned the whole gauntlet off for the run with only a one-line note. See section 10.
- **A missing opponent is no longer silent.** The command line prints a note, the GUI asks before it
  starts a run whose outsider or holdout bots cannot be loaded, and Apply on the Scoring tab refuses
  and names the problem.
- **Section 9 is rewritten** into a full explanation of the evolution process: the order of one
  generation, the fitness math, every mutation and its weight, selection and confirmation, each
  safeguard, how to read a run, and two case studies of runs that went wrong.

**Building** (all new; off while `build_cost = 0`)

- Seven things a robot can build with `build <type>`: `wall`, `mine`, `turret`, `decoy`, `charger`,
  `tripwire`, `smoke`. Rules and limits in section 4.1.
- A decoy is a clone that runs a fresh copy of its builder's script (`clone` is 1 inside it), cannot
  refuel or build, is recognized as friendly by its builder, and vanishes when the builder dies.
- Chargers cover a square (`charge_range`, default 2) and charge any robot. Up to 2 per robot per battle, one standing at a time.
- New senses `tripx`, `tripy` and `clone`, new constants `MINE`, `TURRET`, `DECOY`, `CHARGER`, `TRIPWIRE`
  and `SMOKE`.
- `build_allowed` chooses which types may be built at all, for scripts and for evolution.
- `bots/builder.gb`, a sample that uses building as its main strategy.
- The CLI, GUI and replay viewer draw built walls, mines, turrets, tripwires, chargers, smoke and clones,
  and the stats tables add building columns.

**Windows GUI**

- **Outsider Browse button.** `Browse...` next to `Outsider bot(s)` picks a `.gb` file. Ctrl+click adds
  it to the list (up to 3).
- **Defaults.** Evolution runs now default to `build_cost = 20` (building on) and the script budget is 300 instructions per tick (was 256). The Builds menu is disabled while `build_cost` is 0. Runs saved before building existed still resume with building off. The Open Classic and Maze Standard presets keep building off.
- **Builds chips** on the Scoring tab: one per type, green when allowed.
- **Load .cfg and Defaults no longer drop hidden settings.** Apply used to rebuild from the old applied
  values plus the visible fields, so anything with no field on the tab (holdout, archive, building
  limits) was lost. They are kept now.
- **Scoring tab layout** fixed: the hint line under the Apply buttons was cut off at the window edge.
- **Stale `build_types` in `gridbots_gui.cfg`** is ignored, so the chips are the only control.
- **Crash risk fixed:** a clone that died in the same tick as a hit or turret shot against it left
  nothing to draw the hit at. Events now carry the target tile.

---

## 1. Components

| Component | What it is |
|---|---|
| `gridbots` | Command line program: run one battle, run many, check scripts, evolve scripts |
| `gridbots_gui.exe` | Windows GUI with four tabs: Battle, Evolve, Code, Scoring (Windows only) |
| `viewer/replay.html` | Browser page that plays back a replay `.json` file |
| `bots/*.gb` | Sample scripts (see section 3) |
| `gridbots_tests`, `gridbots_evolve_tests` | Automated rule tests and evolution tests |

Feature list at a glance:

- Script language with variables, memory array, `if/elif/else`, `while/break`, math and random
- Virtual machine with a per-tick instruction budget (the "monitor") and strikes for runaway scripts
- Simultaneous-turn arena: 4 robots, batteries, attack, defend, scanning, collisions
- Two map types: open arena, or seed-generated wall mazes
- Scoring system with adjustable weights
- Battle replays (JSON) and a browser viewer
- Evolution mode: elite plus three tiered mutants per generation, paired statistics, confirmation
  on fresh battles, dead-code pruning, benchmark against sample bots
- Evolution safeguards: outsider gauntlet, identical-behavior filter, archive of past champions
  (used as gauntlet opponents and in a history check), held-out score, `best.gb` (the champion with
  the best held-out score)
- Building (`build_cost` above 0): walls, mines, turrets, decoy clones, chargers, tripwires, smoke,
  portals, shockwaves, snares, bombs, harvesters and shields, each switchable with `build_allowed`,
  and evolvable (section 9.8)
- Opponents for the gauntlet and the held-out check can be sample bots, `.gb` files or bots found by
  name in a `bots` folder
- Fully reproducible runs from one master seed, on any thread count, stopped and resumed or not
- Crash-safe run files: a crash or power loss mid-generation is repaired on resume
- Command line tools: `check`, `fmt`, `mutate`, `map`, `run`, `match`, `evolve`

---

## 2. Build and self-tests

    cmake -S . -B build && cmake --build build --config Release

No CMake (all engine files plus `main.cpp`):

    g++ -std=c++17 -O2 -pthread -Isrc src/lang.cpp src/ast.cpp src/vm.cpp src/map.cpp src/arena.cpp src/replay.cpp \
        src/mutate.cpp src/score.cpp src/evolve.cpp src/main.cpp -o gridbots

Windows GUI (built automatically by CMake on Windows):

    g++ -std=c++17 -O2 -Isrc <the engine files above> src/gui_main.cpp -o gridbots_gui.exe -mwindows -lgdiplus -lcomdlg32 -lgdi32

Self-tests (run these first on every build):

    build/gridbots_tests            # rule tests. Expected last line: all tests passed
    build/gridbots_evolve_tests     # evolution tests. Expected last line: all evolution tests passed
    ctest --test-dir build          # runs both

Both suites passed on the Linux command line build of the current source. The GUI source
(`gui_main.cpp`) has not been compiled outside Visual Studio, so a clean Windows build of the GUI is
the first QA task (see section 12, area G).

---

## 3. Quick start

    gridbots check bots/hunter.gb
    gridbots run bots/hunter.gb bots/scavenger.gb bots/camper.gb bots/wanderer.gb --seed 3 --watch
    gridbots run <bots> --replay out.json     # then open viewer/replay.html and load out.json
    gridbots match <bots> --rounds 300        # points, wins, average placement

Pass 1 to 4 scripts. The same script may be passed more than once. One script runs solo until it runs
out of energy.

Sample bots in `bots/`:

| File | Behavior |
|---|---|
| `hunter.gb` | Wanders, attacks anything ahead, turns toward whoever hit it, grabs batteries when low |
| `scavenger.gb` | Hunts for batteries with `scan at` when low on energy, walks to them, fights when hit |
| `camper.gb` | Stands still, spins, attacks what it sees, defends when hit |
| `wanderer.gb` | Random walk, attacks what is ahead |
| `rational.gb`, `rational_evolved.gb` | Large hand-designed and evolved bots (about 500 instructions each) |
| `builder.gb` | Hand-designed like `rational.gb`, with building as its main plan: decoy clones that hunt, a mined trail, turrets between it and enemies, chargers when low. Needs `build_cost` above 0 (tuned at 20) |
| `protective.gb` | Defensive: builds a harvester, walls itself in on its first ticks while the others fight, breaks out at tick 150 or when one enemy is left, then hunts with shockwaves at enemies 1 or 2 tiles away and shields when hit or low. Needs `build_cost` above 0 (tuned at 20, maze, all build types allowed); plays like `rational.gb` when building is off |
| `empty.gb` | Zero-byte script. Compiles, but strikes on every tick (see section 13) |

Reference output (open map, seed 3, bots in the order hunter, scavenger, camper, wanderer):

    Finished after 500 ticks.
    Place Bot               Kills  Alive  Energy DmgDealt  Refuels Strikes
    1     hunter                0    yes     434        0        2       0
    2     scavenger             0     no       0        0        0       0
    2     camper                0     no       0        0        0       0
    2     wanderer              0     no       0        0        0       0

Adding `--map maze` gives hunter 485 energy and 1 refuel, with the other three eliminated. These values
are identical between the original build and the current build, so they make good regression checks.

How `protective.gb` does in mazes with `build_cost = 20` and every build type allowed (6000 battles per
row, points per battle and share of battles won). `best` is the best bot of an evolution run that used
`protective.gb` as its outsider: an evolved hunter with an early harvester, a shield before it attacks,
mines and portals. Its two rows use that run's settings (`portal_range = 3`).

| Field | protective | Opponents |
|---|---|---|
| hunter, challenger, champion | 7.11, wins 54% | 4.22, 6.05, 5.84 |
| three champions | 6.64, wins 67% | 4.07, 4.01, 4.09 |
| three challengers | 6.68, wins 41% | 5.91, 5.94, 5.85 |
| three hunters | 8.14, wins 53% | 4.58, 4.56, 4.60 |
| builder, rational_evolved, challenger | 7.08, wins 48% | 5.82, 5.43, 6.67 |
| hunter, challenger, champion, open map | 6.83, wins 52% | 4.10, 5.31, 8.09 |
| three copies of best | 5.44, wins 22% | 8.55, 8.52, 8.67 |
| best, hunter, challenger | 6.55, wins 35% | 12.44, 3.92, 5.07 |

On the open map champion scores more through kills (about 0.7 a battle), and the evolved `best` beats it
everywhere. Walls are the trade-off in its design: they raise its win rate in every field, but cost it
0.2 to 1.0 points in most of them, because hiding earns no kills. The header of the script lists what
each part is worth.

---

## 4. Game rules

- 4 robots start on random free tiles facing random directions, with 500 energy each.
- Every tick costs 1 energy. At 0 energy the robot is destroyed. Last one standing wins.
- 20 batteries lie on random free tiles. `refuel` on a battery tile sets energy to full and destroys
  the battery.
- Every action takes exactly one tick: move, turn, scan, attack, defend, refuel, build, wait.
- All robots act simultaneously. Order inside a tick:
  1. Scripts run and scans read the world (as it was at the start of the tick).
  2. Turns and defends apply.
  3. Moves resolve, then mines stepped on click, then builds (so a robot stepping onto a tile blocks a
     build there).
  4. Refuels resolve (before damage, so a refuel can save a robot hit this tick), then chargers and
     harvesters give energy.
  5. Attacks resolve against the new positions, then shockwaves, then mines that clicked last tick go
     off, then turrets fire, then bombs whose fuse ran out go off.
  6. Upkeep (1 energy), damage, deaths.
- Moves: a robot only moves the way it faces. Walls, the arena edge and stationary robots block. Two
  robots entering the same tile, or swapping places, both bounce. Following a robot that is moving
  away works.
- `attack` hits the tile ahead for 100 damage. A target that is `defend`ing that tick takes nothing,
  and a target with a shield loses the shield instead (4.1). Either way the attacker gets `ok = 0` and
  the target does not get `attacked`.
- A kill is credited to the last robot that hit the victim on the tick it died.
- Building (off by default, see 4.1): `build wall`, `build mine` or `build turret` on the tile ahead.
- A scan result is available when the script resumes on the next tick.
- Monitor: a script gets 300 VM instructions per tick. If it spends them without acting (an endless
  loop), the robot idles that tick (a "strike") and resumes where it stopped on the next tick.
- When a script reaches its last line it starts over from the top.
- The battle ends when 1 or fewer robots are alive (solo: when the robot dies), or at 20000 ticks.
- Placement is by survival: robots that died later place better; robots that die on the same tick
  tie and share a place.

Default rule values (all changeable, see section 10):

| Rule | Default | Setting |
|---|---|---|
| Arena size | 40 x 40 | fixed |
| Start and max energy | 500 / 500 | `start_energy`, `max_energy` |
| Batteries | 20 | `batteries` |
| Attack damage | 100 | `attack_damage` |
| Attack range | 1 | `attack_range` |
| Scan range | 10 | `scan_range` |
| Instructions per tick (monitor) | 300 | `budget` |
| Hard stop | 20000 ticks | fixed |

Coordinates: (0,0) is the top-left tile, x grows east, y grows south. Directions: NORTH=0, EAST=1,
SOUTH=2, WEST=3.

### 4.1 Building: walls, mines, turrets, decoys, chargers, tripwires, smoke, portals, shockwaves, snares, bombs, harvesters and shields

Building is off until `build_cost` is above 0. With it off, every `build` fails (`ok = 0`) and costs
only the tick, and battles play out exactly as before building existed.

| Setting | Default | Meaning |
|---|---|---|
| `build_cost` | 0 for `run` and `watch`, 20 for evolution runs (GUI and `gridbots evolve`) | Energy per wall, mine or turret. 0 = building off, and then every `build` fails and the Scoring tab's Builds menu is disabled. 50 (a tenth of max energy) is a reasonable start |
| `build_max` | 8 | Walls one robot may have standing at once. A wall that breaks frees a slot |
| `wall_hits` | 3 | Landed attacks that break a built wall |
| `mine_max` | 8 | Mines one robot may have laid at once. A mine that goes off frees a slot |
| `decoy_max`, `decoy_energy` | 2, 150 | Decoy clones one robot may have at once, and the energy each starts with |
| `charger_total` | 2 | Chargers one robot may build in a whole battle (one standing at a time) |
| `charge_amount`, `charge_rate` | 80, 4 | Energy a charger holds, and gives per tick to each robot in range |
| `charge_range` | 2 | A charger feeds robots up to this many tiles away (a square, like `scan at`); 0 = its own tile only |
| `trip_max` | 4 | Tripwires per robot. They never go away, so this is per battle |
| `smoke_max`, `smoke_ticks` | 2, 40 | Smoke clouds one robot may have at once, and how long each lasts |
| `portal_max` | 4 | Portals one robot may use per battle |
| `portal_range` | 2 | A portal lands within this many tiles (a square, like `scan at`) of a random living enemy. 0 = anywhere on the arena. Up to 20 |
| `shockwave_max`, `shockwave_range` | 8, 2 | Shockwaves one robot may use per battle, and their reach (a square). Range 1 to 10 |
| `snare_max`, `snare_ticks` | 4, 3 | Snares one robot may have waiting at once, and the ticks a snared robot is rooted |
| `bomb_max`, `bomb_fuse`, `bomb_range` | 2, 3, 1 | Bombs one robot may have armed at once, the ticks until one goes off, and its blast reach (a square). Range 1 to 5 |
| `harvester_total`, `harvester_rate` | 1, 4 | Harvesters one robot may build per battle (one standing at a time), and the energy one gives per tick |
| `shield_ticks` | 10 | Ticks a shield lasts if it takes no hit |
| `build_types` | auto | Types evolution may write: `auto` follows `build_allowed`, or a list (see 9.8) |
| `build_allowed` | all thirteen | Types that can be built in battles at all, by evolved and hand-written scripts alike. `none` = no building. The GUI's Scoring tab has a Builds menu with a check per type |

One turret per robot at a time is fixed (not a setting).

`build wall`, `build mine`, `build turret`, `build decoy`, `build charger`, `build tripwire`,
`build smoke`, `build snare`, `build bomb` and `build harvester` place one on the tile ahead.
`build portal`, `build shockwave` and `build shield` need no tile ahead: a portal moves the builder, a
shockwave goes off around it, and a shield goes on it (below). A build fails (`ok = 0`, no energy spent)
when:

- the tile is off the arena, or holds a wall, battery, mine, turret, decoy, charger, tripwire, snare,
  bomb or harvester, or holds a robot after this tick's moves (smoke only needs a tile that is not a
  wall, see below);
- two robots build on the same tile in the same tick (both fail);
- the robot is at its limit for that type;
- the robot has `build_cost + 1` energy or less, so a build alone never kills the builder;
- the value after `build` is not one of the thirteen types, or that type is not in `build_allowed`;
- the builder is a decoy clone (clones cannot build).

On success the robot pays `build_cost` (on top of the usual 1 per tick). Everything a robot built
stays when it dies, and its mines and turret still score for it.

**Walls** behave like maze walls for moves, scans (they read as `WALL`) and attack lines, except:

- **They break.** An attack whose line reaches a built wall hits the wall instead (attacker `ok = 1`).
  After `wall_hits` hits it is gone. All hits in a tick count, and walls fall only after every attack
  that tick has resolved, so two robots hitting one wall together both get credit and the robot order
  never matters. Wall hits are not damage points (`w_damage`).
- **They shield at once.** Builds resolve before attacks, so a wall built this tick already blocks an
  attack from that side this tick.

Maze walls never break; an attack on one does nothing (`ok = 0`). Batteries never respawn, so a robot
that walls itself in has to break out before it runs out of energy.

**Mines** are hidden: scans report the tile as `EMPTY`, and they do not block moves.

- When another robot steps onto a mine, the mine clicks. The robot hears it: at the end of that tick its
  `seen` becomes `MINE` (and `seen_dir` -1), and it stays `MINE` until its next scan.
- The mine goes off on the next tick, in the attack step, and hits the robot that clicked it for
  `attack_damage`, wherever that robot is now. (A robot moves at most one tile, so it is still in the
  blast.) `defend` on that tick blocks it.
- Either way the mine is spent. Its layer gets the damage points and, if the blast kills, the kill. The
  layer gets no energy.
- A robot's own mines never click for it. A clicked mine clicks only once.

Why the one-tick fuse: a robot cannot `move` and `defend` in the same tick, so a mine that went off on
contact could never be defended against. With the fuse, `if seen == MINE then defend` is a complete
counter, and evolution can find it.

**Turrets** stand on their tile like a robot: they block moves, a scan reports them as `TURRET`, and one
landed attack destroys one (attacker `ok = 1`, no damage points).

- From the tick after it is built, a turret fires every tick, in the attack step, at the nearest robot
  other than its builder in a straight line (north, east, south or west) within `attack_range`. Walls
  block its line. Ties go north, east, south, west, in that order.
- A hit does `attack_damage`, sets `attacked` and `hit_dir` (pointing at the turret) on the target, and
  credits the builder with the damage points and any kill. Then the turret is spent and removed.
- `defend` blocks a shot. The turret stays and fires again next tick.
- Only one turret per robot can stand at a time, so it is a single trap. Mines are the ones you scatter.

Order inside the attack step: robot attacks, then shockwaves, then mines going off, then turrets, then
bombs. A robot killed by more than one of these in a tick is credited to the last one.

**Decoys** are clones. `build decoy` puts a new robot on the tile ahead, facing the builder's way. It
joins at the end of the tick and acts from the next one. A clone:

- runs its own copy of the builder's script, started fresh (variables and `mem` at 0) with its own
  `rand()` stream. The read-only value `clone` is 1 in a clone and 0 in a player, so one script can
  tell the two roles apart (`if clone then ...`);
- starts with `decoy_energy` energy, pays the usual 1 per tick, and cannot refuel or build (both
  fail with `ok = 0`), so it lives at most `decoy_energy` ticks. Chargers do not feed clones;
- is a robot in every other way: it moves, scans, attacks and defends, blocks moves, and takes hits,
  mine blasts and turret shots. To enemies a scan reads it as `ENEMY`, with its facing in `seen_dir`;
- plays for its builder. To the builder and its other clones a scan reads it as `DECOY` (6), and a clone
  reads its builder as `DECOY` too. They cannot hurt each other: an attack between a builder and its
  own clone (or two clones of one builder) does nothing (`ok = 0`, no damage, no points). The builder's
  turret and mines ignore its clones;
- earns for its builder. Damage it does to enemy players counts as the builder's damage points, and a
  kill it lands counts as the builder's kill;
- never places or scores itself. Damage done to a clone gives no points to anyone, killing one is not a
  kill, and clones do not count as robots alive: the battle ends when one player is left, whatever
  clones remain. The builder's `decoysStruck` count (shown in `run`) goes up when an enemy kills one;
- leaves with its builder: when the builder dies, its clones disappear at the end of that tick.

A builder may have `decoy_max` clones at once; a slot frees up when a clone dies. Clones in events
(hits, turret shots, mine blasts) are numbered after the players.

**Chargers** refill energy. Every player within `charge_range` tiles of a charger (a square: up to
that many tiles away in both x and y, walls do not matter) gets `charge_rate` energy each tick after the
moves, in the refuel step, never past max energy, with no action needed. Any player is charged, not just
the builder; clones are not. Once a charger has given `charge_amount` in total it is gone. When it has
less left than the robots in range would take, it splits what is left in proportion to what each would
take (rounded down), so the robot order never matters. Robots can walk onto it; a scan reads it as
`CHARGER` (a robot on it reads as `ENEMY`). One landed attack on an empty charger destroys it. A robot
may have one charger standing and build `charger_total` in a battle; the per-battle limit stops a robot
from living forever on chargers (at cost 20, two chargers net it at most about 120 energy, against 500
for one battery).

**Tripwires** are invisible like mines and never go away. When another robot moves onto one, the
builder learns where: the read-only values `tripx` and `tripy` hold that tile for the builder's next
tick, and are -1 on any tick after which nothing was crossed. If several are crossed in one tick, the
first robot in robot order decides the tile. The robot that crossed it learns nothing. A robot's own
tripwires do nothing for it. Tripwires cannot be attacked or built on.

**Smoke** blocks sight. It covers the tile ahead and the two tiles beside that one (across the robot's
facing), skipping walls and the arena edge, and may cover robots, batteries and other builds. A scan
whose line passes through smoke, or ends in it, reports `SMOKE` at the first smoky tile, for every
robot, the builder included. A scan from a robot standing in smoke still sees out. Smoke does not block
moves, attacks or turret shots. A cloud built on tick T affects scans on ticks T+1 to T+`smoke_ticks`,
then clears. A robot may have `smoke_max` clouds at once.

**Portals** move the builder, not a tile. `build portal` sends the robot to a random free tile: one that
holds no wall, battery, robot, mine, turret, charger or tripwire, and is not where a decoy is about to
appear. With `portal_range` above 0 (default 2), the program picks a random living enemy player (decoy
clones do not count) and the tile lies within `portal_range` tiles of it, in the square `scan at` uses,
so the robot can land beside, behind or in front of it. If there is no free tile around that enemy, the
others are tried in turn, and if none has room, the robot lands anywhere. With `portal_range = 0` it
lands anywhere on the arena. A robot that lands near its target turns to face it, along whichever axis
it is farther away on (east or west when the distances are equal). Directly beside the target, that
means an `attack` on its next tick can hit. Diagonally beside, it faces the right way but the target is not in
line yet. Landing anywhere (range 0, or the fallback) keeps the robot's facing. Smoke does not matter. The tile ahead does not matter, so
a robot facing a wall can still use one. Portals resolve after every other build of the tick, so a robot
never lands on something built that tick. When two robots use portals in the same tick, the earlier one
in robot order lands first and the second cannot land on it. Each robot may use `portal_max` portals per
battle (default 4). A portal fails, at no cost, when the robot is out of portals, has `build_cost + 1`
energy or less, `portal` is not in `build_allowed`, the robot is a decoy clone, or no free tile exists.
Destinations come from their own random stream (`SS_PORTAL`), so using a portal never changes any other
random number in the battle. Nothing is left behind, and scans never see a portal. `ok` is 1 after a jump,
and `x` and `y` show the new tile on the next tick. A snared robot cannot use a portal (it fails at no
cost), and a portal never lands on a snare, bomb or harvester.

**Shockwaves** go off around the builder. `build shockwave` costs `build_cost` and hits every enemy robot
(players and their clones) within `shockwave_range` tiles, in the square `scan at` uses, for
`attack_damage` each. It needs no tile ahead and no facing, so it reaches enemies beside and behind the
robot, and enemies 2 tiles away that cannot strike back yet. It resolves right after the tick's robot
attacks, against positions after the moves. A wall on the straight line to a target blocks it (smoke does
not). A target that is defending takes nothing, and a shielded target loses its shield instead. A hit
counts as the builder's damage points and kill like an attack, and sets the target's `attacked`, with
`hit_dir` pointing back toward the builder. In the same reach it destroys enemy turrets, chargers, bombs
and harvesters it has a line to. It never hurts the builder's own robots or builds, and it does not damage
walls. Each robot may use `shockwave_max` per battle (default 8). It fails at no cost when the robot has
used them all, has `build_cost + 1` energy or less, `shockwave` is not allowed, or the robot is a clone.
`ok` is 1 when it went off, even if it hit nothing.

**Snares** are hidden like mines: scans read the tile as `EMPTY` and robots can walk onto it. When an
enemy steps on one (its own builder never sets one off), the snare is used up and the robot is rooted
for the next `snare_ticks` ticks (default 3): its moves fail with `ok = 0` and so do its portals. It can
still turn, scan, attack, defend and build. At the end of the tick it stepped on the snare its `seen`
becomes `SNARE` (12, `seen_dir` -1). A robot may have `snare_max` snares waiting at once (default 4).

**Bombs** sit on the tile ahead and go off `bomb_fuse` ticks after they are built (default 3): a bomb
built on tick T goes off on tick T + 3, as the last part of the attack step. It hits every enemy robot
within `bomb_range` tiles (default 1, the 3 by 3 square around it) that it has a line to through no
wall, for `attack_damage`, with the same defend and shield rules as a shockwave, and destroys enemy
turrets, chargers and harvesters in range. The builder gets the damage points and any kill; its own
robots are safe. A scan reads a bomb as `BOMB` (13), and robots can walk onto it. One landed attack on
its tile defuses it (attacker `ok = 1`, by anyone, the builder included), and an enemy shockwave that
reaches it destroys it too. A robot may have `bomb_max` bombs armed at once (default 2).

**Harvesters** feed their builder. A harvester on the tile ahead gives its builder `harvester_rate`
energy every tick (default 4), wherever the builder is, in the refuel step after chargers, never past
max energy. It holds `start_energy` in all (500 by default), so it is gone once it has given that much,
and it disappears when its builder dies. At full energy it gives only the 1 a tick that upkeep costs,
so it works like a store of energy that drains slowly until it is needed. A scan reads it as
`HARVESTER` (14), robots can walk onto it, and one landed attack on its tile destroys it (by anyone),
as does an enemy shockwave or bomb that reaches it. A robot may build `harvester_total` per battle
(default 1), one standing at a time.

**Shields** go on the builder. `build shield` costs `build_cost` and puts a shield on the robot for
`shield_ticks` ticks (default 10), counting the tick it is built. Builds resolve before attacks, so a
shield built this tick already works this tick. The shield takes the next hit of any kind (attack,
shockwave, mine, turret shot or bomb) and is gone: the hit does no damage, an attacker gets `ok = 0`,
and the robot does not get `attacked`. A second hit in the same tick lands. A robot that defends keeps
its shield, because `defend` blocks first. The read-only value `isshielded` is 1 while the shield is up,
so a shield that disappears before its time is a sign of a blocked hit. There is no limit per battle,
but a robot cannot build a new shield while one is up (it fails at no cost). Shields are invisible to
scans. Because building one takes the robot's tick, a shield raised while an enemy is already striking
every tick is no better than `defend`; it pays when it is up before the next hit lands while the robot
attacks (see `bots/protective.gb`).

---

## 5. Script language reference

### 5.1 Basics

- One command per line, or separate commands with `;`.
- `#` starts a comment that runs to the end of the line.
- Not case sensitive. `IF SEEN == ENEMY THEN ATTACK` is valid.
- Indentation is free (spaces or tabs). Windows (CRLF) and Unix (LF) line endings both work.
- Numbers are integers from 0 to 1,000,000,000. Negative numbers use unary minus (`-5`).
- All values are 32-bit integers that wrap on overflow.
- Variable names are letters, digits and underscores, starting with a letter or underscore.
  Variables need no declaration and start at 0.

### 5.2 Actions (each costs exactly one tick)

| Command | Meaning |
|---|---|
| `move` | Step one tile in the facing direction |
| `turn left` / `turn right` / `turn back` | Rotate 90 degrees left, 90 degrees right, or 180 degrees |
| `turn <expr>` | Face an absolute direction: `NORTH`, `EAST`, `SOUTH`, `WEST`, or a number (taken modulo 4) |
| `scan ahead N` (also `scan forward N`) | Look N tiles ahead in a straight line. N is 1 to `scan_range`. Plain `scan` or `scan ahead` means N = 1 |
| `scan at X, Y` | Look at one tile within `scan_range` tiles (square radius) of the robot |
| `attack` / `attack ahead N` | Hit the tile N ahead. Default N = 1. N must be between 1 and `attack_range` (default 1) |
| `defend` | Block attacks this tick |
| `refuel` | Take a battery on your own tile |
| `build wall` / `mine` / `turret` / `decoy` / `charger` / `tripwire` / `smoke` | Build on the tile ahead (needs `build_cost` above 0, see 4.1) |
| `build portal` | Jump to a random free tile (needs `build_cost` above 0, see 4.1) |
| `build snare` / `bomb` / `harvester` | Build on the tile ahead (see 4.1) |
| `build shockwave` | Hit every enemy within `shockwave_range` (see 4.1) |
| `build shield` | Put a shield on this robot (see 4.1) |
| `wait` | Do nothing for a tick |

Outcomes:

- A scan with N outside 1 to `scan_range` (or `scan at` outside the radius) sets `seen = EMPTY`,
  `ok = 0`, and still costs the tick.
- A scan of a tile outside the arena reports `WALL`.
- An attack with N outside 1 to `attack_range` does nothing (`ok = 0`) and still costs the tick.
- `refuel` off a battery tile does nothing (`ok = 0`).
- `build` fails quietly with `ok = 0` in the cases listed in 4.1 and still costs the tick.

### 5.3 Free statements (cost no ticks, but count toward the 300-instruction monitor)

    name = expression              # assign a variable
    mem[i] = expression            # memory array write
    if cond then <command>         # one-line form: exactly one statement after then
    if cond                        # block form; "then" is optional
      ...
    elif cond
      ...
    else
      ...
    end
    while cond
      ...                          # break leaves the loop
    end

Rules:

- `elif` must be followed by its commands on the following lines. `elif x then move` on one line is
  an error.
- `break` is only allowed inside a `while`.
- `else` and `elif` are optional.

### 5.4 Expressions

Operators from lowest to highest precedence:

| Level | Operators |
|---|---|
| 1 | `or` |
| 2 | `and` |
| 3 | `not` |
| 4 | `==  !=  <  <=  >  >=` (left to right, result is 1 or 0) |
| 5 | `+  -` |
| 6 | `*  /  %` |
| 7 | unary `-`, parentheses |

Functions:

| Function | Result |
|---|---|
| `rand(n)` | Random integer from 0 to n-1 (0 if n is 0 or less). Each robot has its own repeatable stream |
| `abs(n)` | Absolute value |
| `min(a, b)`, `max(a, b)` | Smaller or larger of two |
| `dist(x, y)` | Manhattan distance (|dx| + |dy|) from the robot to tile (x, y) |
| `mem[i]` | Memory slot read. `i` wraps modulo 64, including negative values |

Arithmetic edge cases (all confirmed against the compiler): division by zero gives 0, modulo by zero
gives 0, truthiness is "not zero".

### 5.5 Read-only values (cannot be assigned)

| Name | Meaning |
|---|---|
| `x`, `y` | Position |
| `dir` | Facing (0 to 3) |
| `energy` | Current energy |
| `seen` | Result of the last scan: `EMPTY`=0, `WALL`=1, `BATTERY`=2, `ENEMY`=3 (an enemy robot or an enemy's clone), `TURRET`=5, `DECOY`=6 (a robot on its own side: its clone, or its builder), `CHARGER`=7, `SMOKE`=9, `BOMB`=13, `HARVESTER`=14. Becomes `MINE`=4 when the robot steps on an enemy mine, and `SNARE`=12 when it steps on an enemy snare |
| `seen_dir` | Facing of the enemy seen (or -1) |
| `ok` | Did the last action work (move happened, attack hit a robot, a built wall or a turret, refuel took a battery, scan was in range, build succeeded) |
| `attacked` | 1 if you took damage last tick |
| `hit_dir` | Direction the attacker is in (or -1), good for `turn hit_dir` |
| `tick` | Current tick number |
| `alive` | Robots alive at the start of this tick |
| `width`, `height`, `maxenergy` | Arena size and max energy |
| `tripx`, `tripy` | Tile where an enemy crossed one of your tripwires last tick, or -1 |
| `clone` | 1 if this robot is a decoy clone, 0 if it is a player |
| `isshielded` | 1 while this robot's shield is up, 0 otherwise |

Constants: `EMPTY WALL BATTERY ENEMY MINE TURRET DECOY CHARGER TRIPWIRE SMOKE PORTAL SHOCKWAVE SNARE
BOMB HARVESTER SHIELD NORTH EAST SOUTH WEST` (`HARVESTOR` is the same as `HARVESTER`). `TRIPWIRE`=8,
`PORTAL`=10, `SHOCKWAVE`=11 and `SHIELD`=15 are build types only; scans never return them. The building
constants, `tripx`/`tripy`, `clone` and `isshielded` are newer than the language, so a script that used
any of those names as a variable no longer compiles (`'mine' is read-only`).

### 5.6 Limits

| Limit | Value | Error |
|---|---|---|
| Variables per script | 32 | `too many variables (max 32)` |
| Compiled instructions per script | 2000 | `program too large` |
| Expression nesting | 40 levels | `expression nested too deeply` |
| `mem[]` slots | 64 | (index wraps, no error) |
| Number literal | 1,000,000,000 | `number too large` |
| Instructions per tick | 300 (`budget`) | a strike, not a compile error |
| Evolution script size | 300 statements, depth 8 | `max_statements`, `max_depth` |

### 5.7 Reserved words

`if then else elif end while break and or not move turn scan attack defend refuel build wait left right
back ahead forward at mem rand abs min max dist` cannot be used as variable names. (`build` is new: a
script that used `build` as a variable no longer compiles.) Sense names and constants
cannot be assigned either.

### 5.8 Compile errors (exact messages)

`gridbots check file.gb` prints `file.gb:LINE: error: MESSAGE` (the line is 1-based) and exits with
status 1. On success it prints `file.gb: ok (N instructions, M variables)`.

| Script | Message |
|---|---|
| `break` outside a loop | `'break' outside of a loop` |
| `x = 5` | `'x' is read-only` |
| `wall = 5` | `'wall' is read-only` |
| `jump` | `unknown command 'jump'` |
| `turn` with nothing after | `'turn' needs a direction (left, right, back, or a value like NORTH)` |
| `v = 5 @ 3` | `unexpected character '@'` |
| `v = 1000000001` | `number too large` |
| `if x == 1` with no `end` | `expected 'end' but found end of file` |
| stray `end` | `unexpected 'end'` |
| `move move` | `unexpected 'move' after command` |
| `scan at 3` | `expected ',' but found end of line` |
| `v = dist(1)` | `expected ',' but found ')'` |
| `left = 1` | `unexpected 'left'` |
| one-line `elif` | `put the commands for 'elif' on the following lines` |
| `build` with nothing after | `'build' needs a type, for example: build wall` |
| `build = 5` | `expected a value but found '='` |

### 5.9 Example

    # Fight what is ahead, grab batteries, bounce off walls
    scan ahead 1
    if seen == ENEMY then
      attack
    elif seen == BATTERY then
      move
      refuel
    elif seen == WALL then
      turn right
    else
      if rand(12) == 0 then turn left
      move
    end

---

## 6. Command line reference

Run `gridbots` with no arguments to print the usage text.

| Command | Purpose |
|---|---|
| `gridbots run b1.gb [b2..b4] [options]` | One battle with 1 to 4 bots, prints the result table |
| `gridbots match b1.gb ... [options]` | Many battles, prints totals per bot |
| `gridbots check script.gb` | Compile only |
| `gridbots fmt script.gb` | Print the script in standard form |
| `gridbots mutate script.gb --tier micro\|local\|macro [--seed N]` | Show one mutation |
| `gridbots map [--seed N] [--set wall_density=N]` | Print the maze a battle with this seed gets |
| `gridbots evolve start.gb [up to 3 more] --out DIR [options]` | Start an evolution run |
| `gridbots evolve --resume DIR [options]` | Continue a run |

Options:

| Option | Meaning |
|---|---|
| `--seed N` or `--seed random` | Random seed (default 1). `random` picks one and prints it |
| `--watch [MS]` | `run` only: animate in the terminal, MS per tick (default 40) |
| `--replay FILE` | `run` only: write a JSON replay |
| `--rounds N` | Battles per `match` (default 100) or per generation (default 200) |
| `--generations N` | `evolve`: generations this session (default 100, 0 = until Ctrl+C) |
| `--threads N` | `evolve`/`match`: worker threads (default: half the hardware threads) |
| `--out DIR` | `evolve`: run folder (default `runs/run_<seed>`) |
| `--resume DIR` | `evolve`: continue the run in DIR |
| `--tier T` | `mutate`: micro, local or macro |
| `--config FILE` | Load `key = value` settings |
| `--set KEY=VALUE` | Change one setting (repeatable) |
| `--map open\|maze` | Same as `--set map=...` |
| `--damage N`, `--scan-range N`, `--budget N`, `--batteries N` | Rule shortcuts |

Exit status: 0 on success, 1 on an error (unreadable file, compile error, bad option or setting).
Unknown options print `unknown option --x`. A bad setting prints `--set key=value: bad value 'v' for key`
or `unknown setting 'key'`.

When resuming, the run's own `settings.cfg` wins. Only `--threads` can change.

During `evolve`, a status line prints for every takeover, benchmark, holdout score, prune, failed
confirmation, and every 10th generation. A second line prints after each history check.

---

## 7. Windows GUI reference

Four tabs. The arena is always visible on the left.

### Battle tab

| Control | Function |
|---|---|
| Four bot cards, each with `Load .gb` | Load a script into slot 1 to 4. A compile error shows a "Script Compile Error" dialog with the line |
| `Play` / `Pause`, `Step`, `Reset` | Run, advance one tick, restart the battle |
| `Save Replay` | Write the current battle as a replay `.json` |
| Seed box and `Random` | Battle seed |
| `Map` | Toggle open arena and maze |
| Speed buttons | Slow, Normal, Fast, 5x, 25x |

When a battle ends, each card shows its place and points (using the Scoring tab weights). During a
battle a card adds `[def]` while its robot defends, `[shd N t]` while it has a shield (N ticks left) and
`[snared N t]` while it is rooted. Hovering over a tile lists what is on it, including snares, bombs
(with ticks left on the fuse) and harvesters (with the energy they still hold), which robots cannot see
but the viewer can.

### Evolve tab

| Control | Function |
|---|---|
| `New run` | Start a run. Uses the map setting in effect. Runs are created in `runs\` next to the exe. If a starting script has more statements than `max_statements` or deeper nesting than `max_depth`, it asks whether to raise them for this run (to the script's size plus 50, and its depth), because a mutant over the limits is rejected and such a run would barely change |
| `Resume run...` | Pick a run's `state.txt` |
| `Start from...` | Where the new run starts: battle slot 1, all four battle bots, a `.gb` file, or the sample `protective.gb` (found in a `bots` folder next to the exe or in the repo; greyed out when it cannot be found) |
| Seed box, `Random`, Threads box | Master seed and worker threads |
| `Auto-run` / `Stop` | Evolve until stopped. Every generation is saved, so closing the window loses nothing |
| `Step 1 gen` | Run a single generation |
| `Watch gen` | Copy the latest generation's first battle to the Battle tab, exactly as scored |
| `Champ > Battle` | Put the champion in battle slot 1 |

The panel shows: the champion and its statement count; takeovers per mutation tier (micro, local,
macro); rejected takeovers (failed confirmation); prune count; identical-children count; the latest
benchmark and outsider score; a benchmark chart; and a recent events list. Events include takeovers,
failed confirmations, prunes, benchmarks, holdout scores, history-check summaries, and a warning when
outsider or holdout bots could not be loaded. The tab title
says when a run uses mazes.

### Code tab

Read-only view of the champion's script with syntax colors and line numbers. Lines new since the
previous champion are highlighted, and the header shows the mutation edits and a +added/-removed line
count. Follows the latest champion live during Auto-run.

| Control | Function |
|---|---|
| `< Older`, `Newer >`, `Latest` | Step through every champion of the run (a resumed run loads them from `champions/`) |
| `Save .gb` | Save the shown script (default name `champion_<id>.gb`) |

### Scoring tab

Fields: placement points (1st to 4th), per kill, per damage point, per refuel, refuel cap, per tick
alive, per strike, strike cap; rounds per generation, confidence, margin, bench every, bench rounds,
replay every; outsider bot(s), outsider rounds, outsider weight; confirm rounds, confirm confidence;
prune every, prune rounds; attack damage, attack range, scan range, script budget, batteries, start
energy; map, wall density, map seed, build cost; and on the Arena & Builds sub-tab the building limits,
including `Portals / match`, `Portal range`, `Shockwaves`, `Shock range`, `Max snares`, `Snare ticks`,
`Max bombs`, `Bomb fuse`, `Bomb range`, `Harvesters`, `Harvest rate` and `Shield ticks`. The `Builds`
menu has a check for each of the 13 types.

Buttons: `Apply`, `Defaults`, `Load .cfg`, `Save .cfg`. Applied values are used by battles and new
runs. A loaded run keeps its own settings unless you apply them to it while it is stopped (a prompt
asks); that change is logged in `settings_history.txt` in the run folder.

`Browse...` beside `Outsider bot(s)` picks a `.gb` file and puts its full path in the field; hold Ctrl
while clicking to add it to the list instead (up to 3). Apply refuses an outsider or holdout bot that
cannot be found or does not compile, and names it. Settings without a field keep the values of the
last applied settings, or of the file `Load .cfg` read, or the defaults after `Defaults`. Starting or
resuming a run whose outsider or holdout bots cannot be loaded asks before running without them.

The applied values are saved in `gridbots_gui.cfg` next to the exe and loaded when the GUI starts, so
they survive a restart. Values typed on the Scoring tab count only after `Apply`. If you start a
`New run` with unapplied changes, the GUI asks whether to apply them (Yes), use the last applied
settings (No), or cancel. An invalid value asks whether to start with the last applied settings.

Not on the Scoring tab: `build_types` (the GUI always uses `auto`, so the Builds menu decides).
Edit settings without a field in the run's `settings.cfg` while the run is stopped, then resume (see section 12, area G),
or put them in a .cfg and use `Load .cfg` then `Apply`.

Runs made in the GUI have the same format as the command line's, so either can resume the other's runs.

---

## 8. Maps

The map is a toggle: `map = open` (default) or `map = maze`.

    gridbots run <bots> --map maze --seed 11 --watch
    gridbots match <bots> --map maze --rounds 300
    gridbots evolve bots/hunter.gb --out runs/maze --map maze
    gridbots map --seed 11            # print the maze a battle with seed 11 gets

| Setting | Default | Meaning |
|---|---|---|
| `map` | open | `open` or `maze` (`0` and `1` also accepted) |
| `wall_density` | 25 | Target percent of wall tiles, 0 to 35 (maps fill up at about 30) |
| `map_seed` | 0 | 0 = a new maze every battle (from the battle seed). Any other number = that one maze in every battle |

How mazes are built: Pac-Man style pieces (bars, L and T shapes, blocks, posts) are placed in one
quarter of the arena and mirrored into the other three, so no corner is favored. Pieces never touch, so
corridors are at least one tile wide; the outer ring is always open; any unreachable pocket is filled
in, so every open tile is reachable. The same seed always gives the same maze.

Walls in play:

- Moving into a wall fails, like moving off the edge (`ok` is 0, the tick is spent).
- Walls block sight. `scan ahead N` and `scan at X, Y` report `WALL` if a wall is in the way, including
  a diagonal line squeezing between two walls that touch at a corner.
- Attacks do not pass through walls (matters only if `attack_range` is above 1).
- Robots and batteries never start inside a wall.
- The arena edge always reads as `WALL`, on both map types.

Open arenas are untouched by mazes: an open battle with a given seed plays out exactly as it did before
mazes existed (the maze uses its own seed stream).

---

## 9. Evolution

    gridbots evolve bots/hunter.gb --out runs/first --generations 2000
    gridbots evolve --resume runs/first --generations 0          # 0 = run until Ctrl+C
    gridbots evolve a.gb b.gb c.gb d.gb --out runs/mix            # 2-4 scripts all fight in generation 0
    gridbots mutate bots/hunter.gb --tier macro --seed 5          # see what one mutation does

This section explains the whole process: what a generation does, how fitness is measured, how
mutants are made, what each safeguard protects against, how to read a run, and what went wrong
in real runs. Subsections 9.13 and 9.14 are the reproducibility and crash-safety guarantees.

Contents of this section: [9.1 The idea](#91-the-idea-in-one-page),
[9.2 A generation](#92-anatomy-of-a-generation),
[9.3 Scoring and fitness](#93-scoring-per-battle-and-fitness),
[9.4 Mutation](#94-mutation-how-children-are-made),
[9.5 Selection](#95-selection-and-confirmation),
[9.6 Safeguards](#96-safeguards-in-depth),
[9.7 Measurements](#97-measurements-that-never-change-selection),
[9.8 Builders](#98-evolving-builders),
[9.9 Starting and changing a run](#99-starting-and-changing-a-run),
[9.10 Reading a run](#910-reading-a-run),
[9.11 Choosing settings](#911-choosing-settings),
[9.12 Lessons from real runs](#912-lessons-from-real-runs),
[9.13 Reproducibility](#913-reproducibility),
[9.14 Stopping and crash safety](#914-stopping-and-crash-safety).

### 9.1 The idea in one page

Evolution here is a hill climber with a safety net, not a population-based genetic algorithm. There
is always exactly one champion script. Each generation it is copied three times, each copy is
mutated a different amount, and the champion and its three children all fight in the same battles.
A child replaces the champion only if it is clearly better, and then only if it is clearly better
again on fresh battles it was not selected on. Everything else (outsiders, past champions, pruning,
the held-out score, the archive, the history check) exists to stop that simple loop from fooling
itself.

| Term | Meaning |
|---|---|
| Genome | A script plus its id, parent id, birth generation, mutation tier and a text list of the edits that made it |
| Champion or elite | The script every child of the current generation is mutated from. It sits in slot 0 |
| Child | A mutated copy of the champion (slots 1 to 3: micro, local, macro) |
| Family round | One battle with the champion and its three children. Both sides of every comparison face the same map and batteries |
| Gauntlet round | Four battles that share one seed. In each, one contestant plays alone against three outside bots (the outsiders) |
| Outsider | A fixed bot or an archived past champion used as an opponent. Sample bots, a `.gb` file, or a name found in a `bots` folder (see `outsider` in section 10) |
| Lead | A contestant's average points minus the champion's points in the same battles, blended over family and gauntlet rounds |
| Takeover | A child becomes the new champion |
| Held-out bots | A second set of bots (`holdout`) that selection never sees. They only measure |

How the pieces fit:

    champion
       |
       |  mutate three times: micro, local, macro
       |  a child that plays exactly like the champion is re-mutated, or barred
       v
    champion + 3 children
       |
       |  `rounds` family battles + `outsider_rounds` gauntlet rounds, same seeds for everyone
       v
    paired leads over the champion, blended by `outsider_weight`
       |
       |  lead > margin and lead > confidence x standard error?   no: champion stays
       v
    re-test on `confirm_rounds` fresh battles                   fails: next child, or champion stays
       |
       v
    new champion
       |
       |  every N generations: prune dead code, benchmark, held-out score (best.gb),
       |  history check, archive snapshot
       v
    next generation

### 9.2 Anatomy of a generation

In the exact order the program does them:

1. **Breed.** Slot 0 is the champion. Slots 1, 2 and 3 get a micro, a local and a macro mutant
   (section 9.4). Each mutant must compile, stay within `max_statements` and `max_depth`, and print
   differently from its parent. The identical-behavior filter (9.6) may re-mutate a child that plays
   exactly like the champion.
2. **Family rounds.** `rounds` battles (default 200). Every battle has the four contestants. The
   slot order is shuffled every round, so no script always starts in the same corner. Each robot
   earns points by the scoring weights (9.3).
3. **Gauntlet rounds.** `outsider_rounds` rounds (default 50). In each round, each of the four
   contestants plays one battle alone against three outside bots. The four battles of a round use
   the same seed, so they share one map, one battery layout and one set of spawn points. The
   opponents are the `outsider` bots, except that the first `outsider_past` seats (default 1) are
   given to archived past champions drawn at random (9.6).
4. **Leads.** For each child, the paired difference to the champion is computed in every round, then
   averaged and blended (9.3).
5. **Qualify.** A child qualifies if it is not barred as a copy, its lead is above `margin` and its
   lead is above `confidence` standard errors. Qualified children are ranked by lead, and the
   shorter script wins a tie.
6. **Confirm.** Qualified children are re-tested one at a time, best first, on fresh seeds
   (9.5). The first one that leads again becomes the champion. If none does, the champion stays.
7. **Periodic jobs**, each only on generations divisible by its setting, in this order: prune (only if
   the champion changed since the last prune), benchmark, held-out score and `best.gb`, history
   check, archive snapshot.
8. **Write files.** `log.csv`, `lineage.csv`, `checks.csv`, `history.csv`, the champion files, and
   `state.txt` last (9.14).

Cost of a generation with default settings: 200 family battles, 200 gauntlet battles (50 rounds of
4), about 20 battles for the identical-behavior filter, and about 300 more when a child qualifies
(200 confirmation battles and 100 gauntlet battles). Bench, held-out and prune add 100 battles or
more every 25 generations. Every battle is independent, so the work spreads over all threads.

A real generation, as the command line prints it:

    gen 0  champ #2  micro  5.20 pts/round  wins 36%  15 stmts  (+0.49, 2.9 SE)  outsider 5.63
        confirmed (+0.23, 1.3 SE)  bench 9.41  holdout 8.38 (new best)

The micro child (#2) won. Its points per round in the family battles were 5.20. Its lead over the old
champion was 0.49 points per round, 2.9 standard errors, which cleared the selection gate. On fresh
battles the lead was only 0.23 (1.3 SE). It still passed the 1 SE confirmation gate, but note how the
lead shrank. That shrinkage is the winner's curse described in 9.5. `outsider 5.63` is the winner's
average in the gauntlet. `bench` and `holdout` are the separate measurements of 9.7.

### 9.3 Scoring per battle and fitness

Points for one robot in one battle (all adjustable):

| Setting | Default | Meaning |
|---|---|---|
| `w_place` | 5,3,1,0 | 1st to 4th, split evenly between tied robots |
| `w_kill` | 2 | per kill |
| `w_damage` | 0.01 | per damage point (1.0 per 100-damage hit) |
| `w_refuel`, `refuel_cap` | 0.5, 4 | per refuel, capped |
| `w_survival` | 0.001 | per tick survived |
| `w_strike`, `strike_cap` | -0.05, 50 | per monitor strike, capped |

From points to fitness. Let `d` be a child's points minus the champion's points in the same battle.
Because they fought the same battle, most of the luck (spawn points, battery positions, who got
attacked first) is shared and cancels. That is why selection uses these paired differences instead of
comparing two separate averages. With `n_f` family rounds and `n_g` gauntlet rounds, and `w` for
`outsider_weight` (default 0.5):

    lead = (1 - w) x mean(d over family rounds) + w x mean(d over gauntlet rounds)
    SE   = sqrt( (1 - w)^2 x var_f / n_f  +  w^2 x var_g / n_g )

`var_f` and `var_g` are the sample variances of `d` in each kind of round. The family part rewards
beating the champion's own relatives, which is what produces fine improvements. The gauntlet part
rewards being good against opponents that are not relatives, which is what keeps the lineage from
inventing a private way to win that only works against itself. If the gauntlet is off (see below),
`w` is 0 and fitness is the family part alone.

The gauntlet is off when `outsider_rounds` is 0, when `outsider_weight` is 0, or when an outsider bot
cannot be loaded. In the last case the command line prints
`note: outsider '...' is not a sample bot or a readable file; outsider rounds are off`, and the GUI asks
before starting. Turning the gauntlet off also turns off the past-champion seats, because they are
gauntlet seats.

Scores depend on who is in the battle. A champion's points per round against its own near-copies are
far below its points against the outsiders or the benchmark bots. Compare scores only within the same
kind of battle.

### 9.4 Mutation: how children are made

Each child gets a number of random edits that depends on its tier:

| Child | Tier | Edits |
|---|---|---|
| 1 | micro | exactly 1 |
| 2 | local | 1 or 2 |
| 3 | macro | 3 to 5 |

Each edit is drawn from a weighted list. A higher weight means more often:

| Tier | Edit (weight) |
|---|---|
| micro | change a number (5), change a comparison such as `>=` to `==` (2), change an arithmetic operator (1), change a constant such as `WALL` or `ENEMY` (2), change a turn direction (2) |
| local | insert an action (4), delete a statement (3), wrap a statement in an `if` (3), replace an action (3), swap two neighbors (2), add or change a variable assignment (1), change a number (1) |
| macro | insert a new `if` block (3), duplicate a block (2), reorder `if`/`elif` branches or flip an `if`/`else` (2), insert an action (2), delete a statement (2), wrap a statement in an `if` (2), wrap statements in a `while` loop (1.5), add a `scan at` plus a check on what it saw (1.5), unwrap a block (1.5), delete a whole block (1), replace an action (1), change a number (1) |

Inserted actions are drawn from move (4), turn (five variants, 7 in all), scan ahead (3), attack (3),
refuel (1.5), defend (1), scan at (1), wait (0.3), and build (2, only when building is on). New
conditions are drawn from: `seen` compared with a cell type (weight 5 in all, `==` four times as
likely as `!=`), `energy` below or above a multiple of 50, `attacked`, `ok` and `not ok`,
`rand(k) == 0`, `dir` or `seen_dir` compared with a direction, `x` or `y` compared with a number,
`alive` below 3 or 4, `tick % k == 0`, and a comparison of an existing variable with a number.

How a mutation is accepted. The engine tries up to 12 times per requested edit, then checks the
whole script. A child is rejected and retried (up to 40 attempts) if it has no statements, exceeds
`max_statements` or `max_depth`, does not compile (for example a `break` that ended up outside its
loop), or prints exactly the same as its parent. If a tier cannot produce a valid child at all
(for example there are no numbers to micro-edit), it falls back to a neighbor: micro tries micro, then
local, then macro; local tries local, macro, micro; macro tries macro, local, micro. If every tier fails
the child is an unchanged clone labelled `clone (no valid mutation found)`. A clone's lead is
exactly 0, so it can never take over.

A starting script larger than the limits is accepted, but almost every mutant of it is rejected, so the
run stalls or survives only on edits that delete large blocks. `gridbots evolve` prints a note naming
the value to use, and the GUI's New run offers to raise the limits for that run.

What mutation cannot do: it never invents new senses, new kinds of statement or new operators. It
rearranges, inserts and tweaks what the language already has. Scripts can grow up to `max_statements`
(default 300) and `max_depth` (default 8).

Every mutation is written in plain words in the `edits` column of `lineage.csv` and in the comment
header of every champion file, for example `wrap 'attack' in if seen == ENEMY; number 8 -> 10`. To
see one without running anything: `gridbots mutate bots/hunter.gb --tier macro --seed 5`.

### 9.5 Selection and confirmation

A child must pass two gates.

**Gate 1, selection.** On the generation's own battles: lead above `margin` (default 0) and above
`confidence` standard errors (default 2). With three children, even if none is truly better, there is
roughly a 1 in 15 chance per generation that one clears 2 SE by luck (a one-sided 2 SE test passes about
1 time in 44, and there are 3 tries).

**Gate 2, confirmation.** The best qualified child plays `confirm_rounds` fresh family battles (default
200) and a proportional number of fresh gauntlet rounds (`outsider_rounds` x `confirm_rounds` /
`rounds`, so 50 by default, at least 1). Only the champion and the qualified children play the
gauntlet part. It must lead again, above `margin` and above `confirm_confidence` standard errors
(default 1). If it fails, the next qualified child is tried. If none passes, the champion stays and
the generation is logged as a failed confirmation. `confirm_rounds = 0` skips this gate and the best
qualified child simply wins.

Why a second gate. The first gate selects the best-looking of several noisy measurements, so the winner
looks better than it is (the winner's curse). Fresh battles do not have that flattery, so the lead on
them is an honest estimate. In the example in 9.2 the selection lead of 0.49 became 0.23. A child that
is truly no better passes a one-sided 1 SE test about 1 time in 6, so the two gates together let such
a child through roughly 1 generation in 90. With `confirm_confidence = 2` that falls to roughly 1 in
650. These are rough, back-of-envelope figures that assume the leads are close to normally distributed.

What the numbers looked like in practice. A 20,719-generation run (no gauntlet, see 9.12) had a
qualifying child in 945 generations (4.6 percent) and 419 of them survived confirmation (44 percent). An
18,153-generation run with the gauntlet on had 186 generations with a qualifying child and 38
takeovers (0.2 percent of generations). The runs started from different scripts, so they are not a clean
comparison, but they show the usual pattern: with a real gauntlet, takeovers get much rarer. Starting
from an already strong script makes them rarer still. In a 60-generation test run started from the
strongest script of one earlier run (`best.gb`), three generations had a qualifying child, none
survived confirmation, and the champion never changed.

### 9.6 Safeguards in depth

**Outsider gauntlet.** The gauntlet answers the question "is this child better, or just better against
its own family?" Each contestant plays alone against three fixed opponents on the same seeds, so the
number is a clean measure of strength against bots that are not its relatives. Weight it with
`outsider_weight`. The risk is the other way round: a champion can become a specialist against
whatever the outsiders are. Give it more than one kind of opponent (`outsider = hunter, rational` fills the
seats with two kinds), and keep the held-out bots different from the outsiders (9.7). A gauntlet with
one opponent type has produced champions that are excellent against that type and worse against
everything else (9.12).

**Past champions in the gauntlet** (`outsider_past`, default 1). The first `outsider_past` of the three
seats are filled, in every gauntlet round, with an archived champion drawn at random (never the current
champion). A child that forgets how to beat older versions of itself loses fitness. The archive
receives the champion at the end of generation 0, but while that script is still the champion the pool
is empty (the current champion is excluded), so these seats stay with the outsiders until the first
takeover.

**Identical-behavior filter** (`neutral_rounds`, `neutral_retries`). Many mutations change the text of a
script without changing what it does (an `if` that can never be true, an unused variable). Such a
child would tie with the champion and, by luck alone, sometimes "win". Each generation, the program
records a fingerprint of the champion on `neutral_rounds` test battles (default 20). The fingerprint
covers every tick of every robot: position, facing, energy and chosen action. Half of the test
battles are against three copies of the champion and half against the outsiders. A child whose
fingerprint matches in every battle is re-mutated, up to `neutral_retries` more tries (default 3). If
it is still a copy it fights anyway but cannot take over, and its lineage entry ends with
`(behaves like the parent)`. A child that differs shows it in the first battle that differs, so
the check is cheap. `neutral_rounds = 0` turns it off. It is also skipped in generation 0 when all four
starting scripts are given.

**Prune** (`prune_every`, `prune_rounds`). Selection only adds, so scripts accumulate statements that
do nothing. Every `prune_every` generations (default 25), if the champion has changed since the last
prune, the program tries every single-step simplification (delete a statement, unwrap a block, drop an
`else`, drop one branch of an `if`), largest first. A simplification is kept only if the script plays
out identically in all `prune_rounds` test battles, according to the same fingerprint as above. It
repeats until nothing more can be removed (at most 600 tests). Because behavior is unchanged by
construction, fitness is too. The pruned script gets a new id with tier `prune`.
One limit: a dead statement that still draws a random number (an unused `v = rand(8)`) is not removed,
because removing it would shift every later random value.

### 9.7 Measurements that never change selection

These are the instruments. None of them can make a child win or lose. They tell you whether the run
is working.

| Measurement | How it works | What to read from it |
|---|---|---|
| Benchmark (`bench_every`, `bench_rounds`) | The champion plays the built-in hunter, scavenger and camper on fixed seeds | A steady absolute scale. It always uses the built-in sample bots, whatever `outsider` says |
| Held-out score (`holdout_every`, `holdout_rounds`) | The champion plays the `holdout` bots (default scavenger, wanderer, camper) on fixed seeds that selection never uses | The real test. Training score rising while this stays flat or falls means the champion is fitting its opponents |
| `best.gb` | Saved whenever a held-out score beats every earlier one | The best script the run has seen, as judged by bots selection did not train on. It never takes part in selection, so the current champion can be worse |
| Archive (`archive_every`, `archive_size`) | A champion snapshot every `archive_every` generations (default 1000), thinned to `archive_size` (default 12): the entry whose neighbors are closest in time is dropped, so the oldest, the newest and a spread between stay | Past versions to compare with and to use as gauntlet opponents |
| History check (`history_every`, `history_rounds`) | For each archived champion, the current champion plays `history_rounds` battles against three copies of the old one. The old champion's own score in the same seat and seed is subtracted | A negative lead means the old champion is better on its home turf, a sign of going in circles. "Clearly behind" is a lead below minus two standard errors |

Because the benchmark and held-out battles use the same fixed seeds every time, a change in their
scores between two measurements comes from the champion changing, not from different luck.

Reading them together:

| What you see | Likely meaning |
|---|---|
| Benchmark and held-out both rising | Real progress |
| Gauntlet and family scores rising, held-out flat or falling | Fitting the outsiders or the family. Add opponent variety, raise `outsider_weight` |
| Held-out well below its earlier peak, history check shows several losses | The run has drifted. Restart from `best.gb` |
| Held-out below its peak but history check is quiet | The whole recent lineage drifted together, so the check has nothing better to compare with. Judge by `best.gb`, not by the check |
| `slot0_out_ppr` is empty in `log.csv` | The gauntlet never ran. Check the outsider names (9.10) |

### 9.8 Evolving builders

Building is off while `build_cost` is 0. With `build_cost` above 0, mutation can write the `build`
action and conditions that react to what building creates. Section 4.1 has the rules of each type.
This is what changes in mutation:

- **Which types.** `build_types` lists the types mutation may write. The default `auto` means every
  type in `build_allowed`, which is what the GUI's Builds chips set. A list such as
  `build_types = wall, mine, turret` restricts it further. Mutation only ever writes types that are in
  both settings. If none are left it writes no `build` at all. The order of the list does not matter.
- **How often.** `build` is one of the insertable actions with weight 2 (compare move 4, scan ahead 3,
  attack 3). With only wall, mine and turret available the type is chosen uniformly. Once any other
  type is available, mine and turret are twice as likely as each other type.
- **Switching.** A micro edit that changes a constant can also switch an existing `build` statement to
  another available type. Edits to ordinary constants (`ENEMY`, `north` and so on) never produce a build
  type.
- **Conditions.** With building on, `seen` can be compared with `MINE` and `TURRET`, and with `CHARGER`,
  `SMOKE`, `SNARE`, `BOMB` and `HARVESTER` when those types are available. With `tripwire` available it
  can write `tripx > -1` (an enemy crossed a tripwire). With `decoy` available it can write `clone` and
  `not clone`, and with `shield` available `isshielded` and `not isshielded`.
  Scripts that handle the clone case need `if clone then ...` at the top, as `bots/builder.gb` does.
- **A type that is not available can never come back.** If a run removes the code that builds decoys
  and `decoy` is not in `build_types`, no mutation can write it again. That is the reason `auto` is the
  default. A hand-written script can still build any type that `build_allowed` permits.

What to expect. Evolution adopts building slowly. A random `build wall` costs energy and usually
helps nothing, so early mutants that build tend to lose. Mines and turrets are the types that
evolution has kept. Decoys, chargers, tripwires and smoke were inserted dozens of times in test runs
and then dropped, because a bare `build decoy` is a net loss: the payoff comes from the guarded logic
around it, which a single edit rarely produces. Starting a run from `bots/builder.gb`, which already
has that logic, is the way to evolve builders.

The newer types are an exception. In a 16,000-generation maze run that started from a 12-statement
hunter, with `protective.gb` as the outsider and every type allowed, evolution kept `build harvester` and
`build mine` (both every 17 ticks, the first on tick 4), `build portal` once a robot had died, and
`build shield` right before attacking an enemy it saw ahead. Held-out score rose from 6.6 to 12.7.
Removing the harvester from the final bot cost it about 5 points a battle, the portal about 1 to 2, the
mine 0.3 to 1.5 and the shield up to 0.5. A harvester is the single most valuable build: 500 energy for
`build_cost`, with no risk once it stands.

The benchmark, held-out and `outsider` sample bots never build. With building on, their scores
measure how a champion does against non-builders, and benchmark numbers are not comparable with runs
made with building off. A builder can be added as an outsider (`outsider = builder`), or to the
held-out set, to measure against builders.

**Portals in testing.** Maze, `build_cost` 20, `portal_max` 4, 2000 to 3000 battles per row.
"Coverage" is the number of different tiles a robot visits in a battle. The first table is landing
anywhere (`portal_range = 0`), the second is landing near an enemy.

| Test | Result |
|---|---|
| How much do sample bots circle? | A hunter visits about 116 to 148 different tiles in a maze battle of 500 to 800 ticks, so it does go round the same corridors |
| Hunter that jumps after 150 quiet ticks, against 3 hunters | Uses 1.1 to 1.3 portals per battle. Points unchanged (5.17 to 5.18) at every `portal_max` from 1 to 16 |
| Same after 60 quiet ticks | Uses 1.8 (limit 2) to 3.6 (limit 8+) portals. Points fall from 5.17 to 4.99 to 5.02 |
| Four hunters that all jump after 60 quiet ticks | Kills per battle 0.92 without portals, 0.87 with a limit of 2, 0.83 with 4 or more. Damage dealt falls too |
| Hunter that jumps when it moved fewer than 5 tiles in 40 ticks | Jumps 0.7 times per battle. Coverage rises from 148 to 153 tiles. Points and kills within noise |
| Evolution from `hunter.gb`, `build_allowed = portal`, 600 generations | `build portal` was inserted 72 times in mutants and never kept |

Landing near an enemy (`portal_range` 1 to 8). "Contact" is the share of battles with at least one hit.

| Four hunters that jump after 60 quiet ticks | Contact | Kills per battle | Damage per battle | Points per robot |
|---|---|---|---|---|
| Range 0 (anywhere) | 69% | 0.83 | 436 | about 5.1 |
| Range 2 | 97% | 1.87 | 950 | about 6.3 |
| Range 3 | 97% | 1.74 | 870 | about 6.1 |
| Range 5 | 94% | 1.57 | 789 | about 5.9 |
| Range 8 | 90% | 1.40 | 696 | about 5.6 |

The same pattern held for bots that jump after 150 quiet ticks (kills 0.88 to 1.41 at range 3) and for
bots that jump when stuck (0.90 to 1.25). The rows above were measured before robots turned to face their target on landing.

Facing the target changed who benefits. Before it, a hunter that jumps after 60 quiet ticks, among three
plain hunters, scored 5.31 at range 2 while the hunters it landed beside gained more (about 0.4 each),
because it arrived facing a random way. With facing:

| One jumping hunter (after 60 quiet ticks) among 3 hunters | Jumper | Plain hunters |
|---|---|---|
| Range 2, no facing | 5.31 | about 5.6 |
| Range 2, facing | 5.94 | about 5.7 |
| Range 3, facing | 5.68 | about 5.6 |
| Range 5, facing | 5.47 | about 5.5 |

Four jumping hunters with facing: kills per battle 2.10 at range 2 (1.87 without facing) and 1.97 at range 3.

Evolution from `hunter.gb` in the maze, `build_allowed = portal`, 1500 generations, same seed:

| Setting | Portals in the final champion | Held-out score, start to end |
|---|---|---|
| Range 0, no facing (600 generations) | none (inserted 72 times, never kept) | 6.64 to 8.99 |
| Range 3, facing | none | 6.64 to 8.98 |
| Range 2, facing | 2: it jumps whenever it walks into a wall, and in one branch after being attacked | 6.64 to 12.99 |

What this shows. A jump to a random tile does not bring robots together: a random spot in a 40 by 40
maze is usually far from everyone, and the 20 energy shortens the robot's life. A jump near an enemy
does, strongly. With facing, range 2 is the setting where jumping pays off for the jumper itself, and
the only one where evolution kept it, which is why it is the default. These are single runs and one
seed per setting, so treat the evolution result as a strong hint, not a measurement. The held-out bots
never build, so the 12.99 measures a portal user against non-builders. The limit rarely binds: a robot seldom uses more than 2 or 3 before its
energy runs out, so 4 is a reasonable default, and limits of 4 and 16 gave the same results.

Old runs stay reproducible. With `build_cost = 0`, mutation draws exactly the same random numbers as
before building existed, and the settings fingerprint in `state.txt` leaves the building keys out.

### 9.9 Starting and changing a run

**Starting scripts.** With one script, three mutated children are made from it. With 2 to 4 scripts,
the first is the champion and the others take child slots as `ancestor#id` and compete in generation 0
under the normal rules. Any remaining child slots are mutated, in the order micro, local, macro. So
with two scripts the children are the second script, a micro and a local mutant, and no macro child.
In the GUI, `Start from...` chooses between battle slot 1, all four battle slots and a `.gb` file.

**Resuming.** `gridbots evolve --resume DIR` continues exactly where the run stopped (9.13). If
`settings.cfg` was edited between sessions, an entry `settings.cfg was changed between sessions` is
added to `settings_history.txt`.

**Changing settings mid-run.** Stop the run, edit `settings.cfg` or press Apply on the GUI's Scoring
tab and agree to apply it to the loaded run. From that generation on the new values are used and the
change is recorded in `settings_history.txt`. Changing `holdout` or `holdout_rounds` makes `best.gb`
misleading, because new scores are compared with an old best measured against different bots. The
safest changes are the ones that only affect speed or measurement (`threads`, `replay_every`,
`bench_every`).

**Opponent lists.** `outsider` and `holdout` take 1 to 3 entries separated by commas. An entry is a
sample name (hunter, scavenger, camper, wanderer), a `.gb` path, or a bot name such as `builder` that
is found as `builder.gb` in a `bots` folder (exact search folders in section 10). One entry fills all
three seats. Two entries fill them as first, second, first. An entry that cannot be
found or does not compile turns that check off with a note (command line), a warning (GUI) or a
refused Apply (GUI Scoring tab).

### 9.10 Reading a run

Where to look:

| File | Use it for |
|---|---|
| Command line status line, or the GUI Evolve tab | Progress as it happens (9.2 shows how to read the line) |
| `log.csv` | One row per generation. Takeovers (`changed`), the winner's slot, each contestant's family points per round, and gauntlet points in `slotN_out_ppr` |
| `checks.csv` | Held-out score and history summary |
| `lineage.csv` | Every genome and the edits that made it. The history of the champion is the chain of parents |
| `champions/` | Every champion and every pruned champion, with its edits in the header |
| `best.gb` | Your best result so far, by held-out score |
| `settings_history.txt` | Which settings were in force from which generation |

Quick checks:

1. **Did the gauntlet run?** `slot0_out_ppr` in `log.csv` must have numbers. If it is empty on every
   row, the outsiders were off for the whole run.
2. **Is it progressing?** In `checks.csv`, average `holdout_ppr` over blocks of 2000 generations. It
   should go up, or at least not down. A run that peaks early and then declines has overfit.
3. **How often does it change?** The count of `changed = 1` rows against rows with a qualifying child
   (`confirm_slot` not -1). Many qualifying children that fail confirmation is normal and healthy.
4. **Is the champion what you think?** Compare it with `best.gb` and older champions on a panel of bots
   it did not train against, using the run's own rules:

       gridbots match runs/first/champion.gb bots/scavenger.gb bots/wanderer.gb bots/camper.gb --config runs/first/settings.cfg --rounds 400 --seed 777
       gridbots match runs/first/best.gb runs/first/champion.gb runs/first/archive/gen_010000_id_29914.gb bots/hunter.gb --config runs/first/settings.cfg --rounds 400 --seed 777

   Use a `--seed` that the run did not use, otherwise the comparison is not independent.

### 9.11 Choosing settings

These are starting points and some are untested guesses. Change one thing at a time and judge by the
held-out score and a `match` against a panel, not by the training score.

| Goal | Try |
|---|---|
| Fewer lucky takeovers, less drift | `confirm_confidence = 2` (cuts false takeovers by roughly 7 times, 9.5). Slows progress |
| Less overfitting to the outsiders | Two or three different outsiders, kept different from `holdout`. A higher `outsider_weight` (0.65 or 0.8 are worth testing against the default 0.5) |
| Faster generations | Lower `rounds` (noisier selection), fewer `outsider_rounds`, `replay_every = 0`, more `threads` |
| Smaller scripts | Lower `max_statements`, smaller `prune_every` |
| Evolve builders | Start from `bots/builder.gb`, keep `build_types = auto`, `build_cost` 20, list a builder as an outsider |
| A harder gauntlet | Use more than one kind of outsider. With `protective.gb` alone, a run evolved a counter to it within about 1000 generations: an early harvester and a shield before each attack. List `protective` together with a strong evolved bot |
| Evolve a defensive bot | Start from `protective.gb` (Evolve tab `Start from...`), keep `build_cost` 20 and every build type allowed, and leave `max_statements` at the default 300 (it has 225 statements; if you lower it below 225 the GUI offers to raise it, and the command line prints a note) |
| Start from a strong script | Expect long stretches with no takeover. This is normal |
| Keep the old trajectory of a run made before the safeguards | `neutral_rounds = 0` and `outsider_past = 0` |

### 9.12 Lessons from real runs

Two long runs in the maze (`map = maze`, `build_cost = 20`) showed how evolution fails, and each led to a
change in this version.

**Run A, 20,719 generations, started from a 12-statement script.** The run was set up with
`outsider = builder`, but `builder` is not a sample bot and was not found as a file, so the outsider
rounds were off for the whole run: every one of 20,719 rows has an empty `slot0_out_ppr`. Fitness was family play only, plus
the benchmark and held-out score as bystanders. Held-out was 6.81 at the start, peaked at 7.96 in
generation 2875 (`best.gb`), and averaged only 4 to 5.4 in every later block of 2000 generations.
Tested head to head, `best.gb` beat the final champion by a wide margin (about 7.3 points per round
against 5.0 in a four-way match with two other late champions). 419
takeovers happened, and the family-only fitness had nothing outside the family to hold the lineage in
place. Changes made: names now resolve to files in `bots` folders, the command line prints a note, the
GUI asks before starting without an opponent, and the Scoring tab has a Browse button.

**Run B, 18,153 generations, started from `bots/builder.gb`, one outsider (hunter).** Held-out score
8.05 at the start, a peak of 9.43 in generation 5900, and about 6.96 at the end. Only 38 takeovers.
In generation 2261 a mutation deleted the block that decides when to build decoys and chargers, and
a prune removed what became dead. Against three hunters (the only outsider) the version without it
scored 8.19 against 7.46 with it, so selection was right by its own measure. Against hunter, scavenger
and camper together the version with it scored 7.81 against 6.95. Fitness could not see that, and
because `build_types` was `wall, mine, turret`, no mutation could bring decoys or chargers back.
Changes made: `build_types` defaults to `auto`, and the guidance in 9.6 to use several outsiders.

What both runs teach:

- **`best.gb` is the product, the champion is the process.** Both runs ended with a champion worse
  than a script saved thousands of generations earlier.
- **Fitness measures only what it is shown.** If the only outside opponent is one bot, evolution may
  correctly delete code that matters against everything else.
- **Check that the gauntlet ran** (9.10) before trusting a long run.
- **Deleted code can only come back if mutation can write it.** Keep `build_types = auto`.
- **Judge with a panel that selection did not use.** The held-out score is that panel, and `match`
  with a fresh seed is a second opinion.

### 9.13 Reproducibility

One master seed reproduces the whole run exactly, on any thread count, stopped and resumed or not.
Each battle seed is split into separate streams (spawns, batteries, each robot, maze, mutations, slot
order, benchmark, outsider, confirmation, prune, neutral filter, holdout, history, past-champion
draws), so adding a feature to one stream never changes another. This was re-verified with the archive,
history check, holdout and identical-behavior filter on: 120 generations on 1 thread and on 8 threads,
and 50 plus 70 generations with a stop and resume in between, all produced identical `log.csv`,
`lineage.csv`, `checks.csv`, `history.csv`, `champion.gb` and `state.txt`.

Building keeps old runs reproducible. With `build_cost = 0` the mutation engine never offers
`build wall`, so it draws exactly the same random numbers as before building existed, and the settings
fingerprint in `state.txt` leaves the building keys out. A 2000-generation maze run and a 2000-generation
open run made with the build from before building matched the new build file for file, except for the
three new lines in `settings.cfg` and `settings_history.txt`. Resuming the old maze run for 300 more
generations gave identical files with either build, and no false "settings changed" entry. With building on, 1 thread vs 8 threads and a stop and resume at generation 1300
of 3000 also gave identical files.

With `build_types = wall, mine, turret`, a run with building on draws exactly as it did when mines and turrets were
added (re-verified: 3000 generations, identical files apart from the new setting lines). Its settings
fingerprint does change because of the new keys, so resuming such a run logs one `settings.cfg was
changed between sessions` entry. Portals did not change this: `portal_max` is only written to
`settings.cfg` when `portal` is allowed (or the value is not the default), and a run saved before portals
existed lists seven types in `build_allowed`, so it never gets portals and resumes with the same
fingerprint. The same holds for shockwaves, snares, bombs, harvesters and shields: their settings are
written only when the type is allowed or a value is not the default, so runs saved before them resume
unchanged. A run started with building on before mines and turrets existed does
not continue exactly as it would have. Runs with building off are unaffected.

Two things that are not reproducible by design: a run resumed after changing `outsider`, `holdout` or any
rule setting follows a new path from that generation (the change is logged in `settings_history.txt`),
and a run whose outsider file was edited between sessions plays against the new file.

### 9.14 Stopping and crash safety

`Stop`, closing the GUI window, and Ctrl+C on the command line all finish the current generation and
save it before stopping, so a normal stop never interrupts a write. A crash, power loss, killing the
process, or a sync tool (such as OneDrive) locking a file can still stop a generation partway through
saving. The run files are written so that this is repaired on resume:

- Every whole file (`champion.gb`, `best.gb`, champion and archive files, `state.txt`) is written to a
  `.tmp` file first and then renamed over the old one, so it is never half written.
- `state.txt` is written last. Until it is written, the generation does not count.
- On resume, rows that a generation added to `log.csv`, `lineage.csv`, `checks.csv` and `history.csv`
  before it reached `state.txt` are cut off (including a half-written last line), and the generation
  runs again.
- If `champion.gb` and `state.txt` name different champions, the one in `state.txt` is loaded from
  `champions/`.
- `state.txt` lists the archive members, so an archive file written by an unfinished generation is
  ignored, and stale archive files are deleted only after `state.txt` is saved.

Verified by cutting a run off partway through a generation (including a takeover generation) and
resuming: every file matched an uninterrupted run byte for byte.

---

## 10. Settings reference

Set with `--set key=value` (repeatable), `--config file.cfg`, the GUI Scoring tab, or by editing a run's
`settings.cfg`. A config file has one `key = value` per line, `#` starts a comment. Run `gridbots`
with no arguments for the key list.

| Key | Default | Notes |
|---|---|---|
| `seed` | 1 | Master seed (unsigned integer) |
| `rounds` | 200 | Battles per generation |
| `threads` | 0 | 0 = half the hardware threads |
| `margin` | 0 | Minimum lead in points per round |
| `confidence` | 2 | Standard errors the lead must clear |
| `outsider` | hunter | 1 to 3 bots: a sample name (hunter, scavenger, camper, wanderer), a `.gb` path, or a bot name found as `<name>.gb` in `bots` (current folder, next to the program, and for the GUI also the repo's `bots` folder two levels above the exe), comma separated. One name fills all three seats |
| `outsider_rounds` | 50 | Gauntlet rounds per generation (4 battles each). 0 = off |
| `outsider_weight` | 0.5 | Share of fitness from the gauntlet, 0 to 1 |
| `outsider_past` | 1 | Gauntlet seats (0 to 3) given to archived champions. 0 = off |
| `confirm_rounds` | 200 | Fresh battles to confirm a takeover. 0 = off |
| `confirm_confidence` | 1 | Standard errors the fresh lead must clear |
| `neutral_rounds` | 20 | Test battles for the identical-behavior filter. 0 = off |
| `neutral_retries` | 3 | Re-mutation tries for an identical child |
| `prune_every` | 25 | Generations between prune passes. 0 = off |
| `prune_rounds` | 100 | Test battles per deletion |
| `bench_every` | 25 | Generations between benchmarks. 0 = off |
| `bench_rounds` | 100 | Battles per benchmark |
| `holdout` | scavenger, wanderer, camper | Held-out bots, same format as `outsider`. An unreadable entry turns the check off with a note |
| `holdout_every` | 25 | 0 = off |
| `holdout_rounds` | 100 | Battles per held-out score |
| `archive_every` | 1000 | Generations between archive snapshots. 0 = off |
| `archive_size` | 12 | At least 2 |
| `history_every` | 250 | 0 = off |
| `history_rounds` | 40 | Battles per archived champion |
| `replay_every` | 0 | Save a replay of round 1 every N generations. 0 = off |
| `w_place` | 5,3,1,0 | Exactly 4 numbers, comma separated |
| `w_kill`, `w_damage`, `w_refuel`, `refuel_cap`, `w_survival`, `w_strike`, `strike_cap` | see 9.3 | |
| `max_statements`, `max_depth` | 300, 8 | Mutation size limits |
| `attack_damage`, `attack_range`, `scan_range`, `budget`, `batteries`, `start_energy`, `max_energy` | see section 4 | |
| `map`, `wall_density`, `map_seed` | open, 25, 0 | See section 8 |
| `build_cost`, `build_max`, `wall_hits`, `mine_max` | 20 (evolution) or 0 (`run`), 8, 3, 8 | See section 4.1. 0 cost = building off |
| `decoy_max`, `decoy_energy`, `charger_total` | 2, 150, 2 | See section 4.1 |
| `charge_amount`, `charge_rate`, `charge_range` | 80, 4, 2 | See section 4.1 |
| `trip_max`, `smoke_max`, `smoke_ticks`, `portal_max`, `portal_range` | 4, 2, 40, 4, 2 | See section 4.1 |
| `shockwave_max`, `shockwave_range` | 8, 2 | See section 4.1 |
| `snare_max`, `snare_ticks` | 4, 3 | See section 4.1 |
| `bomb_max`, `bomb_fuse`, `bomb_range` | 2, 3, 1 | See section 4.1 |
| `harvester_total`, `harvester_rate` | 1, 4 | See section 4.1 |
| `shield_ticks` | 10 | See section 4.1 |
| `build_types` | auto | `auto` (same as `build_allowed`) or a comma separated list of the 13 types; at least one |
| `build_allowed` | all thirteen | Comma separated types allowed in battles, or `none` |

Validation: `wall_density` must be 0 to 35, `outsider_weight` 0 to 1, `outsider_past` 0 to 3,
`archive_size` at least 2, `build_cost`, `charger_total` and `harvester_total` at least 0; `build_max`, `wall_hits`,
`mine_max`, `decoy_max`, `charge_amount`, `charge_rate`, `trip_max`, `smoke_max`, `smoke_ticks`, `portal_max`,
`decoy_energy`, `shockwave_max`, `snare_max`, `snare_ticks`, `bomb_max`, `bomb_fuse`, `harvester_rate` and
`shield_ticks` at least 1; `charge_range` 0 to 10; `portal_range` 0 to 20; `shockwave_range` 1 to 10;
`bomb_range` 1 to 5; `build_types` and `build_allowed` only known types, `map` must be `open`/`maze`/`0`/`1`, `w_place` needs four numbers. Anything
else prints `bad value 'v' for key` or `unknown setting 'key'`.

---

## 11. Run folder and file formats

    settings.cfg        every setting, including the master seed
    state.txt           where to resume
    champion.gb         the current champion (load it in the GUI or with `run`)
    best.gb             the champion with the best held-out score so far
    champions/          gen_NNNNNN_id_N.gb for every takeover and prune, edits in a comment header
    archive/            gen_NNNNNN_id_N.gb past champions (archive_every, archive_size)
    log.csv             one row per generation
    lineage.csv         one row per genome
    checks.csv          held-out score and history summary, one row per generation that ran either
    history.csv         one row per archived champion per history check
    replays/            JSON replays when replay_every > 0
    settings_history.txt  every set of settings the run has used, each under "# from generation N: why"

`state.txt` keys: `next_generation`, `next_id`, `champion_id`, `champion_parent`, `champion_born`,
`champion_tier`, `pruned_id`, `best_id`, `best_gen`, `best_holdout` (the last three once a held-out
score exists), `archive` (the members as `generation:id` pairs, or `-` when empty), and `settings` (a
fingerprint of every setting except `threads`).

Settings record: `settings.cfg` holds the settings in use now, and `settings_history.txt` holds every
set the run has used. A new run writes the first entry (`from generation 0: new run`). Applying the
Scoring tab to a stopped run adds an entry (`changed in the GUI`). On resume, if `settings.cfg` no longer
matches the fingerprint in `state.txt` (edited by hand between sessions), an entry is added
(`settings.cfg was changed between sessions`). A run from before this was tracked gets an entry on its
first resume (`settings in use (first recorded on resume)`). Changing only `threads` is never logged,
because it cannot change results. `pruned_id`
equal to `champion_id` means the champion has already been pruned, so no prune pass runs until the
champion changes. It does not mean the champion was deleted.

`log.csv` columns:

    generation, champion_id, changed, winner_slot,
    slot0_label, slot0_ppr, slot0_wins, slot0_kills,        (repeated for slot1, slot2, slot3)
    avg_ticks, champion_statements, bench_ppr,
    slot0_out_ppr, slot1_out_ppr, slot2_out_ppr, slot3_out_ppr,
    confirm_slot, confirmed, confirm_lead, pruned

`ppr` is points per round. `bench_ppr` is empty except on benchmark generations. `confirm_slot` is -1
when no child qualified. Labels look like `elite#12`, `micro#40`, `local#41`, `macro#42`.

`lineage.csv` columns: `id, parent, born, tier, edits`. Tier is `ancestor`, `micro`, `local`, `macro` or
`prune`.

`checks.csv` columns:

    generation, champion_id, holdout_ppr, history_tested, history_mean_lead,
    history_worst_lead, history_worst_id, history_worst_gen, history_losses

`holdout_ppr` is empty on rows with only a history check, and the history columns are empty on rows
with only a held-out score. `history_losses` counts archived champions the current champion is clearly
behind.

`history.csv` columns: `generation, champion_id, old_id, old_generation, lead, se`.

Champion and archive files start with a comment header, for example:

    # GridBots champion #559897
    # born in generation 186591 as a micro variant of #554751
    # edits: compare seen >= WALL -> seen == WALL
    # 5.316 points per round in generation 187178

`best.gb` has the same header plus a line such as
`# best held-out score 10.2001 in generation 5875 (vs scavenger, wanderer, camper)`.

Resuming an older run (made before the archive existed): the missing keys are added to `settings.cfg`
with their defaults, and `archive/` is built from `champions/` (the champion at generation 0 and every
`archive_every` generations), then written out. A run without `best_id` in `state.txt` gets `best.gb`
rebuilt from the highest `holdout_ppr` in `checks.csv`.

On every resume, the archive files are rewritten with their parent, tier and edits taken from
`lineage.csv`. (Earlier builds lost this on resume and wrote `# starting script` for every archived
champion; resuming once with this build repairs those headers.)

---

## 12. QA test guide

Reference values below were produced by the current source. Use them as regression checks.

### A. Build and self-tests

1. Build with CMake and with the plain g++ line. Both must succeed with no errors.
2. `gridbots_tests` prints `all tests passed`. `gridbots_evolve_tests` prints `all evolution tests passed`.
3. `gridbots check` on every file in `bots/`. Expected instruction counts: camper 13, empty 0, hunter
   39, rational 530, rational_evolved 498, scavenger 114, wanderer 26, builder 716.

### B. Language: compile errors

Create each script in section 5.8 and confirm the exact message and line number. Also confirm:

- 32 variables compile, 33 fail. 1999 `move` lines compile, 2001 fail.
- 38 nested parentheses compile, 41 fail.
- `1000000000` compiles, `1000000001` fails.
- Upper case, mixed case, tabs, CRLF and `;` separators all compile.
- `gridbots fmt` normalizes `IF seen==ENEMY THEN attack` into the three-line block form with `end`.

### C. Language: runtime behavior

Run small scripts with `run <script> <script> --watch` or save a replay and watch it.

| Check | Expected |
|---|---|
| Division and modulo by zero | Evaluate to 0, no crash |
| `mem[100] = 9` | Writes slot 36 (100 mod 64). Negative indexes wrap too |
| `rand(0)`, `rand(-3)` | 0 |
| `turn 5` | Faces EAST (5 mod 4 = 1) |
| `turn left` from NORTH | Faces WEST |
| `scan ahead 11` (default range) | `seen = EMPTY`, `ok = 0`, tick still spent |
| `scan ahead 1` at the edge facing out | `seen = WALL` |
| `attack ahead 2` (default range 1) | `ok = 0`, no damage |
| `while 1` with no action inside | Strike every tick, robot idles, no hang |
| Script ends | Restarts from line 1 |
| `empty.gb` | Compiles, 500 strikes in a 500-tick battle, no crash |

### D. Rules

Confirm with replays or `--watch`:

- Two robots moving into the same tile both bounce. Two robots swapping places both bounce.
- A robot that steps away from an attacked tile is not hit; one that steps in is hit.
- `defend` blocks all attacks that tick (attacker `ok = 0`, no `attacked`).
- `refuel` on a battery tile restores to max and removes the battery; elsewhere it does nothing.
- Energy loses 1 per tick; death at 0; a kill goes to the last attacker.
- Ties share placement points (`w_place` averaged over the tied places).
- `--damage 50`, `--scan-range 3`, `--budget 20`, `--batteries 0` each take effect.

### D2. Building (`--set build_cost=50`)

- With `build_cost = 0`, `build wall` fails and costs only the tick (energy 499 after one tick).
- With `build_cost = 50`, a lone robot's first `build wall` leaves it at 449 and puts a wall ahead.
  Moving into it fails. Building on it again fails at no cost.
- Building fails onto a battery, a robot, the arena edge, or a tile another robot builds on that tick.
- Building fails when a robot steps onto the tile in the same tick.
- With `--set build_max=2`, the third wall fails while two stand.
- With `--set start_energy=51`, a build fails (51 is not more than `build_cost + 1`).
- An attack on a built wall gives the attacker `ok = 1` but no damage points. After 3 hits (`wall_hits`)
  the wall is gone; the builder's standing count drops by one.
- A wall built this tick blocks an attack from that side this tick.
- Maze walls never break.
- Mines: robot A lays a mine with `build mine`; robot B walks onto it. B's `seen` is `MINE` on the next
  tick, and that tick B loses 100 unless it defends. A gets 100 damage points (and the kill if B dies),
  but no energy. A walking onto its own mine: nothing happens and the mine stays.
- A scan of a tile with a mine reports `EMPTY`. With `--set mine_max=2`, the third mine fails.
- Turrets: a turret built at tick T does not fire at T; at T+1 it hits an enemy next to it in a straight
  line, sets that robot's `hit_dir` toward the turret, and disappears. It never fires at its builder. A
  defending target takes nothing and the turret stays. One attack destroys a turret. A scan reports it
  as `TURRET`. A second `build turret` fails while the first stands.
- Nothing can be built on a mine or a turret.
- `gridbots run` with building on prints a second table per robot: walls built, standing and broken,
  mines laid, mine blasts that did damage, turrets built, turret shots that did damage.
- In `--watch`, built walls show as a yellow `%`, maze walls as a blue `#`, mines as `,` and turrets as
  `T` in the owner's color.
- Decoy clone: after `build decoy` the clone appears on the tile ahead at the end of the tick, facing
  the builder's way, with 150 energy, and runs the builder's script from the start with `clone` = 1.
  Enemies scan it as `ENEMY`; the builder scans it as `DECOY` and vice versa. The builder and its clone
  cannot hurt each other (`ok = 0`). An enemy hitting the clone gets no damage points and no kill. The
  clone's hits on enemies, and its kills, show up in the builder's damage and kills. A clone's
  `build` and `refuel` fail. When the builder dies, its clones vanish at the end of that tick. A third
  clone fails while two are alive. The battle ends when one player is left, even with clones about.
- Charger: with `--set charge_range=0`, a robot standing on it gains 4 a tick (3 net after upkeep)
  until 80 is given, then it is gone. With the default range 2, every player within 2 tiles (also
  diagonally) is fed, from the tick it is built. Clones are not fed. Energy never goes past max. A scan
  reads it as `CHARGER`. One attack destroys it. After two chargers in a battle, a third fails.
- `--set build_allowed=wall`: `build mine` fails and `build wall` works. `build_allowed=none` makes every
  build fail.
- Tripwire: a scan reads its tile as `EMPTY`. When an enemy steps on it, the builder's `tripx`/`tripy`
  hold that tile on its next tick, then go back to -1. The builder stepping on it does nothing.
- Smoke: three tiles across the facing. Every robot's scan through it reads `SMOKE`, the builder's too.
  With `--set smoke_ticks=5`, a cloud built on tick 1 is gone after tick 6. Attacks pass through.
- `gridbots run` with building on prints a third table: decoys built and destroyed, chargers built,
  energy taken from chargers, tripwires, tripwire alerts, smoke clouds.
- In `--watch`: decoys `D`, chargers `C`, tripwires `'` (owner's color), smoke `~`.
- Portal range: with `--set portal_range=2`, a robot that uses a portal lands within 2 tiles (also
  diagonally) of a living enemy and faces it along the longer axis. Directly beside it, an `attack` on
  the next tick hits. With the only enemy walled in on all eight sides, it lands somewhere else.
  `--set portal_range=21` is rejected.
- Portal: `build portal` with building on moves the robot to a free tile and costs `build_cost`; its
  `x`,`y` differ on the next tick. With `--set portal_max=2`, a script that does nothing but
  `build portal` jumps twice, then fails at no cost. `--set build_allowed=wall` makes it fail. On a board
  with no free tile it fails at no cost. The same battle seed always sends it to the same tile.
- The third building table has a `Portals` column.
- Shockwave: a robot with an enemy 2 tiles away (no wall between) that uses `build shockwave` takes
  `build_cost`, the enemy takes `attack_damage` and gets `attacked` with `hit_dir` pointing back. An
  enemy behind a maze wall, or 3 tiles away, takes nothing. A defending enemy takes nothing; a shielded
  one loses its shield. With `--set shockwave_max=2`, the third fails at no cost.
- Snare: a scan reads its tile as `EMPTY`. An enemy that steps on it reads `seen == SNARE` and its next
  3 moves fail (`--set snare_ticks=1` makes it 1). Its builder walks over it freely.
- Bomb: built on tick T, it goes off on tick T+3 and hits enemies in the 3 by 3 square around it, not
  through walls, not its builder. A scan reads `BOMB`. Attacking its tile before then defuses it.
- Harvester: a robot at 300 energy gains 4 a tick (3 net) until it is full, from anywhere on the map;
  the harvester is gone after giving 500, or when its builder dies. A second `build harvester` fails
  with the default `harvester_total = 1`. A scan reads `HARVESTER`; one attack destroys it.
- Shield: `build shield` on tick T protects ticks T to T+9, and `isshielded` reads 1 on ticks T+1 to
  T+9. One attack in that time does nothing
  (attacker `ok = 0`, no `attacked`) and `isshielded` drops to 0. A second `build shield` while one is
  up fails at no cost.
- `gridbots run` with building on prints a fourth table: `Shocks` and `SHits` (shockwaves used, hits
  landed), `Snares` and `SnHits`, `Bombs` and `BHits`, `Harv` and `HarvE` (harvesters built, energy
  received), `Shields` and `Blocks` (shields built, hits they took). `--watch` does not draw these five
  types; the GUI and the replay viewer do.
- `protective.gb`: `gridbots run bots/protective.gb bots/hunter.gb bots/scavenger.gb bots/camper.gb
  --map maze --set build_cost=20 --watch`: it builds a harvester on its first tick (or turns until it
  can), steps away from it, walls itself in, and
  stays there until tick 150 or until one enemy is left. With `--set build_cost=0` it plays like
  `rational.gb` from its first tick.
- All of the above except `protective.gb` are also covered by `gridbots_tests`.

### E. Maps

- `gridbots map --seed 11` prints a mirrored maze. Run it twice: identical output.
- Four-fold symmetry holds (the maze mirrors across both axes). The outer ring is open.
- `wall_density` 0 gives an open arena. 35 gives a dense but fully reachable maze. 36 is rejected.
- `map_seed = 5` gives the same maze in every battle; `map_seed = 0` gives a new one each round.
- Open map with seed S plays out identically to the build before mazes existed.
- Walls block `scan` and `attack` (with `--set attack_range=3`).

### F. Evolution (command line)

Use small settings to keep runs short, for example
`--set rounds=60 --set outsider_rounds=10 --set confirm_rounds=60 --generations 60`.

1. **Determinism.** The same seed and settings run twice produce identical `log.csv`. Run once with
   `--threads 1` and once with `--threads 8`: identical files.
2. **Stop and resume.** Run 50 generations, then `--resume` for 70 more. Compare with a single
   120-generation run: `log.csv`, `lineage.csv`, `checks.csv`, `history.csv`, `champion.gb`, `state.txt`
   must all be identical. Interrupt with Ctrl+C and confirm `state.txt` and `champion.gb` are still
   consistent and resume works.
3. **Backward compatibility.** `--set neutral_rounds=0 --set outsider_past=0` must produce files
   identical to a run from the pre-feature build with the same seed.
4. **Takeover rules.** Every row in `log.csv` with `changed = 1` must have `confirmed = 1` (when
   `confirm_rounds > 0`). Set `confirm_rounds=0` and confirm takeovers still happen without a confirm.
5. **Prune.** A prune row in `lineage.csv` has tier `prune` and the champion's behavior does not
   change (benchmark before and after the prune is the same).
6. **Identical-behavior filter.** Start from an evolved champion, which tends to contain edits
   that change nothing (a `>=` that can never differ from `==`, for example). On champion #559897,
   about 1 child slot in 10 was re-mutated over 100 generations, and with the default 3 retries almost none end up barred.
   To force the barred case, add `--set neutral_retries=0`: every identical child is barred at once,
   `lineage.csv` shows `(behaves like the parent)` on those children, and the status line prints
   `N identical`. A barred child still fights but never takes over. With `neutral_rounds=0` none are
   re-mutated or barred. Reference: a 60-generation maze run from champion #559897 with
   `neutral_retries=0` barred 13 children.
7. **Archive.** With `--set archive_every=10`, `archive/` gets a file at generation 0 and at every
   10th generation where the champion changed. It never holds more than `archive_size` files and always
   keeps the oldest. Delete `archive/` from an old run and resume: it is rebuilt from `champions/`.
8. **Past champions in the gauntlet.** With `outsider_past=3` and a non-empty archive, the gauntlet
   uses no outsider bots. With `outsider_past=0`, results match a run without the feature.
9. **History check.** With `--set history_every=20 --set history_rounds=10`, `history.csv` gets one row
   per archived champion (not counting the current champion) at generations 20, 40, ... A champion
   compared with its own archived copy is skipped. `checks.csv` agrees with `history.csv` (mean, worst).
10. **Held-out score.** `checks.csv` gets a `holdout_ppr` every `holdout_every` generations. The value
    does not change on generations when the champion did not change (fixed seeds). An unreadable
    `holdout` entry prints `holdout '...' is not a sample bot or a readable file; the holdout check is off`.
11. **Settings validation.** Try `--set wall_density=40`, `--set outsider_past=4`, `--set archive_size=1`,
    `--set w_place=1,2,3`, `--set map=cave`, `--set nonsense=1`. Each must be rejected with a clear message
    and exit status 1.

12. **best.gb.** After the first held-out score, `best.gb` exists and `state.txt` has `best_id`,
    `best_gen` and `best_holdout`. It changes only on a generation whose held-out score is higher than
    every earlier `holdout_ppr` in `checks.csv`, and the command line status line shows `(new best)`.
    Its source matches the `champions/` file with the same id.
13. **Old run upgrade.** Resume a run made before `best.gb` existed: `best.gb` appears, built from the
    highest `holdout_ppr` in `checks.csv` (or not at all if there is no `checks.csv`). Archive headers
    that read `# starting script` (other than generation 0) now show `born in generation ...`.
14. **Crash recovery.** Kill the command line process (Task Manager, or `kill -9`) while it runs, then
    resume. Repeat several times. The run must resume without errors, `log.csv` must have no repeated or
    missing generations, `lineage.csv` no repeated ids, and the result must match an uninterrupted run
    with the same seed and generation count. For a forced check: copy a run folder after generation N,
    run the original one more generation, copy that generation's `log.csv`, `lineage.csv`,
    `champion.gb` and `champions/` into the copy (keeping the copy's `state.txt`), add a half line to the
    end of `log.csv`, then resume the copy. It must match.
15. **Settings history.** A new run's `settings_history.txt` has one entry for generation 0. Resume
    with a different `--threads`: no new entry. Edit `w_kill` in `settings.cfg`, resume: one entry
    `settings.cfg was changed between sessions` with the new value, and resuming again adds nothing.
16. **Resume message.** A resumed run prints `best so far: #id, held-out X in generation G (best.gb)`.
17. **Opponents by name.** Put a script `bots/mybot.gb` in the folder you run from and start a run with
    `--set outsider=mybot`. The run starts with no "outsider rounds are off" note, and `slot0_out_ppr` in
    `log.csv` has a number on every row. With `--set outsider=nosuchbot` the run prints
    `note: outsider 'nosuchbot' is not a sample bot or a readable file; outsider rounds are off` and
    `slot0_out_ppr` stays empty. Turning the gauntlet off this way also turns off the past-champion seats.
18. **`build_types = auto`.** Start a run with `--set build_cost=20 --set build_allowed=wall,decoy,charger`.
    `settings.cfg` says `build_types = auto`. Run `gridbots mutate` with the same settings on a bot
    ten or more times with different `--seed` values: every `build` it writes is wall, decoy or charger,
    never mine, turret, tripwire or smoke. `--set build_types=bogus` is rejected. `--set build_types=mine`
    together with `build_allowed=wall,decoy,charger` leaves mutation with no types, so it writes no
    `build` at all.
19. **Starting scripts.** `gridbots evolve bots/hunter.gb bots/camper.gb --out DIR --generations 1`: the
    four labels in the first `log.csv` row are `elite`, `ancestor`, `micro`, `local`. With four scripts
    they are `elite` and three `ancestor`.

### G. Windows GUI

The GUI now compiles and links with a MinGW cross-compiler (g++ 13), but it has not been run. Build it
in Visual Studio and run every check below.

1. **Battle tab.** Load four scripts, Play, Pause, Step, Reset, all five speeds, Random seed, Map toggle.
   Load a script with a syntax error: the error dialog names the line. Save Replay and open the file in
   `viewer/replay.html`.
2. **Evolve tab.** New run, Auto-run, Stop, Step 1 gen, Watch gen, Champ > Battle, Resume run.
   Closing the window mid-run and resuming loses nothing.
3. **Takeovers line.** It now reads `Takeovers N: micro a, local b, macro c   rejected r, prunes p,
   identical i`. Confirm `identical` rises when the identical-behavior filter fires.
4. **Recent events.** Contains takeover, failed confirmation, prune and benchmark lines, plus
   `holdout X pts/round` (with `, new best #id saved to best.gb` when it is a new best), a
   `best so far` line after resuming, and `vs N past champions mean ..., worst ... vs #id (gen G), K clearly behind`
   lines. These appear after `holdout_every` and `history_every` generations.
5. **New settings are not on the Scoring tab.** Edit `settings.cfg` of a stopped run (for example
   `history_every = 20`), resume it in the GUI, and confirm the setting takes effect. Also check that
   `Apply` followed by a resume does not drop the new keys from `settings.cfg`.
6. **Code tab.** Older/Newer/Latest, Save .gb, highlighted new lines, live follow during Auto-run.
7. **Scoring tab.** Apply, Defaults, Load .cfg (try a file containing the new keys), Save .cfg. Applying
   to a stopped run is logged in `settings_history.txt`.
8. **Scoring tab persistence.** Apply a change (for example `Outsider weight` 0.65), close and reopen the
   GUI: the field still shows 0.65 and `gridbots_gui.cfg` contains it. Type a different value without
   Apply and press `New run`: the Yes/No/Cancel prompt appears, and the new run's `settings.cfg` holds the
   value chosen (Yes: the typed one, No: the applied one). Type an invalid value (for example `abc`) and
   press `New run`: the warning names the field.
9. **Cross-compatibility.** A run made in the GUI resumes on the command line, and the other way round.
10. **Resume an old run** (made before the archive existed): it loads, `archive/` appears, and
   `settings.cfg` gains the new keys.
11. **Building.** Set `Build cost` to 50 on the Scoring tab and Apply. Battle four scripts that use
   `build wall`: built walls are brown and lighten with each hit, flash white when struck, and disappear
   when broken. Each robot card adds `Walls standing/built`. The action reads `build` or `build (failed)`.
   `build` is highlighted in the Code tab like other commands. With `Build cost` 0 the cards show no
   walls count and maze battles look exactly as before.
12. **Mines and turrets.** With `Build cost` 50, mines draw as owner-colored diamonds with a white ring
   on the tick they click and an orange burst when they go off (pale blue when defended). Turrets draw
   as dark squares with an owner-colored cross, and a shot draws a line to its target. Each robot card
   ends with `Walls standing/built  Mines N  Turret 0/1`; check that the line fits the card.
13. **Decoys, chargers, tripwires and smoke.** Same look as in the replay viewer (area H). Smoke is drawn
   over robots as a translucent haze. These have no counts on the robot cards. Clones are dashed
   circles in the builder's color with a facing line, and move about. Chargers have a faint green
   square showing their range.
14. **Build toggles.** The Scoring tab's `Builds` button opens a menu with a check for each of the 13
   types (wall, mine, turret, decoy, charger, tripwire, smoke, portal, shockwave, snare, bomb, harvester,
   shield). Checked = allowed. Clicking one changes nothing until
   Apply, and New run asks about it like any other unapplied edit. Turn off `mine`, Apply, and battle
   `miner.gb`-style scripts: no mines appear. The setting is saved in `gridbots_gui.cfg` and `settings.cfg`
   as `build_allowed`. Check that the button text shows the right count (for example `All (13/13)`). Type 0 into `Build cost`: the button greys out at once; type 20 and it is usable again. `Defaults` loads build cost 20 and script budget 300.
   Portals: with `portal` checked and building on, a script with `build portal` jumps; a ring in the
   robot's color appears at the old and new tile for that tick, joined by a dotted line, and the robot
   card's `P` count goes up. `Portals / match` on the Arena & Builds sub-tab sets `portal_max`, and
   `Portal range` sets `portal_range` (default 2). Both fields show a number even when portals were off in the loaded
   settings, and Apply accepts them (an empty `Portals / match` field used to block Apply).
15. **Outsider Browse.** Click `Browse...`, pick `bots\builder.gb`: the field shows its path. Ctrl+click
   `Browse...` and pick another: it is appended. Type `nosuchbot` and Apply: refused with the reason.
   Type `builder` and Apply: accepted (found in the repo's `bots` folder). Start a run whose
   `settings.cfg` names a missing outsider: a warning asks before running without it, once per run.
15a. **Showcase while evolving.** Start Auto evolve with many threads and stay on the Evolve tab. The
   showcase battle on the left must play smoothly at every speed (Slow to 25x), as it does on the Code
   tab and when evolution is stopped. The stats, chart and events still update, at most 5 times a second.
15b. **Newer builds.** With building on and all types allowed, battle `bots/protective.gb` against three
   hunters in a maze. A gold box appears in its color on tick 1 and drains slowly; the robot walls itself
   in; after tick 150 it breaks out. A shockwave draws a square in its color around it for one tick, and
   a shielded robot has a cyan ring and `[shd N t]` on its card. On the Arena & Builds sub-tab, change
   `Shield ticks` to 5 and Apply: the card counts down from 5.
15c. **Start from protective.** On the Evolve tab, click `Start from...`: the menu ends with
   `Sample: protective.gb`. Pick it: the button reads `Start: protective.gb`, and `New run` starts from it
   (the Code tab shows its script as generation 0). With the default `Max statements` of 300, New run starts at once.
   Set `Max statements` to 150 first and New run asks to raise it to 275; Yes starts the run with 275 in its `settings.cfg`, Cancel starts nothing. Rename `bots\protective.gb` and reopen the menu: the
   item is greyed out and says it was not found.
16. **Load .cfg keeps hidden settings.** Save a .cfg with `holdout = hunter` added by hand, Load it,
   Apply, then Save .cfg again: `holdout = hunter` is still there.

### H. Replay viewer

Open `viewer/replay.html` in a browser, load a replay from `run --replay`, and check playback, scrubbing
and the maze display. With building on, built walls appear as brown tiles that turn lighter as they wear
down, flash white on the tick they are hit, and vanish when they break; scrubbing backward restores them.
The action line shows `build` and `build (failed)`. Mines are small diamonds in the owner's color
(robots cannot see them; the viewer shows them), with a white ring after they click; they burst orange
when they do damage and pale blue when defended. Turrets are dark squares with the owner's color and a
cross; their shots draw a line to the target, and a white X marks a turret, decoy or charger on the tick
it is removed. Decoy clones are dashed circles in the builder's color with a facing line, and they move.
Chargers are dark green squares that drain as they give energy, inside a faint square showing their range, tripwires thin lines in the owner's color (boxed white when crossed), and smoke
a grey haze. Shockwaves are a square in the builder's color showing their reach for one frame, bomb
blasts an orange square, snares an X in the owner's color (a violet box when one is triggered), bombs
dark red circles edged in the owner's color that turn orange on their last tick, harvesters gold boxes
that drain as they give energy, a shielded robot a cyan ring and a snared robot a violet box.
`viewer/replay_sample.html` and `viewer/replay_maze_sample.html` have a battle already embedded and
must open without loading a file.

---

## 13. Known behaviors that are not bugs

- **A blocked hit sets nothing.** A hit taken by a shield, like one blocked by `defend`, does not set
  `attacked` or `hit_dir`, so a robot cannot tell from those who hit it. `isshielded` going from 1 to 0
  before `shield_ticks` have passed is the only sign.
- **A harvester drains at full energy too.** It pays the 1 a tick of upkeep whenever its builder is
  below max energy, so a robot that builds one early and never fights still uses it up in about
  `start_energy` ticks. The energy is not lost; it is what the robot lived on.
- **Anyone can destroy a harvester or defuse a bomb**, the builder included, with one attack on its tile.

- **The arena edge reads as `WALL` on open maps.** A script that only checks `seen == WALL` turns
  around at edges.
- **`empty.gb` compiles but strikes every tick.** An empty script has no actions, so the monitor trips
  every tick and the robot idles until it dies (500 strikes in a 500-tick battle).
- **`scan` and `attack` with out-of-range numbers do not error.** They fail quietly with `ok = 0` and
  still cost a tick.
- **A one-line `if ... then` takes exactly one statement.** `elif` always needs the block form.
- **Runs started before the new features resume with new defaults.** The identical-behavior filter and
  `outsider_past = 1` change which children take over from that point on. To keep the old trajectory, set
  `neutral_rounds = 0` and `outsider_past = 0` in `settings.cfg`.
- **Each generation is about 10 to 20 percent slower** than before the safeguards, mostly from the
  identical-behavior checks.
- **The history check cannot run until the archive holds a champion other than the current one.**
  `history.csv` does not exist until then.
- **A champion with lines that cannot change anything.** Dead statements that still consume a random
  number (for example an unused `v = rand(8)`) are not removed by prune, because removing them shifts
  every later random value.
- **Scores depend on the opponents.** A champion's points per round in family battles (against its own
  near-copies) are much lower than in gauntlet or benchmark battles. Compare scores only within the same
  kind of battle.
- **The held-out bots stop being held out** if the same bots are also listed in `outsider`.
- **`seen` stays `MINE` until the next scan.** A script that checks `seen == MINE` keeps seeing it after
  the blast, so `if seen == MINE then defend` alone can leave a robot defending forever. Scan again
  after defending.
- **Mines and tripwires are invisible to robots but not to you.** The viewer, the GUI and `--watch` show
  them.
- **A clone runs the whole script.** Without an `if clone then` branch, a clone does whatever its
  builder would, including trying to build (which fails). `bots/builder.gb` shows one way to give clones
  their own job.
- **Hitting a clone is wasted effort.** No points, no kill, and the clone dies on its own within 150 ticks.
- **Smoke blinds its builder.** A robot that smokes the tile ahead cannot scan through it either.
- **Only `build_types` and `build_allowed` limit evolution.** `build_allowed` also limits hand-written
  scripts. Runs saved before `auto` existed keep their explicit `build_types` list.
  The GUI has no `build_types` field: Apply always uses `auto`, so the Builds chips decide, and a
  `build_types` list in `gridbots_gui.cfg` or a loaded .cfg is ignored.
- **Built walls look like maze walls to scripts.** `seen` is `WALL` for both. A script cannot tell
  whether a wall can be broken except by attacking it and watching `ok`.
- **`ok = 1` after an attack does not mean a robot was hit** when building is on: a built wall also counts.
- **The benchmark and held-out bots never build.** With building on, their scores measure how a
  champion does against non-builders, and benchmark numbers are not comparable with runs made with
  building off.
- **Evolution adopts building slowly.** A random `build wall` costs energy and usually helps nothing,
  so early mutants that build tend to lose. In a 3000-generation open test with `build_cost = 50`, the
  champion did not build. Lower costs make building easier to discover.
- **`best.gb` can be older than `champion.gb` and better.** Selection never sees the held-out bots, so
  the lineage can drift away from its best version. That is what `best.gb` is for.
- **A missing outsider turns off more than the outsider rounds.** The gauntlet includes the
  past-champion seats, so without it fitness is family play only. Check that `slot0_out_ppr` in `log.csv`
  has numbers (9.10).
- **Opponent paths cannot contain commas,** because `outsider` and `holdout` are comma separated lists.
- **A strong starting script rarely changes.** Starting from a champion that took thousands of
  generations to build, many hundreds of generations can pass with no takeover. That is selection
  working, not a stuck run.
- **Changing `holdout` or `holdout_rounds` mid-run makes `best.gb` misleading.** New scores are compared
  with the old best, measured against different bots or seeds.

---

## 14. Source layout

    src/lang.*      lexer, parser and compiler to bytecode
    src/ast.*       syntax tree, sense names and constants, script printer
    src/vm.*        resumable VM with the monitor
    src/map.*       maze generator
    src/arena.*     world, simultaneous resolution, walls and building, ranks
    src/replay.*    JSON replay writer
    src/mutate.*    tiered mutation and prune simplifications
    src/score.*     battle scoring, all settings, settings file format
    src/evolve.*    evolution: generations, selection, safeguards, run folder files
    src/seed.hpp    random numbers and seed streams
    src/main.cpp    command line program
    src/gui_main.cpp  Windows GUI
    viewer/         replay.html (open in any browser and load a replay JSON); replay_sample.html and
                    replay_maze_sample.html have a battle already embedded
    bots/           sample scripts
    tests/          test_rules.cpp, test_evolve.cpp
