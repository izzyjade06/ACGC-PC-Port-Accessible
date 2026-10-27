# Playtest stage: letters

All runs were hidden and muted, from C:/Users/<user>/AppData/Local/Temp/claude/C--Users-user-ACGC-PC-Port/e1f6ca80-166f-496b-bfbd-191e0ec1d952/scratchpad/pt_letters, using a fresh save/ copy each time. I did not build anything or edit any repo file, and I did not touch bin/save. Each log is saved as rN_access_log.txt next to its rN.txt script.

Which save each part used:
- Fixture (r1, r6): mailbox and bulletin board.
- Copy of pt_shop/stage4 (r2-r5, r7-r10): the letter. The fixture has no stationery and 0 Bells, so it cannot write a letter. stage4 is the same fixture town after the shop tester advanced the part-time job to "write a letter to Teddy". Tom Nook gives simple paper at that step.

Mailbox: the fixture mailbox is empty on day 1 ("Mailbox, 0 letters", U says "Mailbox empty."). No save anywhere has received mail, and the clock cannot be moved forward. So I tested read mode with my own written letter: on the mailbox screen, letters get "Read, Grab, Throw Away, Quit". In the pockets an unsent letter only offers "Rewrite, Grab, Throw Away, Quit".

Letter: wrote "hi" plus a second line to Teddy. Tested the greeting line, address book re-entry, the signature, the Rewrite path, cancelling, the Is this OK? box and reading the letter back. Then mailed it at the post office through Pelly ("Mail a letter"). After the dialog closed, "Job step done. Report back to Tom Nook." was spoken (r10, frame 7068).

Bulletin board: posted, tried Rewrite, filled the post until the warning appeared, tried Throw it out, re-opened, and turned pages with the stick.

The binary is from 08:29. pc_access_menu.c, menu_other.c, tracker.c and scenes.c were edited after that (around 16:2x), so some findings may already be fixed in source but not in the binary. pc_access_editor.c (08:06) is older than the binary, so the editor findings apply to current code.

Script notes (not bugs):
- Pelly's "Would you like to mail more letters?" page needs an A press before its choices appear.
- Pressing A on the open board starts a new post.
- Pressing B on the recipient name in the greeting is a backspace.

## [major] "Letter written." is cut off 21 frames later by the pockets cursor re-read
- module: menu
- evidence: r2: [10202] SAY! Letter written. -> [10216/10223] MENU focus 15->12->1 (returning 1) -> [10223] SAY! Empty (cursor on the now-empty paper slot). Same in r3 [7099]/[7120] and r7 [8082]/[8103]. Both lines are interrupts, so a screen reader stops after about 0.35 s and the player hears 'Empty' instead of the result. In on_focus(), when returning=1, the cursor is re-read with an interrupt even though another module (the editor) has just spoken a result. Only the 'Closed' path checks foreign_frame/FOREIGN_RECENT_FRAMES.
- suggestion: When focus returns to an owned overlay within FOREIGN_RECENT_FRAMES of a foreign overlay (editor or menu2) speaking a result, queue the cursor re-read without PCA_F_INTERRUPT, the same way the Closed path already does. Optionally add where the letter went: 'Letter written. It's in your letters, slot 1.'

## [major] Post office: 'Arrived, Post office' then a false 'Could not reach the door', although A enters
- module: tracker
- evidence: r2 [12024] NAV reached 36,26, [12027] SAY! Arrived, Post office / TRACK approach mode=2 point=(1500,1030) yaw=6000 win=1C00 rad=18, [12044] TRACK approach end: stalled far, SAY Could not reach the door, then [12200] 'Post office door, press Space facing north-east'. r5 shows the same ([12882]-[12899]), and then mash A at [12961] entered: [13121] SCENE 14 'Post office'. Other testers' logs (pt_town r2/r3, pt_shop sE1/sE2) contain the same 'stalled far' at the same point. The door approach target for POST_OFFICE (struct_door(si,-40,50,0x6000,18,1)) cannot be reached from where the walk ends, but the door works from there.
- suggestion: Fix the POST_OFFICE door offset/radius. Or, for approach=2 (press A) targets, test whether A would work (item_in_front or door-facing check) before reporting failure, and in that case say 'At the post office door, press Space'. Note: tracker.c was edited after the binary was built, so check this again after rebuilding.

## [minor] Rewriting an unsent letter speaks a spurious 'Choose an addressee...' and 'Back to the letter'
- module: editor
- evidence: r4: pockets letter popup 'Rewrite' -> [7758] SAY! Choose an addressee. Press Space to open the address book, Left Shift to cancel. / ADDRESS focus proc=1 -> [7759] SAY! Back to the letter -> [7759] SAY! Letter to Teddy. Body, up to 6 lines: hi p... REWRITE opens ADDRESS with mAD_OPEN_WAIT, which immediately opens the editor. update_address treats that as a normal START focus and then as a return from the address book.
- suggestion: In update_address, skip the START announcement and the 'Back to the letter'/'To X' line when menu_info[ADDRESS].data0 == mAD_OPEN_WAIT, or when the editor opens on the same frame. Let ed_announce_open speak alone, perhaps prefixed with 'Rewriting letter.'

## [minor] Letter read-out runs greeting, body and signature together and drops line breaks
- module: editor
- evidence: r5 [8612] SAY! Letter from ! !. To Teddy hi p from ! !. Press Space to close. C: [9016] 'Letter from ! !. On simple paper. To Teddy hi p from ! !.' The body was 'hi' + new line + 'p'. bd_letter_text joins the parts with a single space, and game_text turns new lines into spaces. The editor's C does the same: 'Body: hi p' (r3 [4345]).
- suggestion: Put a sentence break between the greeting, body and signature (for example end each part with '.' or ',' if it has no punctuation). Turn body new lines into a pause ('. ') instead of a space, at least in read mode and in the editor's full read.

## [minor] Mailbox: a held letter can't go into the mailbox, but the only feedback is the edge tone and the help implies it can
- module: menu
- evidence: r5 [10082] SAY! Holding letter from ! ! -> stick left -> [10148] MENU edge dir=3 (no speech) -> L -> [10210] 'Placed letter from ! !' (back in the same slot). U still says 'Mailbox empty.' r7 [9548]/[9616] edge twice. Help tap 1 [8883]: 'Its 10 letters are on the left, your 10 letters on the right; A and D move across'. Tap 2: 'Holding a letter, Space drops it into a slot.' The game (m_tag_ovl.c mTG_move_cursol_between_table_mailbox) only moves left when mTG_check_hand_condition is true, i.e. the hand is empty.
- suggestion: When the hand holds something and the cursor is on your letters pushing toward the mailbox, say 'Letters can't be put into the mailbox; you can only take them out' instead of the edge bump. Say the same in the F1 text.

## [minor] Moving from pocket items into the letters gives no position, so the new letter is hard to find
- module: menu
- evidence: r3 [7366] RIGHT from item slot 5 -> 'Empty letter slot' (tbl=1 idx=4), then 'Empty letter slot' idx 5, then 'Items page tab'. The written letter is in slot 1, two rows up (r4 [7424] idx 2, [7454] idx 0 'Letter to Teddy...'). The letter grid is 2x5 and you enter it at row 3. At verbosity 1 nothing tells the player that.
- suggestion: On entering the letter table, say 'Letters, slot 5 of 10' (or 'row 3'). When the letter table has letters, add 'letters above' or the nearest occupied slot. Keep the slot number at verbosity 1 when the table changes.

## [minor] Address book with one page: A/D and W at the top do nothing silently, and the hint and C say '1 pages'
- module: editor
- evidence: r7 [3924] RIGHT, [4030] LEFT, [4136] UP: no speech, no movement. C at [4202]: 'Choose an addressee. Neighbors: Huggy, 1 of 6. 1 pages. W and S choose, A and D turn the page...' (pc_access_editor.c:1951). The opening hint always says 'A and D turn the page' ([3769]).
- suggestion: Use the edge cue, or say 'Only one page', for page keys when page_count is 1. Drop the page-turn hint and fix the plural ('1 page'). Re-entry from the greeting says 'Choose a new addressee' while C says 'Choose an addressee'; make them match.

## [minor] Capacity and whitespace read-back can mislead
- module: editor
- evidence: r7: the greeting refused more spaces with the warning ([6058] 'You don't have room to write any more.'), but C at [6409] says '21 of 24 characters used'. The greeting line is limited by pixel width (112 px), not by 24 characters. C also reads 'Greeting line: To Teddy', hiding 18 leading spaces. r6: after about 190 leading spaces, C [6068] says 'Text: ok. Line 6 of 6 ... 6 lines used.' Also the grammar '1 lines used' (pc_access_editor.c:735, e.g. r1 [7631]).
- suggestion: For width-limited single-line fields, say 'full' or measure the remaining room in pixels instead of input_length. In the full read, mention leading or trailing blank space ('starts with 18 spaces') or blank lines. Fix the singular 'line'.

## [minor] Silent no-ops in the letter editor (Down on the signature, Backspace at the start)
- module: editor
- evidence: r2 [8592]-[8776]: DOWN pressed 5 times on the signature, no speech. r2 [9319]/[9355]: B on an empty body, no speech. r7 [7448]: B at caret 0 of the signature, no speech. r7 [7797]: DOWN on the signature, no speech. Up and Down switch fields, so a blind player cannot tell 'last part' from 'nothing happened'.
- suggestion: Play the edge cue or say 'Signature is the last part' / 'start' when a caret, field or backspace command is not processed, the same way 'No new line here' already works.

## [minor] Send-letter screen: Space on an empty slot says only 'Can't'
- module: menu
- evidence: r5 [14719]-[14775] and r10 [7304]/[7430]: 'SE error buzzer (menu 1)' -> 'SAY! Can't', cursor on 'Empty letter slot' in 'Send which letter?' after the only letter was sent. Current pc_access_menu.c buzz_reason has 'That slot is empty. You have no letters' for this case, but the binary (built 08:29, menu.c edited 16:24) says 'Can't'.
- suggestion: Rebuild and re-check. If 'Can't' remains, tag_level() is probably non-zero (stale tag state after the inventory re-opens), so it returns before the table switch.

## [minor] C re-reads a closed mailbox or bulletin board (binary)
- module: menu
- evidence: r1 [4876] after the mailbox closed ('Closed' [4766]), C says 'Empty. Mailbox slot 2 of 10'. r6 [10640] after the board closed ([10529] 'Closed'), C re-reads the whole board. Current source (menu.c on_close and menu_other.c on_submenu_gone) calls pca_set_context_text("") on close, so this is probably fixed in source but not in the 08:29 binary.
- suggestion: Rebuild. Check that C in the field after closing a menu falls back to surroundings or location.

## [minor] Mailbox approach: 'Arrived, Your mailbox' but F says 'Stone' and gives no 'press Space' hint
- module: world
- evidence: r1 [3423] SAY! Arrived, Your mailbox / TRACK approach yaw=0000 -> [3465] F: 'Stone'. A then opened the mailbox ([3617]). The bulletin board gets 'Bulletin board, press Space facing north' ([5408]).
- suggestion: When the player stands in the mailbox's take-mail zone (aMBX_check_take_mail: SE/SW within 38 degrees), have F and the arrival say 'Your mailbox, press Space' instead of the tile underfoot.

## [minor] Mailbox slots and your letter slots are named almost the same
- module: menu
- evidence: r1 [3631] 'Empty' (mailbox slot 1), [4426] 'Empty' (mailbox slot 2), [4472] stick right -> 'Empty letter slot' (your letters), [4510] back -> 'Empty'. Only C adds 'Mailbox slot 2 of 10'. Crossing between the two grids gives no announcement of which side you are on.
- suggestion: Announce the side when the table changes ('Your letters, slot 1, empty' / 'Mailbox, slot 2, empty'), or use 'Empty mailbox slot' vs 'Empty letter slot'.

Worked:
- Tracker Signs category finds 'Your mailbox' and 'Bulletin board' by name; End walks there; arrival is announced; the board says 'Bulletin board, press Space facing north'.
- Mailbox screen: 'Mailbox, 0 letters' on open, cursor slots read, C gives 'Mailbox slot N of 10', F1 tap 1 and tap 2 help are accurate, 'Closed' on exit; U (mail) and P (pockets) hotkeys report correctly.
- Bulletin board: opens with 'Bulletin board, N posts. Post N of N, <date>: <text>'; stick paging speaks 'Post k of N, date: text'; down jumps to the oldest post and up to the newest; F reads the post; the new post appears as newest after re-opening (r6 [8718] 'Post 5 of 5 ... !hi').
- Editor open announcement names the purpose and capacity ('Bulletin board post, up to 6 lines' / 'Letter to Teddy. Body, up to 6 lines: empty'), the keyboard page and key, and the Tab/F1 hints; F1 tap 1 lists every key with the real bindings; F1 tap 2 gives reading keys.
- On-screen keyboard: every stick move speaks the key (q, a, s ... 'capital H', 'new line', 'exclamation mark'); A echoes the typed character; R 'space'; B 'capital H deleted'; L 'Capitals and numbers, capital I' / 'Lowercase'; Y 'Symbols' / 'Marks' / 'Letters'; Z 'Alphabetical' / 'QWERTY layout'; X 'inverted exclamation mark'.
- Caret: D-pad left/right speaks the character at the caret; up/down speaks 'Line 1: hi' and field switches ('Greeting line: To Teddy', 'Body, up to 6 lines: hi!', 'Signature: from ! !'); the recipient name in the greeting is spoken as 'recipient Teddy'; moving onto it opens 'Choose a new addressee...' and B returns 'Back to the letter'.
- C read-back in the editor: the whole letter (greeting, body, signature), which part is being edited, line/character position and lines used.
- Refusals are spoken: 'No new line here' (new line key in the greeting), 'Can't type space here' (signature), 'You don't have room to write any more.' warning with its own help.
- Is this OK? box: 'Is this OK? Press Space to see the choices, Left Shift to rewrite.', then 'Yes, 1 of 2/3. W and S choose, Space confirms.', 'Rewrite, 2 of 3', 'Throw it out, 3 of 3'; C lists all choices and the selected one. Results: 'Letter written.', 'Posted on the bulletin board.', 'Post thrown out.', 'Rewrite' (the editor re-opens with the text and caret).
- Letter start: pockets popup 'simple paper: Grab, Write Letter, Drop, Quit' -> 'New letter on simple paper. Choose an addressee. Press Space to open the address book, Left Shift to cancel.' -> address entries 'Neighbors: Huggy, 1 of 6' ... 'Teddy, 5 of 6'. B gives 'Letter cancelled' and the paper is kept.
- Reading a letter (mailbox screen Read): 'Letter from ! !. ... Press Space to close.', C adds the stationery, F1 'Reading a letter. C reads it again, Space closes it.'
- Post office: location announced on entry, Pelly found in Characters, Pelly's choices spoken ('Mail a letter, Save a letter, Never mind...'), 'Send which letter?' with 'Letter to Teddy from ! !, written by you', popup 'Send, Quit', 'Send. Closed', Pelly's lines, 'Never mind..., 2 of 2'.
- Part-time job: 'Part-time job: write a letter to Teddy and post it.' on arrival; O (quests) says 'done. Report back to Tom Nook.' after mailing; 'Job step done. Report back to Tom Nook.' is spoken once the dialog closes (r10 [7068]).

# Playtest stage: hrtf

Test folder: C:/Users/<user>/AppData/Local/Temp/claude/C--Users-user-ACGC-PC-Port/e1f6ca80-166f-496b-bfbd-191e0ec1d952/scratchpad/pt_hrtf. It holds rom/, shaders/ and a fresh copy of fixture_save as save/ for every run. settings.ini came from pt_continue with hrtf=1. Six runs, all hidden and muted, one at a time, every one exited 0 with no hang. Logs are saved as runN_access_log.txt, runN_run.log and poll_runN.txt. The poller is a pwsh script that samples my process once a second: its CPU, its threads, and the last frame in access_log.txt. Analysis script: seg.py.

- run1 (main flow, 13568 frames in 234 s): load from the fixture, walk to Oxford, then a rock by the river in B-2 ("Acre B-2, bridge, river"), stroll with the radar on, visit the museum and come back out, enter Otis's house. F8 four times: off [3727], on [4859] during an auto-walk, off [6238] while the radar was pinging, on [7264].
- run2 (25804 frames in 437 s): four 60 s idle blocks at the riverbank in A-1, alternating on and off. Then 10 toggles 2 frames apart, 9 toggles in the same frame, toggles while Tom Nook's greeting was open, and toggles inside the shop.
- run3 (hrtf=0 at boot): first F8 in town loads Steam Audio while the game runs.
- run4 (hrtf=1 at boot): shop, F8 inside it, a full conversation with Teddy.
- run5: other HRTF settings (virtual speakers 0, interpolation 0, volume 200, elevation 100), Oxford conversation, F8 toggles.
- run6: clean CPU comparison. The poller picks my process by its command line, and only one game process ran the whole time.

Deviation: runs 3 and 4 added --verbose. Without it, pc_main.c:356-363 sends stdout to NUL, so run.log is always 0 bytes and no [HRTF] lines can ever appear. Everything else was the prescribed command.

HRTF verdict: passed.
- Every F8 press logs "HRTF on"/"HRTF off" and speaks "3D audio on"/"3D audio off" correctly, including toggles in the same frame, during an auto-walk, during a dialogue, around a scene change, with the radar on, and inside buildings.
- No crash and no hang. Scene changes with 3D audio on all worked (museum, shop, Otis's house).
- settings.ini keeps the last state (hrtf=1).
- phonon.dll loads only when needed. With hrtf=0 the process had only SDL2.dll and prism.dll until the first F8 (checked with 32-bit Windows PowerShell). After the first F8 phonon.dll stays loaded, as designed.

Frame rate impact: none visible. Every segment runs at 58.9-60.7 fps with 3D audio on or off (game capped at 60), and the differences are within the 1 s sampling error.

CPU cost with 60 s idle blocks:
- run2: whole game 17.4% / 17.2% of one core with 3D audio off, 18.3% on; the audio producer thread 6.4% / 6.3% off, 7.4% on.
- run6: whole game 35.9% / 33.6% off, 38.3% / 35.2% on. The baseline roughly doubled after the in-game clock reached 17:00, probably different music or machine load.
- So 3D audio costs about 1 to 2.5 percentage points of one core.

Script notes for the orchestrator, not layer bugs:
- The spoken category names are Landmarks, Buildings, Characters and Dig spots. The TRACK debug log uses Points of interest, Buildings and doors, Special characters and Buried objects. Use the spoken names in mash_action.
- wait_speech right after an action always times out, because the action's speech is logged in the same frame, before wait_speech starts listening.
- In run1, A pressed 1 frame after "Arrived, Oxford" was dropped silently. With 20 frames in between it works (run4 Teddy, run5 Oxford), so a human player would not hit this.
- The exe was built at 08:29. The HRTF, core and cue files are older than that, so the exe matches the current source. pc_access_world.c, pc_access_nav.c and pc_access_tracker.c were edited at about 16:40, after the build, so world, nav and tracker findings may already be stale.
- Auto-walking to Nook's Cranny ends with "NAV stop" and walks straight in, with no "Arrived" (run2 [21131], run4 [3548]). The museum said "Arrived, Museum" [9366]. The scene name is still spoken, so this is harmless.

## [minor] Settings menu says '3D audio < On >' when Steam Audio failed to load at startup, and applying On does not retry
- module: pcmenu (pc_settings_menu.c)
- evidence: Found by reading the code; not tested at runtime, because that needs phonon.dll removed from the user's bin folder. pc_hrtf_init (pc_hrtf.c:398-403) deliberately leaves g_pc_settings.hrtf = 1 when phonon.dll fails. The settings menu copies that value (s_pending = g_pc_settings, pc_settings_menu.c:399) and shows the row as '< On >' (line 621), while 3D audio is actually off. Apply only calls pc_hrtf_set_enabled when s_pending.hrtf != g_pc_settings.hrtf (line 775), so confirming On does nothing. A blind player hears '3D audio, On' while hearing plain stereo. F8 does retry (want = !pc_hrtf_active()), but then F8 can never switch the saved preference off, so '3D audio unavailable: ...' is spoken again at every launch until the player toggles the menu Off and applies.
- suggestion: When the menu opens, show the row as pc_hrtf_active() (or 'Unavailable' with pc_hrtf_status_text()). When the pending value is On but HRTF is not active, retry on Apply. Optionally let F8 switch the saved preference off after a failed retry.

## [minor] Facing reader says 'Wall' and then 'Exit' a few frames later when you turn to leave a building
- module: world
- evidence: run1_access_log.txt, leaving the museum: [9877] stick 0 -60, [9883] SAY! Wall, [9889] SAY! Exit. run4_access_log.txt, leaving Nook's Cranny: [4945] stick 0 -60, [4953] SAY! Wall, [4956] SAY! Exit. Both lines interrupt, so the player hears a clipped 'Wa-' before 'Exit'. The current source (edited after this build) waits only 2 frames before speaking a new facing tile ('settle for a frame', pc_access_world.c:2855); this turn passed through a wall tile over 3-6 frames.
- suggestion: While the stick is held, wait until the facing direction has stayed the same for about 6-8 frames before speaking, or do not speak a wall seen in the middle of a turn.

## [minor] Prescribed test command always gives an empty run.log, so [HRTF] lines and crash output never reach it
- module: core (pc_main.c, test tooling)
- evidence: run1_run.log, run2_run.log and run5_run.log are all 0 bytes. pc_main.c:356-363 redirects stdout and stderr to NUL unless --verbose or --profile is given. With --verbose (run3 and run4), run.log shows '[HRTF] Steam Audio ready (62 ms)' and '[HRTF] Steam Audio binaural audio enabled' at boot (run4_run.log:151-152), and '[HRTF] Steam Audio ready (40 ms)' followed by '[STUTTER] frame 3867: total=42.0ms' on the first F8 (run3_run.log:335-337).
- suggestion: Add --verbose to the playtest command when run.log is to be checked, or keep [HRTF], [STUTTER] and crash lines on stderr even without --verbose.

Worked:
- hrtf=1 at boot: Steam Audio loads during startup ('[HRTF] Steam Audio ready (62 ms)', '[HRTF] Steam Audio binaural audio enabled'), access log '[0] HRTF on', phonon.dll present in the process from 3 s
- hrtf=0 at boot: phonon.dll is not loaded at all until the first F8 (module list SDL2.dll prism.dll only up to frame 3853, phonon.dll from the next check on). Loading Steam Audio on that first F8 costs one 40-42 ms frame ([STUTTER] 42.0 ms), once
- F8 / TOGGLE_HRTF: every press logs 'HRTF on/off' and speaks '3D audio on/off' correctly: 4 toggles in run1, 4 toggles 60 s apart, 10 toggles 2 frames apart and 9 in the same frame in run2, more in runs 3-6, with no crash, hang or wrong state
- Toggling during an auto-walk (run1 [4859]), while the radar pings with 3D audio on (run1 [6238]), around entering Nook's Cranny and during Tom Nook's dialogue (run2 [23027]/[23070]), and inside the shop (run2 [24273]/[24576], run4 [4339]/[4642])
- Scene changes with 3D audio on: town to museum to town (run1 [9475]/[10006]), Otis's house (run1 [12443]), Nook's Cranny and back (run4 [3646]/[5066]); every location was announced
- Other HRTF settings (virtual speakers 0, nearest interpolation, volume 200, elevation 100) run without problems, including a conversation and toggles (run5)
- The last F8 state is saved to settings.ini (hrtf=1 after runs 1-6; '[Settings] Saved settings.ini' on every toggle)
- Frame rate: about 60 fps in every 3D audio on and off segment (58.9-60.7); 3D audio costs only about 1-2.5% of one core (audio thread +0.4-1.0 points)
- Clean quit in every run (exit 0, 'SCRIPT finished'), no crash output in the --verbose run.logs
- Narration while walking: 'Walking to X, N steps', 'Arrived, X' / 'Arrived near Bridge', acre and landmark announcements ('Acre B-2, bridge, river'), location on scene change, villager dialogue pages (Teddy's first-meeting conversation, Oxford's) all read once and in order

