# GridBots2
GridBots2
GridBots
GridBots is a programmable robot arena battler with a built-in evolution engine. Four robots fight on
a 40x40 grid, and nobody steers them: each robot runs a short script written in a small purpose-built
language. Write the scripts by hand, or let the evolution mode mutate, test and select them over
thousands of generations, then watch the results in a terminal, a Windows GUI or a browser replay.
It is the successor to P-Robots, written as a dependency-free C++17 library with a command-line tool,
a Windows GUI and an HTML replay viewer. A single master seed reproduces any battle or any evolution
run exactly, on any number of threads.
Licensed under the GNU General Public License v3.0 or later. See License.
Contents
Features
Quick start
Building
Command line reference
Writing a robot
The arena rules
Maps and mazes
Evolution mode
Scoring
Windows GUI
Replay viewer
Settings reference
Reproducibility
Sample bots
Project layout and tests
Contributing
License
Features
A small scripting language: variables, a 64-slot memory array, `if`/`elif`/`else`, `while`, and
read-only sensors. Every action costs one tick and one energy.
A resumable virtual machine with a per-tick instruction budget (the "monitor"), so endless loops
cannot stall a battle.
Simultaneous action resolution, so there is no turn-order advantage.
Two map types: an open arena, and seed-generated Pac-Man style wall mazes that block movement,
sight and attacks.
An evolution engine: an elite champion fights three mutated children in tiered mutation classes.
Selection uses paired score differences, an outsider gauntlet, confirmation on fresh seeds, and
periodic pruning of dead code.
Deterministic everywhere. The same seed gives the same battle or run, and a run can be stopped and
resumed without changing its outcome.
Three front ends: a command-line tool, a Windows GUI (Battle, Evolve, Code and Scoring tabs), and a
single-file HTML replay viewer.
An engine library with no third-party dependencies.
Quick start
    # Build (any platform with a C++17 compiler and CMake)
    cmake -S . -B build && cmake --build build --config Release

    # Check a script compiles
    build/gridbots check bots/hunter.gb

    # Watch four sample bots fight in the terminal
    build/gridbots run bots/hunter.gb bots/scavenger.gb bots/camper.gb bots/wanderer.gb --seed 3 --watch

    # Which bot is better over 300 battles?
    build/gridbots match bots/hunter.gb bots/scavenger.gb bots/camper.gb bots/wanderer.gb --rounds 300

    # Evolve a script for 200 generations, in mazes, saving everything to runs/first
    build/gridbots evolve bots/hunter.gb --out runs/first --generations 200 --map maze

On Windows, the CMake build also produces `gridbots_gui.exe`. Open `viewer/replay.html` in any browser
to play back a replay file.
Building
Requirements: a C++17 compiler (MSVC, GCC or Clang) and, optionally, CMake 3.10 or newer. The engine
needs only the standard library and threads.
CMake
    cmake -S . -B build
    cmake --build build --config Release

This builds the `gridbots_core` static library, the `gridbots` command-line tool and two test programs.
On Windows it also builds `gridbots_gui` (GDI+).
Without CMake
    g++ -std=c++17 -O2 -pthread -Isrc src/lang.cpp src/ast.cpp src/vm.cpp src/map.cpp src/arena.cpp \
        src/replay.cpp src/mutate.cpp src/score.cpp src/evolve.cpp src/main.cpp -o gridbots

Windows GUI with MinGW
    g++ -std=c++17 -O2 -Isrc src/lang.cpp src/ast.cpp src/vm.cpp src/map.cpp src/arena.cpp \
        src/replay.cpp src/mutate.cpp src/score.cpp src/evolve.cpp src/gui_main.cpp \
        -o gridbots_gui.exe -mwindows -lgdiplus -lcomdlg32 -lgdi32

Visual Studio
Create a project, add every `.cpp` in `src/` (the GUI target uses `gui_main.cpp`, the command-line
target uses `main.cpp`; never both in one target), and set the language standard to C++17. When a
release adds a new source file, it must be added to the project by hand.
Tests
    build/gridbots_tests           # rules: movement, walls, scans, attacks, simultaneity, mazes
    build/gridbots_evolve_tests    # mutation, selection, confirmation, pruning, resume, settings
    ctest --test-dir build         # both

Command line reference
Run `gridbots` with no arguments for the built-in help, including the full settings key list.
Command	What it does
`gridbots run a.gb b.gb [c.gb d.gb]`	Run one battle. Give 1 to 4 scripts; repeats are allowed. One bot runs solo until its energy runs out.
`gridbots match a.gb ...`	Run many battles and print totals: points, wins, average placement.
`gridbots evolve start.gb [more.gb] --out DIR`	Start an evolution run from 1 to 4 scripts.
`gridbots evolve --resume DIR`	Continue a run from its folder.
`gridbots check script.gb`	Compile only. Prints the instruction and variable counts, or the error with its line.
`gridbots fmt script.gb`	Print the script in standard form.
`gridbots mutate script.gb --tier micro|local|macro [--seed N]`	Show what one mutation does.
`gridbots map [--seed N]`	Print the maze that a battle with this seed gets.
Common options:
Option	Meaning
`--seed N` or `--seed random`	Random seed (default 1). `random` picks one and prints it.
`--watch [MS]`	`run`: animate in the terminal, MS per tick (default 40).
`--replay FILE`	`run`: write a JSON replay for the viewer.
`--rounds N`	Battles per match (default 100) or per generation (default 200).
`--generations N`	`evolve`: generations this session (default 100). 0 means run until Ctrl+C.
`--threads N`	`evolve` and `match`: worker threads. Default is half the hardware threads.
`--config FILE`	Load `key = value` settings from a file.
`--set KEY=VALUE`	Change one setting, for example `--set w_kill=3`. Repeatable.
`--map open|maze`	Choose the map. Same as `--set map=maze`.
`--damage N`, `--scan-range N`, `--budget N`, `--batteries N`	Shortcuts for rule settings.
Examples:
    gridbots run <bots> --replay out.json       # then open viewer/replay.html and load out.json
    gridbots match <bots> --rounds 300 --map maze
    gridbots evolve a.gb b.gb c.gb d.gb --out runs/mix   # 2-4 scripts all fight in generation 0
    gridbots evolve --resume runs/first --generations 0  # run until Ctrl+C
    gridbots mutate bots/hunter.gb --tier macro --seed 5

Writing a robot
A script is a plain text file, conventionally with the extension `.gb`. The robot runs it from the top,
one action per tick. When the script reaches its last line it starts over from the top.
A complete robot:
    scan ahead 1
    if seen == ENEMY then attack
    elif seen == WALL then turn right
    else move
    end

Syntax
One command per line. A semicolon also separates commands.
`#` starts a comment that runs to the end of the line.
Keywords and names are not case sensitive.
Blocks end with `end`. `if cond then <command>` on one line needs no `end`.
Integers only. Division and remainder by zero are safe and do not crash a script.
Actions
Each action takes exactly one tick and costs 1 energy (every tick costs 1 energy regardless).
Action	Effect
`move`	Move one tile in the direction you face. Fails if blocked.
`turn left` / `turn right` / `turn back`	Rotate 90 degrees left, right, or 180 degrees.
`turn <direction>`	Face an absolute direction: `NORTH`, `EAST`, `SOUTH`, `WEST`, or a number 0 to 3. Any expression works, for example `turn hit_dir`.
`scan ahead N` (also `scan forward N`)	Look N tiles ahead (1 to 10, default 1). Result available next instruction.
`scan at X, Y`	Look at one tile within 10 tiles (square radius).
`attack` / `attack ahead N`	Hit the tile ahead for 100 damage. Range is a rule, currently 1.
`defend`	Take no damage from attacks this tick.
`refuel`	On a battery tile, set energy to full and destroy the battery.
`wait`	Do nothing for a tick.
Free statements
These cost no ticks, but every executed instruction counts toward the monitor budget.
    name = expression            # up to 32 distinct variables; integers; all start at 0
    mem[i] = expression          # 64-slot memory array, persists across ticks
    if cond then <command>       # one-line form
    if cond                      # block form
      ...
    elif cond
      ...
    else
      ...
    end
    while cond
      ...                        # 'break' leaves the loop
    end

Operators: `+ - * / %`, comparisons `== != < <= > >=`, logic `and or not`, parentheses.
Functions:
Function	Result
`rand(n)`	A random integer from 0 to n-1. Deterministic for a given seed.
`abs(n)`	Absolute value.
`min(a, b)`, `max(a, b)`	Smaller or larger of two values.
`dist(x, y)`	Manhattan distance from your position to the tile (x, y).
Read-only sensors
Name	Meaning
`x`, `y`	Your position. (0,0) is the top-left corner and y grows southward.
`dir`	The way you face: NORTH=0, EAST=1, SOUTH=2, WEST=3.
`energy`	Your current energy.
`seen`	Result of your last scan: `EMPTY`=0, `WALL`=1, `BATTERY`=2, `ENEMY`=3. The arena edge reads as `WALL`.
`seen_dir`	If the last scan found an enemy, the direction it faces.
`ok`	Whether your last action worked: the move happened, the attack hit, the battery was taken.
`attacked`	1 if you took damage last tick.
`hit_dir`	The direction the attacker is in.
`tick`, `alive`	The current tick and your alive flag.
`width`, `height`, `maxenergy`	Arena size and the energy cap.
Constants: `EMPTY WALL BATTERY ENEMY NORTH EAST SOUTH WEST`. The word `back` is reserved, so do not use
it as a variable name.
The monitor
A script gets 256 VM instructions per tick (the `budget` rule). If it spends them without reaching an
action, such as in a long loop, the robot idles for that tick (a "strike") and resumes where it stopped
on the next tick. Strikes are scored as a small penalty, so the best scripts stay well inside the
budget. `gridbots check` reports a script's total instruction count; a script with no loops uses
at most that many in one pass.
Tips
Scans read the world as it was at the start of the tick. After `scan ahead 1`, test `seen` on the
next line. It is the previous tick's information by the time you act on it.
A failed `move` costs the tick but tells you something is in the way: test `ok`.
Prefer one action per pass through the script. An `if`/`elif` chain keeps the instruction count low.
Batteries are worth up to 500 ticks of life. Placement is most of the score, and staying alive is
how you place.
Use `gridbots fmt` to normalise a script, and `gridbots check` before every run.
The arena rules
Four robots start on random tiles, facing random directions, with 500 energy each.
Every tick costs 1 energy. At 0 energy a robot is destroyed. The last one standing wins.
20 batteries lie on random tiles. `refuel` on a battery tile sets energy to full and destroys the
battery.
Every action takes exactly one tick.
All robots act simultaneously. Order within a tick:
Scans read the world.
Turns and defends apply.
Moves resolve.
Refuels apply.
Attacks resolve against the new positions.
Upkeep and deaths.
An enemy that steps away from the tile you attacked is not hit, and one that steps in is.
Moves go only the way you face. Walls and stationary robots block. Two robots entering the same
tile, or swapping places, both bounce. Following a robot that is moving away works.
`attack` hits the tile ahead for 100 damage. A target that is `defend`ing that tick takes nothing.
Scan range is 10 tiles. Scans see the world as it was at the start of the tick.
The tunable numbers (damage, ranges, budget, batteries, energy) are in the `Rules` struct in
`src/arena.hpp` and in the settings file; see the settings reference.
Maps and mazes
The map is a toggle: `map = open` (the default) or `map = maze`.
    gridbots run <bots> --map maze --seed 11 --watch
    gridbots match <bots> --map maze --rounds 300
    gridbots evolve bots/hunter.gb --out runs/maze --map maze
    gridbots map --seed 11                  # print the maze a battle with seed 11 gets

A maze is generated from the battle seed through its own seed stream, so the same seed always gives the
same maze, and open arenas are untouched: an open battle plays out exactly as it did before mazes
existed. The generator places Pac-Man style pieces (bars, L and T shapes, blocks, posts) in one quarter
of the arena and mirrors them into the other three, so no corner is favoured. Pieces never touch, which
leaves corridors at least one tile wide. The outer ring is always open, and any pocket that cannot be
reached is filled in, so every open tile is reachable.
Setting	Default	Meaning
`map`	open	`open` or `maze`
`wall_density`	25	Target percent of wall tiles, 0 to 35 (mazes fill up at about 30)
`map_seed`	0	0 gives a new maze every battle. Any other number uses that one maze in every battle.
How walls affect play:
Moving into a wall fails, like moving off the edge (`ok` is 0 and the tick is spent).
Walls block sight. `scan ahead` and `scan at` report `WALL` if a wall is in the way, including a
diagonal line squeezing between two walls that touch at a corner. Scripts that already check
`seen == WALL` for the arena edge handle maze walls with no changes.
Attacks do not pass through walls (this only matters if `attack_range` is above 1).
Robots and batteries never start inside a wall.
A new maze every battle evolves scripts that navigate in general. A fixed `map_seed` evolves scripts
that learn one maze, which can produce routes that look planned.
Evolution mode
Evolution is the second half of the game. Start with one to four scripts and let the engine improve
them automatically.
    gridbots evolve bots/hunter.gb --out runs/first --generations 2000
    gridbots evolve --resume runs/first --generations 0

One generation
The champion (the elite) fights three children in `rounds` battles (default 200). The children come from
three mutation tiers:
Child	Tier	Edits
1	micro	1 number, comparison, constant, operator or turn direction
2	local	1 to 2 statement edits: insert, delete, replace, guard with an `if`, swap, add a variable
3	macro	3 to 5 edits, including duplicating blocks, reordering `if`/`elif`, wrapping in `while`, adding `scan at` checks, and adding or unwrapping blocks
Every mutant is a normal readable script, validated by the compiler before it fights.
Selection
All four fight in the same battles, so each round gives a paired score difference between a child and
the champion. A child takes over only if its average lead is above `margin` points per round and above
`confidence` standard errors (default 2). This stops children that are merely lucky from replacing the
parent.
Outsider gauntlet
Without an outside reference, children are only measured against their own near-copies. Fitness is then
relative, and a lineage can get worse against everyone else while still winning its family battles. The
gauntlet fixes this: each contestant also fights alone against three fixed outsider bots on the same
seeds. Fitness is a blend of the family lead and the gauntlet lead, set by `outsider_weight`.
Confirmation
A child that passes selection is re-tested on `confirm_rounds` fresh battles it was not selected on. It
takes over only if it leads again, by `confirm_confidence` standard errors. This removes the winner's
curse: a child chosen on 200 battles always looks a little better on them than it really is.
Pruning
Every `prune_every` generations, if the champion changed, the engine deletes dead code: statements
removed, blocks unwrapped, branches dropped, but only where `prune_rounds` test battles play out exactly
the same, tick by tick. Pruning therefore never changes behaviour on those battles, and it keeps scripts
from bloating. A pruned champion gets a new id with tier `prune`, and its removals are listed as edits.
Pruning is only as safe as its test battles are thorough, since rarely used fallbacks can be removed if
they never ran. Raise `prune_rounds` for long runs.
Benchmark
Every `bench_every` generations (default 25) the champion is benchmarked against hunter, scavenger and
camper on a fixed set of seeds (`bench_rounds`). The in-generation score is only relative to siblings, so
the benchmark is the absolute measure of progress.
Run folder
    settings.cfg         every setting, including the master seed
    state.txt            where to resume
    champion.gb          the current champion (load it in the GUI or with `run`)
    champions/           every champion when it took over or was pruned, with its edits in a header
    log.csv              per generation: points per round, wins, kills per slot, benchmark, outsider
                         points per slot, confirmation (slot, passed, fresh lead), statements pruned
    lineage.csv          every genome: id, parent, generation, tier, edits
    settings_history.txt changes applied to a stopped run in the GUI
    replays/             JSON replays when replay_every is above 0

A resumed run keeps its own settings. Only `--threads` can change on the command line.
Performance
Evolution is CPU bound. Threads default to half the hardware threads, which measured as fast or faster
than using every core, and leaves the machine usable. In the GUI, evolution threads run at below normal
priority. Use `--threads N` or the Threads box to change it. The thread count never changes results.
Scoring
Fitness is the average of per-battle scores. All weights are adjustable.
Setting	Default	Meaning
`w_place`	5,3,1,0	First to fourth place, split evenly between tied robots
`w_kill`	2	Per kill
`w_damage`	0.01	Per damage point (1.0 per hit)
`w_refuel`, `refuel_cap`	0.5, 4	Per refuel, capped
`w_survival`	0.001	Per tick survived
`w_strike`, `strike_cap`	-0.05, 50	Per monitor strike, capped
The small refuel and survival terms exist so bots do not evolve into passive turtles.
Windows GUI
`gridbots_gui.exe` has four tabs.
Battle: load four `.gb` scripts; play, step and reset; a Random button for the seed; a `Map`
button that toggles open arena and maze; five speeds; save a replay. When a battle ends, each card
shows its place and points using the Scoring tab weights.
Evolve: `New run`, `Resume run...` (pick a run's `state.txt`) and `Start: ...` (battle slot 1, all
four battle bots, or a `.gb` file). `Auto-run` keeps evolving until you press `Stop`; it is the idle
mode, and every generation is saved, so closing the window loses nothing. `Step 1 gen` runs a single
generation. While it runs, the arena plays real battles from the newest generation. The panel shows
the champion, takeovers per mutation tier, confirmation rejections, prune passes, the latest benchmark
and outsider score, a benchmark chart, and recent events. `Watch gen` copies the latest generation's
first battle to the Battle tab exactly as it was scored. `Champ > Battle` puts the champion in battle
slot 1.
Code: the champion's script, read-only, with syntax colours and line numbers. Lines new since the
previous champion are highlighted, and the header shows the mutation edits and a +added/-removed line
count. `< Older` and `Newer >` step through every champion of the run, and `Save .gb` writes the shown
script to a file.
Scoring: every scoring weight, the selection settings, the arena rules and the map settings, with
Apply, Defaults, Load .cfg and Save .cfg. Applied values are used by battles and new runs. A loaded
run keeps its own settings unless you apply them to it while it is stopped; that change is logged in
`settings_history.txt`.
Runs made in the GUI go in `runs\` next to the exe and use the same format as the command line's, so
either can resume the other's runs. A new run uses the map setting in effect when it starts.
Do not keep a project or its `runs\` folder in a cloud-sync folder such as OneDrive while working. Sync
clients can back up and restore files mid-run.
The GUI is Windows only. On other systems, use the command line and the HTML viewer.
Replay viewer
`viewer/replay.html` is a single self-contained file. Open it in any browser and load a JSON replay made
with `gridbots run ... --replay out.json`, a GUI `Save replay`, or a run's `replays/` folder. It shows the
arena, walls, robots with facing and energy, batteries, and scan and attack targets, with play, pause,
stepping, a speed control and a scrubber. `viewer/replay_maze_sample.html` and `viewer/replay_sample.html` have battles
already embedded.
Replays are plain JSON: a header with the arena size, bot names, and any `walls` list, followed by
per-tick robot states and events. They are easy to consume from other tools.
Settings reference
Settings are `key = value` lines in `settings.cfg`, a `--config` file, or `--set KEY=VALUE`. Lines starting
with `#` are comments.
Key	Default	Meaning
`seed`	1	Master seed
`rounds`	200	Battles per generation
`threads`	0	Worker threads (0 means half the hardware threads)
`margin`	0	Minimum lead in points per round for a takeover
`confidence`	2.0	Standard errors a child's lead must clear
`outsider`	hunter	Outsider bot(s): hunter, scavenger, camper, wanderer, a `.gb` path, or up to 3 comma separated
`outsider_rounds`	50	Gauntlet rounds per generation (4 battles each). 0 is off
`outsider_weight`	0.5	Share of fitness from the gauntlet (0 to 1)
`confirm_rounds`	200	Fresh battles to confirm a takeover. 0 is off
`confirm_confidence`	1.0	Standard errors the fresh lead must clear
`prune_every`	25	Generations between prune passes. 0 is off
`prune_rounds`	100	Test battles per attempted deletion
`bench_every`	25	Generations between benchmarks
`bench_rounds`	100	Battles per benchmark
`replay_every`	0	Save a replay of round 1 every N generations (0 is off)
`w_place`	5,3,1,0	Placement points, first to fourth
`w_kill`, `w_damage`	2, 0.01	Kill and damage weights
`w_refuel`, `refuel_cap`	0.5, 4	Refuel weight and cap
`w_survival`	0.001	Per tick survived
`w_strike`, `strike_cap`	-0.05, 50	Monitor strike penalty and cap
`max_statements`, `max_depth`	150, 8	Limits on mutated script size and nesting
`attack_damage`	100	Damage per hit
`attack_range`	1	Maximum attack distance
`scan_range`	10	Maximum scan distance
`budget`	256	VM instructions per tick
`batteries`	20	Batteries per battle
`start_energy`, `max_energy`	500, 500	Starting and maximum energy
`map`	open	`open` or `maze`
`wall_density`	25	Maze wall percentage, 0 to 35
`map_seed`	0	0 is a new maze every battle
`gridbots` with no arguments prints the authoritative list for your build.
Reproducibility
One master seed reproduces a whole run exactly, on any thread count, stopped and resumed or not. Each
battle seed is split into separate streams: map, spawns, batteries, each robot's random numbers, and
the evolution streams for rounds, mutation, ordering, benchmarking, outsiders, confirmation and pruning.
New features add streams rather than reusing old ones, so an existing seed keeps producing the same
results. Open maps were verified byte-identical before and after mazes were added.
Sample bots
File	Idea
`bots/hunter.gb`	Patrols, checks the tile ahead every step, strikes anything it finds, picks up batteries it passes.
`bots/scavenger.gb`	Probes random tiles for batteries when energy runs low, remembers where one is, walks there. Fights back if hit.
`bots/camper.gb`	Never moves. Spins scanning the tile ahead, counters anything adjacent, defends after being hit.
`bots/wanderer.gb`	Random walk, swings at whatever blunders into its path.
`bots/rational.gb`	Hand-designed for open arenas and mazes. Sweeps four straight lines with `scan at`, fetches batteries it sees, relocates along the longest open line, and hits back when attacked.
`bots/rational_evolved.gb`	`rational.gb` after 300 generations of maze evolution. The one real change treats a spotted enemy like a battery, turning the forager into a hunter.
Evolved bots tend to score far higher against weak opponents than against strong ones, because they learn
exactly what they were measured against. The outsider gauntlet and a stronger outsider such as
`rational.gb` help guard against this.
Project layout and tests
    src/lang.*     lexer and compiler to bytecode
    src/ast.*      script syntax tree and printer
    src/vm.*       resumable VM with the monitor
    src/map.*      maze generator
    src/arena.*    world, simultaneous resolution, walls, ranks
    src/replay.*   JSON replay writer
    src/mutate.*   mutation tiers and prune simplifications
    src/score.*    scoring weights and the settings format
    src/evolve.*   evolution engine: selection, gauntlet, confirmation, pruning, run folders
    src/seed.hpp   seed stream ids
    src/main.cpp   command-line tool
    src/gui_main.cpp  Windows GUI
    viewer/        replay.html and sample replays
    bots/          sample scripts
    tests/         rule tests and evolution tests

The engine is a static library (`gridbots_core`), so other front ends can link it directly.
Contributing
Issues and pull requests are welcome. Before sending a change:
Build with warnings on and run both test programs.
Keep results deterministic. A change must not alter the output of an existing seed unless that is the
point of the change; if it must, use a new seed stream.
Add a rules or evolution test for new behaviour.
Keep the engine free of third-party dependencies.
Ideas on the roadmap: a league with a hall of champions and rating system, multiple lineages evolving in
parallel, teams and communication between robots, and an idle-game layer on top of long evolution runs.
License
Copyright (C) 2026 Curtis.
GridBots is free software: you can redistribute it and modify it under the terms of the GNU General
Public License as published by the Free Software Foundation, either version 3 of the License, or (at your
option) any later version.
GridBots is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the
implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public
License for more details.
The full license text is in the `LICENSE` file, or see https://www.gnu.org/licenses/.
Scripts you write for GridBots and the evolved champions it produces are your own work and are not
covered by this license merely because the engine produced or ran them.
