# Accessibility guide (screen reader support)

This port includes a built-in accessibility layer so blind and low-vision players can play Animal Crossing
from the first boot to every daily activity. It speaks through your screen reader (NVDA, JAWS and others) or
the Windows voices (on Linux, Speech Dispatcher), and adds sound cues for navigation, fishing, bugs and more.
It is inspired by [Stardew Access](https://github.com/khanshoaib3/stardew-access).

Speech works out of the box. It is on by default and uses
[Prism](https://github.com/ethindp/prism), which picks the best available output automatically:
NVDA, JAWS, other screen readers, then the Windows OneCore or SAPI voices. On Linux, see [Linux](#linux).

## Setup

1. Start `AnimalCrossing.exe`. You'll hear "Animal Crossing accessibility loaded. Press F1 for keys."
2. The first time, the game says it needs your own Animal Crossing (USA) disc image and opens a standard file
   window: choose the `.iso`, `.gcm` or `.ciso` file (or type its full path and press Enter). The game checks
   it, says what is wrong if it is another game or version, and copies it into the `rom` folder. You can also
   put the file in the `rom` folder yourself before starting.
3. Optional, for 3D headphone audio: run `pc/tools/fetch_steamaudio.ps1` (or copy `phonon.dll` from the
   Steam Audio 4.8.1 SDK, `lib/windows-x86`) next to the game and press **F8**.

### NVDA tips

- Turn off **Speak typed characters** and **Speak typed words** in NVDA's keyboard settings, or use a
  configuration profile for the game, so your movement keys don't interrupt speech.
- Left Shift is the game's B button. If pressing it silences NVDA, that's NVDA's normal behaviour;
  the game's own speech is not lost — press **R** to hear the last line again.
- Sleep mode (NVDA+Shift+S) is not needed; the game speaks for itself.

## Linux

The Linux version (see [Building on Linux](README.md#building-on-linux)) has the same speech, keys, sounds and
settings. Start `AnimalCrossing` instead of `AnimalCrossing.exe`.

- Speech goes through Speech Dispatcher, so the `speech-dispatcher` package must be installed (most desktops
  include it; the game starts it if it isn't running). The 32-bit client library comes with the game. If the
  game is silent, check that `spd-say hello` speaks.
- The game uses Speech Dispatcher's default voice, rate and pitch: change them with `spd-conf` or in
  `~/.config/speech-dispatcher/speechd.conf`.
- Orca is not needed. It can keep running: the game speaks over its own Speech Dispatcher connection.
- **F9** reconnects speech, for example after Speech Dispatcher was restarted.
- If the 32-bit sound or OpenGL library the game needs is missing, it says so ("could not start: no sound
  device" or "could not start the graphics") before it closes. The packages to install are listed under
  [Running](README.md#running).
- 3D audio works the same way and is also off by default: run `pc/tools/fetch_steamaudio.sh` before building
  (it builds `libphonon.so` from the Steam Audio 4.8.1 source, so it runs on any 64-bit x86 PC), then press **F8**.
  Do not use `lib/linux-x86/libphonon.so` from Valve's SDK instead: it needs a processor with AVX-512, and on
  others the game says "3D audio unavailable" and keeps normal stereo.

## Game controls (keyboard defaults)

| Key | Game button |
|-----|-------------|
| W A S D | Move (stick) — up is north |
| Right Shift (hold) | Walk slowly while moving, to sneak up on bugs and fish |
| Arrow keys | Camera (C-stick) |
| Space | A (talk, pick up, confirm) |
| Left Shift | B (cancel, run while held) |
| X / Y | X / Y |
| Enter | Start (open your pockets / menus) |
| Q / E | L / R |
| Z | Z |
| I J K L | D-pad (switch tools) |
| Escape | PC pause menu (settings, quit) |
| Tab | Type with your keyboard in text boxes (names, letters) |

Game keys can be changed in `keybindings.ini`.

## Accessibility keys

### Speech
| Key | Action |
|-----|--------|
| R | Repeat the last thing spoken (press again quickly for older lines) |
| C or Alt+C | Read the current dialogue page or selected menu item again, with details |
| F1 | Help for the current screen (press twice for more keys) |
| F2 | Stop speaking |

### Information
| Key | Action |
|-----|--------|
| T | Time, date, season and weather |
| B | Bells in your wallet, savings and loan |
| G | Where you are (building, room, or town acre) |
| Alt+G | Exact tile coordinates |
| H | Equipped tool, held item and clothes |
| P | What's in your pockets |
| V | Villagers living in town and where they are |
| N | Today's events, holidays and visitors |
| U | Mail in your mailbox |
| M | Museum progress |
| O | Favours and errands you're doing |

### Around you
| Key | Action |
|-----|--------|
| F | What is in front of you |
| Alt+F | What you're standing on |
| Ctrl+F | Things within a few tiles |
| Ctrl+Arrow keys | Move the look cursor one tile (up is north) |
| Ctrl+Enter | Walk to the look cursor |
| Ctrl+Backspace | Put the look cursor back in front of you |

### Object tracker
The tracker lists everything nearby by category: villagers, special characters, buildings and doors, items on
the ground, trees, flowers, rocks, buried spots, signs, furniture, bugs, fish, landmarks and your markers.

| Key | Action |
|-----|--------|
| Ctrl+Page Up / Page Down | Previous / next category |
| Page Up / Page Down | Previous / next object (nearest first) |
| Home | Where the selected object is and how far |
| End | Walk to the selected object |
| Backspace | Stop walking |
| ` (grave accent) | Sort by distance or alphabetically |
| Alt+1 … Alt+0 | Markers: tap to hear, double tap to save your spot or walk to it, triple tap to clear |

### Toggles
| Key | Action |
|-----|--------|
| F5 | Automatic announcement of the tile in front of you |
| F6 | Radar pings for nearby objects |
| F7 | Step movement (one tile per key press) |
| F8 | 3D headphone audio (HRTF) |
| F9 | Restart speech (if your screen reader was restarted) |
| F10 / F11 | Cue volume down / up |
| F12 | Verbosity: terse, normal, verbose |

## Sounds

| Sound | Meaning |
|-------|---------|
| Dull thump | You walked into something |
| Falling tone | Water ahead |
| Low triangle blip | Cliff or edge |
| Three sharp beeps | A fish bit — press Space now |
| Soft blip | A fish is nibbling (don't press yet) |
| Two rising tones | You arrived where you were walking |
| Buzz | Couldn't get there / can't do that |
| Rising sweep | Warning (bees, danger) |

Beacons rise in pitch for things to the north, sound muffled for things to the south, and are panned left
and right. With 3D audio on, they come from their real direction.

## 3D audio (HRTF)

3D audio is **off by default**. When you turn it on (F8 or the Access tab in Settings), the whole game is
rendered for headphones with Valve's Steam Audio: villagers, footsteps, bugs, the river and the sea come from
their actual direction, including in front and behind, and music and menu sounds play from virtual speakers in
front of you. If `phonon.dll` (Linux: `libphonon.so`) is missing, the game says so and keeps normal stereo.

## Settings

All options are in the **Access** tab of the Settings menu (Escape, Settings) and in `settings.ini`:

| Setting | Default | Meaning |
|---------|---------|---------|
| `access_speech` | 1 | Speech on or off |
| `access_cue_volume` | 80 | Volume of accessibility sounds (0-100) |
| `access_facing_read` | 1 | Announce what's in front of you automatically |
| `access_beacons` | 0 | Radar pings |
| `access_step_mode` | 0 | Step movement |
| `access_verbosity` | 1 | 0 terse, 1 normal, 2 verbose |
| `access_interrupt_dialog` | 1 | New dialogue pages interrupt speech (0 = queue them) |
| `access_fishing_assist` | 0 | 0 sound cue only, 1 longer bite window, 2 automatic hook |
| `access_spoilers` | 0 | Reveal hidden things (what's buried, what's in trees) |
| `access_log` | 0 | Write everything spoken to `access_log.txt` |
| `hrtf` | 0 | 3D headphone audio |
| `hrtf_virtual_speakers` | 1 | Music and menu sounds through virtual front speakers |
| `hrtf_volume` | 100 | 3D audio source volume (0-200) |
| `hrtf_elevation` | 30 | How much above/below is applied (0-100) |
| `hrtf_interpolation` | 1 | 0 nearest, 1 smooth |

## For developers

The layer lives in `pc/src/pc_access_*.c` with the contract in `pc/include/pc_access_internal.h`.
Run `AnimalCrossing.exe --access-script test.txt --access-mute` to play scripted input and record everything
spoken to `access_log.txt` (see the command list at the top of `pc/src/pc_access_script.c`).
`prism.dll` is a 32-bit build of Prism (MPL-2.0) made with `pc/tools/build_prism_x86.ps1`; Steam Audio
(Apache-2.0) is fetched with `pc/tools/fetch_steamaudio.ps1`. On Linux, `libprism.so` and the Speech
Dispatcher client bundled with it come from `pc/tools/build_prism_linux_x86.sh`, `libphonon.so` from
`pc/tools/fetch_steamaudio.sh`, and `pc/tools/linux/docker_run.sh` boots the game headless in Docker for tests.
