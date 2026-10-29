# Accessibility test scripts

Scripted playthroughs for the screen-reader layer. Each script drives the game with virtual
controller input and accessibility hotkeys, and everything spoken is written to `access_log.txt`.
The command list is at the top of `pc/src/pc_access_script.c`.

Run them from a separate test folder (with its own `rom/`, `shaders/` and `save/`) so your real
saves and settings are never touched, and keep the game hidden and silent:

```bash
cd /path/to/testrun
/path/to/AnimalCrossing.exe --hidden --mute --access-mute --access-script /path/to/t8_regress.txt
```

The Linux build runs the same scripts headless in Docker (Xvfb, software OpenGL, a PulseAudio null sink
and Speech Dispatcher, so nothing reaches your speakers). Put the script in the test folder; `shaders/`
is copied there automatically:

```bash
pc/tools/linux/docker_run.sh /path/to/testrun --verbose --access-script t8_regress.txt
```

Natively on Linux, a test folder without its own `rom/` makes the game switch to the executable's folder
(where `access_log.txt`, `save/` and `settings.ini` then go). A relative `--access-script` path is still
read from the folder you started in, but the safe setup is the same as on Windows: a test folder with its
own `rom/`, or an absolute script path.

Use the normal frame limit (not `--no-framelimit`): dialogue runs in real time, so frame-based
waits break when the game runs uncapped. Prefer `wait_speech` / `mash ... "text"` over fixed waits.

`press` and `stick` each wait until they are done, so they can't overlap. To keep a button down while
the stick moves (grabbing and pushing, pulling or turning furniture), use `hold`, which returns at
once; `release` ends it early. A `press` given during a hold only starts after the hold ends.

```text
# touching the middle of a piece's south side, facing north: A down for 150 frames
hold A 150
wait_speech "Grabbed" 60
# push north: "Moved ... north" or "Can't push ... north"
stick 0 80 40
wait 30
# push fully east: "Turned ..., now facing ..." or "Can't turn ..."
stick 80 0 40
release
```

Comments (`#`) must be on their own line.

| Script | What it checks |
|--------|----------------|
| `t1_boot_title.txt` | Boot, title menu narration, help, repeat |
| `t2_new_game.txt` | K.K. Slider's setup dialogue |
| `t3_intro.txt` | Train with Rover, name and town entry, arrival |
| `t4_map.txt` | Dumps the town's walkability and reachability map (`dump_map`) |
| `t5_walk.txt` | Long auto-walks with `walk_to` |
| `t6_track.txt` | Object tracker: farthest object per category, End, unreachable objects |
| `t7_plan.txt` | Planner vs. reachability consistency (`plan_test`) |
| `t8_regress.txt` | Regression: intro, F1 help at the station, tracker walks, fallback walk |
| `v1_fixture.txt` | From the save fixture: bridge, post office door, mailbox |
| `v2_bridge_signs.txt` | From the save fixture: diagonal bridge both ways, stepping a whole tracker category |
| `new_game_full_save.txt` | New game to a written gyroid save (town is random, so it can need tweaks) |

`fixture_save/` is a save made by the playtests (town and player "! !", house bought, part-time job
step 2, one villager met so the gyroid saves). Copy it into the test folder's `save/` before a run;
loading rewrites it. Scripts using it start with `press A` on the title and `mash A 60 "acre" 80`.

Research notes and the implementation brief are in `docs/accessibility/`.
