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

Use the normal frame limit (not `--no-framelimit`): dialogue runs in real time, so frame-based
waits break when the game runs uncapped. Prefer `wait_speech` / `mash ... "text"` over fixed waits.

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
