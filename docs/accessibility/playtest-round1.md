# Playtest stage: fixture

The save wrote a file. I took a new game all the way to a confirmed gyroid save (run10). The game wrote <pt_fixture>/save/card_a/DobutsunomoriP_MURA.gci, 467,008 bytes, at frame 44628. That is the frame where the log says "restart talk 1 -> 2" and the layer says "Game saved.". The save code (pc_m_card.c and the scene-34 save scene, NPC_RESTART) works.

Why the user's folder has no file: almost certainly the gyroid refused to save and nothing said so. The game refuses while three things are true: the house has never been saved, the part-time job is active, and the player has not yet talked to any villager (src/actor/ac_haniwa_move.c_inc:169-172 and 222). It then plays message 2350: "Welcome home, ! !! I am currently processing data for ! !. Good luck with your part-time job." There is no choice, and the save scene never starts. To a blind player that sounds like it saved. The layer does not explain it, so no file is ever written. After I talked to Oxford once, the same gyroid offered Save and the file was written. The ESC quit in the pause menu already warns that progress will be lost, so that is not the cause. I could not check what the user actually heard: <repo>/pc/build32/bin/access_log.txt was overwritten at 06:47 by an earlier test script (t4_map.txt) that some test ran with the user's bin folder as its working directory. Their own speech log is gone. I did not touch the bin folder or its save folder.

What I did:
- Runs run1 to run10, plus verify_load, all hidden and muted from my own folder. All logs are kept as run*_access_log.txt in my folder.
- Each new game makes a new random town, and some towns are blocked by the diagonal-bridge bug below.
- Script fixes I needed, not layer bugs:
  - The house is named "North-east house, free" while you choose. The nearest free house is already selected in the tracker, so End walks there straight away.
  - The pockets stay open after you put the uniform on. You have to close them before you can talk to Tom Nook.
  - Villagers walk off, so you have to press A right after "Arrived". Mashing B, not A, finishes a conversation without starting a new one.

Fixture:
- Folder: C:/Users/<user>/AppData/Local/Temp/claude/C--Users-user-ACGC-PC-Port/e1f6ca80-166f-496b-bfbd-191e0ec1d952/scratchpad/fixture_save/
- Contents: card_a/DobutsunomoriP_MURA.gci (md5 aa52608f6f40d8655727622bd0c87860) and an empty card_b/.
- Copy its contents to <your folder>/save/ fresh for every run. Loading rewrites the .gci (it writes the reset code back for a normal load) and creates a .bak1.
- What is in it: town "! !", male player "! !". He owns the north-east house (anchor 59,36). His gyroid is at tile (60,37) and talks from (59,37) or (60,38). He wears the work uniform and has 10 flower bags and saplings. Part-time job step 2 (plant them) is active. Oxford is already a friend, so the gyroid will save. Wallet 0, loan 17,400. The shop is at (89,27), acre A-5, 32 steps away.

To continue from the fixture (verify_load.txt, tested):
  wait 340
  press A   (the title menu appears around frame 333; this picks Start Game)
  mash A 60 "acre" 80
On the way: scene 27, "Choose your character. Oxford is here.", "You gonna get started?" (Yes!), "Who's playing?" (choice 0 is the player "! !"), "Loading your game". You arrive with "! !, acre B-3" at about frame 2351, standing on tile (58,37) facing south, with no Mr. Resetti. To save again: walk_to 60 37 1, press A, choose Save, then "That's right!", then in scene 34 choose Save & Quit or Save & Continue.

run10.txt is the full new-game script. It talks to the gyroid once on purpose before meeting a villager. It also depends on the random town, so it can fail where only diagonal bridges reach the shop.

## [blocker] Gyroid refuses to save until a villager has been met, and nothing tells the player (most likely why the user has no save file)
- module: scenes (part-time job / gyroid context); dialog
- evidence: run8: [37809] DLG open msg=2350 speaker=Gyroid; [37811] 'Gyroid: Welcome home, ! !!'; [37905] 'I am currently processing data for ! !.'; [38025] 'Good luck with your part-time job.'; [38164] DLG close. There is no choice and no scene 34. The A presses only repeat the same message ([38206], [38626]). F1 afterwards [39046] only repeats the planting help. run9 [37092]-[37308] is identical. Game source: ac_haniwa_move.c_inc:169-172 chooses aHNW_MSG_NEED_FRIEND when house.has_saved==FALSE, mEv_CheckFirstJob() and mNpc_GetFriendAnimalNum()==0; line 222 ends the talk. run10, after the first talk with Oxford ([39365]-[39895] 'I'll be your friend!'): [43173] choices 'Save, Store an item, Other things, Never mind...', [43838] 'Save menu. Oxford is here.', [44629] 'Game saved.', and save/card_a/DobutsunomoriP_MURA.gci (467008 bytes) appears.
- suggestion: When message 2350 shows (or a gyroid talk ends with no choice while has_saved is false during the first job), say plainly: 'Not saved. The gyroid can only save after you have talked to at least one villager. Talk to a neighbour, then come back.' Add the same rule to the F1 job help after buying the house, and to the 'Part-time job' announcements. Also consider a 'last saved: never / at time' line on the TIME or info hotkey.

## [blocker] Diagonal wooden bridges cannot be crossed by auto-walk or the reachability check, so whole parts of town are 'not reachable' or need huge detours
- module: world (pca_world unit walkability) + nav (rule for diagonal steps)
- evidence: run6 [31357] 'Nook's Cranny is not reachable on foot', after F1 had just said to press End to walk there (run4 [30303]). In the same town Able Sisters and the houses of Bubbles, Lily and Limberg are dist=-1 ([31235]-[31295]), so the first job cannot be started by auto-walk. run7: the shop is 31 east and 10 north, but 'NAV start 58,37 -> 89,27 ... len=170' [31357] and 'NAV stuck at 40,84' [32713]. The trip home is 'len=169' [40280], 'NAV stuck at 41,85' [42272]. run7 map dump [30851]: bridge row 36 has attributes 73:27(bridge corner nw) 74:31(center) 75:29(corner se), and the walkability map shows only (74,36) as walkable with '#' around it. Same at rows 71-73, and the ends are WOOD units diagonal to the center. run8 dump [30849]: 'MAP reachable 3778, walkable-unreachable 8695' (2174 unreachable units inside the town); bridge centers (71,44), (58,91) and (54,99) are cut off. Cause: attr_is_diagonal() marks 27-30 not standable, and nav only allows a diagonal step if both L-shaped detours are legal, so a diagonal bridge can never be crossed.
- suggestion: Let a diagonal step pass between a bridge center (31) and the next center, WOOD or bank unit when the two units it cuts past are bridge corners (27-30). Or model BRIDGE_A0/A1 structures as passable diagonals in step_check and in the flood. Re-check with the run7 and run8 dumps.

## [major] Station exit: 'Walk south with S' does not work from where the player starts, and the hint repeats every 20 s while the player is stuck
- module: scenes
- evidence: run2: [18986] COORDS 'Tile 55, 21'. [19019] holding the stick south for 90 frames gives [19023] 'Cliff', and [19110] still says 'Tile 55, 21, facing south'. Following F1's 'step a little to the side' (run1 [35069]): one step east [19247] 'Tile 56, 21', still blocked ('Cliff'); one step west [19396] 'Tile 54, 21', still blocked. run1: after [18953] 'You can move now. Walk south with S...', 'Walk south with S to leave the station.' is spoken 13 more times ([20156]-[34523]) while the player cannot move. The auto-walk 55,21 -> 57,25 (8 steps) works (run3 [18986]). The F1 text (pc_access_scenes.c:1271-1283) only counts the north-south distance.
- suggestion: Plan the real path with nav to the gate line and speak its first legs ('walk east 2, then south 4'). Or preselect an exit target so End walks the player out, and say so in the 'You can move now' line. Stop repeating 'walk south' when the step south is blocked.

## [minor] 'Arrived, <villager>' when the villager has already walked away; the tracker does not follow moving characters
- module: tracker / nav
- evidence: run8 [39595] walk to Rolf at (44,41), [39868] 'Arrived, Rolf' at 45,41, but [40104] Rolf is at (40,46), 7 steps away. The A press found no one. run9 [40141] 'Arrived, Anicotti', A at [40142], no conversation; next read [41380] Anicotti is at (28,44).
- suggestion: Re-target a moving character during the walk (it is already keyed). On arrival, if not adjacent, say 'Rolf moved, N steps away' instead of 'Arrived'.

## [minor] GameCube button names in dialogue are spoken with no PC key
- module: dialog / text
- evidence: run3 [22816] Tom Nook: '...press the A Button to go inside.' run4 [34983] 'Press the Y Button to view your item screen...' and [35163] '...press the A Button to change outfits.' The F1 help gives the right keys, but the dialogue does not.
- suggestion: When speaking dialogue, add the mapped key after the button name (for example 'A Button (Space)', 'Y Button (Y)'), or swap in the PC binding.

## [minor] MONEY reports 'Loan 100 Bells left' before any house is bought
- module: info
- evidence: run3 [38606] 'Wallet 0 Bells. Savings 0 Bells. Loan 100 Bells left.' during the down-payment talk. 100 is the placeholder from src/game/m_private.c:262. The real loan (17,400) appears only after the purchase (run4 [30606]).
- suggestion: Say 'No loan yet' (or leave the loan out) while mEv_CheckFirstIntro() is true.

## [minor] Two different instructions for the planting job
- module: info vs scenes
- evidence: verify_load [3115] QUESTS: 'Part-time job at Nook's: plant the flower seeds in front of the shop.' verify_load [2473] F1: '...plant the flower bags and saplings anywhere outdoors in town; 10 left.'
- suggestion: Make the two match (scenes says any spot counts; mention that Tom Nook asked for them around the shop).

## [minor] At the house door, F1 repeats the general four-house speech, and the facing reports disagree
- module: scenes / world
- evidence: run3 [24210] 'Arrived, North-east house, free' and 'Press Space to enter'. [24240] 'Empty house door, press Space facing north-east'. But [24302] COORDS says 'facing north', and F1 at the door [24365] repeats the whole 'Choose a house. Four houses stand around you...' text.
- suggestion: At a ready door, have F1 say 'You are at the north-east house door, facing it. Press Space to look inside.' Make COORDS use the same direction words as the door prompt (round 0x7b4f to north-east here).

## [minor] Space on 'You' right after moving there is ignored with no feedback while holding clothing
- module: menu
- evidence: run4 [34141] cursor reaches 'You, nothing equipped, wearing bad plaid shirt, drop to wear'. A at [34142] does nothing and nothing is spoken. B at [34238] then gives 'Put back work uniform'. The same press about 150 frames later works (run5 [33590] -> [33626] 'Wearing work uniform').
- suggestion: If a drop press is swallowed while the cursor or hand is still moving, play a short cue or say 'not yet', or buffer the press.

Worked:
- Title, K.K. Slider setup and the whole train ride with Rover are narrated in order: scene beats ('The train door opens. A cat walks in.', 'Rover takes a phone call.', 'The train arrives at your new town.'), every dialogue page once, and the choices.
- Name and town editors: opening prompt with length and keyboard hint, each typed character, and the 'Done, ...' readback.
- Arrival beats: 'The train pulls into the station.', 'You step off the train.', 'You walk out of the station.', 'Tom Nook comes over to you.', 'Tom Nook leads you to the houses.', 'Acre B-3, player houses'.
- House choice: a full explanation with the list of free houses. The tracker preselects the nearest free house, End walks to its door, a chime and 'Press Space to enter' follow, the location 'Empty house' is spoken, and F1 inside explains how to leave and the 1,000-Bell payment.
- Down payment through the pockets: 'Give 1,000 Bells?' then '1,000 Bells: Give, Quit', and Give works with Space.
- After the purchase: 'The house is yours. Tom Nook heads back to his store.' and 'Part-time job: go and see Tom Nook at his store.'. F1 gives the exact keys (Ctrl+Page Down to Buildings, Page Down to Nook's Cranny, End).
- Shop and uniform: location, Tom Nook's talk, 'Part-time job: change into your work uniform.', a precise F1 how-to, pockets narration, 'Holding work uniform', 'You, ..., drop to wear', 'Wearing work uniform', 'Job step done. Report back to Tom Nook.', F1 pointing to the Characters category, then job step 2 with its count of items left.
- Leaving the shop with the tracker ('Exit'). walk_to and tracker arrival at the gyroid ('Arrived, Gyroid', 'Gyroid, blocked').
- Gyroid save once allowed: 'Save, Store an item, Other things, Never mind...', 'Would you like to save?', 'Request processed. Please enter the house.', then scene 34 'Save menu. Oxford is here.', 'Save & Quit, Save & Continue', 'Saving, then returning to the title screen.', 'Game saved.'. The .gci file is written immediately in <folder>/save/card_a.
- Loading the save: 'Choose your character. Oxford is here.', 'Who's playing?', choices '! !, I'm new', 'Loading your game', arrival at the house with the job announced. No Mr. Resetti.
- The pause menu's Quit confirmation warns that unsaved progress will be lost and says how to save (from the pc_access_pcmenu.c source; not run in a test).

# Playtest stage: continue

I ran 5 scripts, each hidden and muted from C:/Users/<user>/AppData/Local/Temp/claude/C--Users-user-ACGC-PC-Port/e1f6ca80-166f-496b-bfbd-191e0ec1d952/scratchpad/pt_continue. I re-copied the fixture into save/ before each fresh start. A background poller (poll.sh, output in poll_run*.txt) recorded the .gci mtime and md5 together with the last log frame.

run1: fixture, title, Start Game, scene 27, pick "! !", town, walk_to the gyroid, Save, That's right, scene 34, Save & Quit, title, then Start Game again in the same session. The whole flow passed. The .gci changed at 11:06:10, right after "Game saved." at frame 5992. The reload had no Resetti.

run2: choice navigation and C/F1 in scene 27, the "Before I go..." Options and "Other things" branches, the gyroid's "Umm, hang on!" and "Never mind" paths, then Save & Continue. The file was written at "Game saved." (frame 9802, 11:11:55), and I came back in town at my house.

run3: cold boot from the run2 file, which was saved with Save & Continue and then the game was closed. Mr. Resetti appeared at frame 2557.

run4: Save & Quit from the fixture, then exit. The file was written at frame 4281 (11:18:05).

run5: cold boot from the run4 file. I watched for 1200 frames after arrival and Resetti never came. The player-select narration was the same as before.

Caveats:
- Loading also rewrites the .gci and rotates .bak1 to .bak3 (about frame 1969, during "Thanks for waiting"). A changed mtime alone does not prove a save; I confirmed each save by the md5 change at the "Game saved." frame.
- A question page waits for one button press before the choices appear. That is game data: every choice window follows a BUTTON code. In run2 a D-pad DOWN at frame 2615 only opened the list (frame 2629, choice 1 still selected), so three DOWNs picked "Other things" instead of "Never mind". Every cursor move is spoken, so a player can recover, but it is easy to mis-pick in the Options branch, which contains "Build a new town".
- I did not retest the gyroid's refusal (message 2350: part-time job active, no villager met yet), because Oxford is already a friend in the fixture. Grep shows no layer code handles it yet.
- I did not touch the user's bin folder: access_log.txt is still from 06:47, settings.ini from 06:26, save/card_a is still empty.

## [minor] Scene cues said at the moment a choice is confirmed get cut off by the next dialog page in real play (scripted runs cannot show this)
- module: scenes
- evidence: The cue is queued and the next dialog page is spoken in the same frame: run1 [1084] "SAY  Who's playing?" then "SAY  Hey, who are you, anyway?"; [1264] "Loading your game" then "Wow! I didn't even recognize you..."; [5460] "Saving, then returning to the title screen." then "Great! That means I have to save...". run2 does the same at [1507] Options, [2789] More options and [9308] "Saving, then continuing to play.". In real play, pc_access_dialog.c:707-712 (dialog_flags) adds PCA_F_INTERRUPT to a page whenever access_interrupt_dialog=1 (the default, and line 61 of the user's bin settings.ini) and the player pressed A, B or the D-pad since the last page. Confirming a choice with Space always counts. pc_access_speech.c passes interrupt straight to prism output with no merging within a frame, so the cue is cut off before anyone hears it. Scripted runs hide this: pc_access_core.c:285-293 zeroes real input, and scripted presses never count as user presses, so every page logs "SAY " (queued). This is from code reading; the harness cannot show it in a log. Today the page text mostly repeats the cue's information, but the problem affects every module's cue that arrives in the same frame as a page.
- suggestion: Make the cue part of the page (for example "Loading your game. Wow! I didn't..."), or have dialog_flags skip interrupt when another module spoke in the same frame or the last ~300 ms. Also add a way for the script to mark presses as user presses, so this interrupt behaviour can be tested.

## [minor] The gyroid's "Please enter the house" is misleading: the page waits for Space, then the game walks you in silently
- module: dialog
- evidence: run1 [3488]: SAY "Request processed. Please enter the house." The page stayed open, with nothing spoken, until the script's next A press about 1500 frames later; then DLG close [4998]. Then 239 silent frames until [5237] SCENE 34 and "Save menu. Oxford is here.". run2 shows the same: close [8594], scene [8832]. In that gap the game walks the player to the door itself (src/actor/ac_haniwa_move.c_inc:528-560, mPlib_request_main_demo_walk_type1). A blind player told to "enter the house" may push the stick toward the door while the message is still open, and gets no feedback.
- suggestion: When this message closes (msg 2349), or when the gyroid's door-walk demo starts, say "Walking into your house to save." Optionally add "press Space" to the context text for this page.

## [minor] Save & Continue help does not warn that you must still Save & Quit, or Mr. Resetti comes even though you just saved
- module: scenes
- evidence: run2: Save & Continue, then "Game saved." [9802]. The game was then closed without saving again. run3, a cold boot from that file: [2557] "Resetti: Hello. Um...allow me to introduce myself. The name's Resetti. Mr. Resetti." The scene 34 F1 text (run2 [8896]) only says "save and continue saves and puts you back at your house". The ESC quit warning (pc_access_pcmenu.c:247, 502) says "Progress since your last save will be lost", which a player who just saved will take to mean quitting is safe.
- suggestion: Add to the scene 34 F1 text and the ESC quit warning: "After Save and Continue, save and quit at the gyroid again before closing; quitting any other way brings Mr. Resetti."

## [minor] After an auto-walk the target is named twice ("Arrived, Gyroid" then "Gyroid")
- module: world
- evidence: run1 [2941] "SAY! Arrived, Gyroid", then [2968] "SAY  Gyroid" from the facing reader (log line "WORLD auto-walk ended: facing reader reset (arrival)"). The same happens in run2 at [5726]/[5752] and in pt_fixture run10 at [42513]/[42656].
- suggestion: In facing_update's after-arrival path (pc_access_world.c:2571-2580), skip the first facing read when its name equals the arrival target that was just spoken.

## [minor] The planting job is described three different ways (F1, O and Tom Nook)
- module: info
- evidence: Same fixture state, pt_fixture/verify_load_access_log.txt: F1 [2473] says "plant the flower bags and saplings anywhere outdoors in town; 10 left", while O (QUESTS) [3115] says "plant the flower seeds in front of the shop". Tom Nook's own line was "plant some trees and flowers around my shop" (run10 [34885]). The strings are in pc_access_info.c:687 and pc_access_scenes.c:1184.
- suggestion: Make the QUESTS text match F1: "plant the N flower bags and saplings anywhere outdoors (Nook asked for around his shop)".

## [minor] Screen names differ between the entry announcement and F1 ("Choose your character" vs "Start screen", "Save menu" vs "Save screen")
- module: scenes
- evidence: run2 [468]: "Choose your character. Oxford is here.", but the first thing Oxford asks is "You gonna get started?" (Yes!, or Before I go... for options), and F1 [500] calls this the "Start screen". Scene 34: entry [8834] says "Save menu. Oxford is here." while F1 [8896] says "Save screen".
- suggestion: Use one name for each screen, for example "Start screen. Oxford is here." at scene 27 entry (pc_access_scenes.c:383) and "Save screen" at scene 34 entry (pc_access_scenes.c:444, pc_access_world.c:110).

## [minor] Names made only of punctuation are silent for screen readers (the fixture's town and player are both "! !")
- module: text
- evidence: run1 [2348] "! !, acre B-3"; [1202] choice "! !, I'm new"; run2 [3975] cursor "! !, 1 of 2"; [709] "in Slot A's ! ! now". At default punctuation levels these come out as "acre B-3", "I'm new" and "1 of 2", so the player cannot hear their own name as the first option. The layer already maps the ghost's "??????" to "Unknown" (pc_access_dialog.c:575-578). The fixture's new-game script got this name just by pressing DOWN, A, RIGHT, A in the name editor, so a blind player could easily do the same.
- suggestion: When a player or town name has no letters or digits, spell out the symbols ("exclamation mark, space, exclamation mark") or say "unnamed". Do this both in choice options and in location lines.

## [minor] Silence when pressing past the top of a dialog choice list
- module: dialog
- evidence: run2 [7098]: the gyroid's choices opened with Save selected; [7130] press UP produced no speech and no cue; [7177] A picked "Save". The player gets no sign that the cursor did not move.
- suggestion: In choice_update, when the player presses up or down on the first or last choice and the selection does not change, play the edge or menu-wrap cue, or repeat the current option.

Worked:
- Title, Start Game, scene 27, player select and town arrival are each spoken once and in a usable order: "Title menu. Start Game, 1 of 3...", "Starting game.", "Choose your character. Oxford is here.", Oxford's lines including date and time, "You gonna get started?", "Yes!, Before I go...", "Who's playing?", "! !, I'm new", "Loading your game", the loading lines, "! !, acre B-3", then the reminder "Part-time job: plant the flower bags and saplings."
- Choice navigation in scene 27 speaks each option with its position ("Before I go..., 2 of 2", "Yes!, 1 of 2", "I'm new, 2 of 2", "! !, 1 of 2"). C reads the question, the choices and the selected one.
- F1 in scene 27 and scene 34 explains the screen and its keys. The Options branch cues ("Options", "More options") and Oxford's refusal to demolish the last house are all spoken.
- The fixture loads cleanly (cold boot and in-session reload), arriving at tile 58,37 in front of the house, facing south. LOCATION, COORDS and READ_FACING all answer correctly.
- walk_to the gyroid: "Walking, 2 steps", "Arrived, Gyroid"; F says "Gyroid, blocked".
- Gyroid menu: "Save, Store an item, Other things, Never mind...", "Would you like to save?", "That's right!, Umm, hang on!". The cancel paths are spoken: "Confirmed. Canceling save request." and "Is that so? Very well. Take care."
- Scene 34: "Save menu. Oxford is here.", "Save & Quit, Save & Continue", "Saving, then returning to the title screen.", then "Game saved." in exactly the frame the .gci was written (poll 11:06:10, about frame 5992), "Finally! I'm done!...", "Returning to the title screen.", "Nintendo.", the title screen again, and the title menu with the shorter hint.
- Save & Continue: "Saving, then continuing to play.", "Game saved." (file written at 11:11:55), then back in town in front of the house with "! !, acre B-3".
- The save file's mtime and md5 changed at every "Game saved." (run1, run2, run4).
- No Mr. Resetti after Save & Quit, whether reloading in the same session (run1) or after a cold boot (run5, 1200+ frames watched). For contrast, Save & Continue followed by closing the game brought Resetti, spoken with his speaker name (run3 [2557]).

# Playtest stage: shop

Every run was hidden and muted, started from C:/Users/<user>/AppData/Local/Temp/claude/C--Users-user-ACGC-PC-Port/e1f6ca80-166f-496b-bfbd-191e0ec1d952/scratchpad/pt_shop, one game at a time. I built nothing, edited no repo file and did not touch the user's bin folder. Every script and its log (<name>_access_log.txt) is in that folder.

Main finding: buying and selling cannot happen from the fixture as delivered. The part-time job is active, and during the job the game refuses both:
- Facing goods and pressing Space gets "No, that's for my customers. I can't sell it to someone who works here in the shop! Raccoon policy" (s2_access_log [7713]).
- Talking to Nook only gives job lines ("Aren't you done yet?").

This is how the original game behaves, not a layer bug. To reach the shop flow I played the whole job through with scripts, saving at the gyroid after each step:
- plant the 10 items
- meet every villager and Tortimer
- deliver the saw horse to Otis
- write a letter to Teddy and mail it at the post office
- ask a villager for work
- deliver a carpet to Huggy
- deliver an axe to Teddy
- post on the bulletin board
- Nook releases the player

Reusable saves are in pt_shop/stage1 to stage7. stage7 is after the job (wallet 0; pockets: flame shirt, saw horse, MVP shirt, handkerchief errand, birch flooring), so other testers can skip the job.

From stage7, the whole shop flow worked by voice (sH2, sH3, sH4, sH5):
- Entering triggers Nook's one-time Happy Room Academy speech. I answered "Leave it to me!".
- Talking to Nook offers "I'd like to sell, See my catalog, Other things, Never mind...". Sell mode reads every slot with its price.
- Selling three items marked with X: "Sell All", "my price comes to 407 Bells", wallet went 0 to 407.
- Buying candy: price, confirm, "100 Bells it is!", then "Sold out" spoken for that spot. Wallet 407 to 307, candy in pockets.
- Buying paper: wallet down by 160, and the spot stays on sale. That is correct: ac_shop_design.c never sells paper out.
- Buying the 1,800 Bells bonsai got Nook's "don't have enough money".
- The clothing mannequin gives a "try it on" dialog.

Shop narration is strong overall. The bugs below are mostly in finding moving or out-of-range villagers, door approach, stale C text, untranslated GameCube button names, and missing shop-specific help.

## [major] Villagers category sends you to empty houses: villagers out of range are listed as "<Name>'s house, out" or wrongly as "at home", and End walks you to, or into, the house
- module: tracker
- evidence: sE2_access_log.txt: [13235] "Oxford's house, out, 8 south, 17 west"; [13648] "Arrived, Oxford's house, out" then "Press Space to enter"; [13853] SCENE 6 "Oxford's house", which was empty. The script then wandered through furniture (Tumbleweed, Western fence) looking for him. Meanwhile V said "Oxford, house B-4, out near home, in B-4" (sF1 [3056]). sB3_access_log.txt: [23248] "Mint, at home, 17 south"; [23668] NAV stuck at the door; [23756] "Arrived near Mint, at home", no approach. Mint was actually outside at (87,59) ([24215] "Walking to Mint, 4 steps"), and V had said "Mint ... out near home, in C-5". Same for Huggy: tracker [33762] "Huggy, at home", but she was outside at (37,102).
- suggestion: When the schedule says out but the actor is not spawned, label it "<Name>, out, somewhere in acre B-4". Make End target that acre, or refuse with "not nearby". Never offer "Press Space to enter" for an empty house. Make the tracker's "at home" agree with the V report, which reads the schedule.

## [major] "Arrived, <villager>" but Space does nothing, because the villager kept walking after the path was planned
- module: nav
- evidence: sB2_access_log.txt: [10772] "Arrived, Teddy", A pressed, no DLG. [11729] "Arrived, Teddy" again, still no DLG. Teddy's position kept moving between selects: (88,38), (86,38), (84,38), (81,37). sG1_access_log.txt: [22265] "Arrived, Teddy", A pressed, nothing until the second try at [24164]. sB3 [24296] "Arrived, Mint", no talk; the third try at [24800] worked. Delivery and intro steps needed 2 to 4 End+Space cycles per villager.
- suggestion: For a moving NPC target, re-check its distance on arrival and keep following (or re-plan) until it is within talk range and facing. If it has moved off, say so ("Teddy moved, 2 west") instead of "Arrived".

## [major] Post office: "Could not reach the door" is spoken, although pressing Space right away enters
- module: tracker
- evidence: sE1_access_log.txt: [8436] "Arrived, Post office"; TRACK approach mode=2 point=(1500,1030) yaw=6000 win=1C00 rad=18; [8453] "TRACK approach end: stalled far" and SAY "Could not reach the door"; [8468] press A; [8626] SCENE 14 "Post office". Repeated in sE2_access_log.txt [4901] to [4933], scene change at [5091]. No "Press Space to enter" hint is given.
- suggestion: Check the post office door point and radius (struct_door(si,-40,50,0x6000,18,1) in pc_access_tracker.c). Treat a stall as success when item_in_front or the facing check shows the door, and say "Press Space to enter".

## [minor] "Press Space to buy" is offered during the part-time job, when Nook refuses every sale, and no help explains why
- module: tracker
- evidence: s2_access_log.txt: [7544] "Arrived, Candy, 100 Bells" then "Press Space to buy"; [7713] "Tom Nook: No, that's for my customers. I can't sell it to someone who works here in the shop! Raccoon policy, you see." F1 during the job ([8828] in s1) only describes the job task.
- suggestion: While mEv_CheckFirstJob() is true in a store, change the hint to something like "Nook won't sell to you during the part-time job", or add that to the store help.

## [minor] F1 in the store after the job gives only the generic key list; nothing says how to buy or sell
- module: scenes
- evidence: sH2_access_log.txt [7389], after the job, inside Nook's Cranny: "Keys: W A S D move ... O favours. Press F1 twice for tracker and toggle keys." Entering only speaks "Nook's Cranny" ([3943] in sH1).
- suggestion: Add store help: goods are in the tracker's Items category with prices; face a good and press Space to buy; talk to Tom Nook and pick "I'd like to sell" to sell, where X marks several. Optionally add a one-line entry summary, e.g. "10 goods, Tom Nook 1 north 1 west".

## [minor] Dialogue keeps GameCube button names that keyboard players cannot map
- module: dialog
- evidence: s2 [9227] "Just press the Y Button to open your item screen."; sD1 [5372] "Here's a map. Press the X Button to look at it."; sC1 [17897] "Just face it and hold the A Button"; sG1 [37794] bulletin board "Press the A Button to start writing ... Use the C Stick to flip pages. Press the B Button to quit."
- suggestion: Replace or append the bound key when speaking button names (A Button = Space, B = Left Shift, Y and X per keybindings, Start = Enter, C Stick = its binding), using g_pc_keybindings.

## [minor] C (read context) repeats a popup or dialogue line after it has closed
- module: menu
- evidence: sE2_access_log.txt [6088] "Send. Closed", then C at [6139]: "Letter to Teddy from ! !: Send, Quit. 2 options, W and S choose...". sH4 [14039] DLG close, then C at [14275]: "Tom Nook: 100 Bells it is! Thanks much!". sH1 [17907] close, then C at [18093]: "Tom Nook: Well, good luck!". sC1 [25934] close, then C at [26040] and [26772]: the old Otis line.
- suggestion: Clear or expire the context text when the menu or dialogue closes, falling back to the facing tile or location. If the last line is kept on purpose, prefix it with "Last said:".

## [minor] Facing reader adds a misleading ground word to shop goods ("wall", "blocked")
- module: world
- evidence: s2 [7606] F: "Candy, 100 Bells, wall"; sH3 [14557] "Ponderosa bonsai, 1,800 Bells, blocked"; [18265] "Candy, 100 Bells, wall"; [22032] "Desert camo, 320 Bells, wooden floor"; sH5 [11494] "4 sheets of misty paper, 160 Bells, wall".
- suggestion: In shop scenes (shop_design_clip set), drop the collision word after goods, or say "on the table".

## [minor] First catalog row is spoken without its price
- module: menu
- evidence: sH5_access_log.txt [14305] "Catalog, Furniture, 4 items"; [14325] "saw horse, 1 of 4" with no price or "not for sale"; next row [14343] "orange box, 80 Bells, 2 of 4".
- suggestion: On catalog open, wait for item_data of the first row (the pending path) or re-speak the row once the price arrives.

## [minor] Job guidance contradicts itself, and drops the recipient once a step is done
- module: info
- evidence: pt_fixture verify log [2473] F1: "plant ... anywhere outdoors in town", but [3115] O: "plant the flower seeds in front of the shop". sC1 [23238] O: "deliver the saw horse to someone, done" and [26243] F1: "deliver the saw horse to a villager, done", although Nook named Otis.
- suggestion: Make O use the same wording as F1 (planting counts anywhere). Cache the recipient name so finished steps still say "to Otis".

## [minor] Introductions step: no way to learn which villagers you still have to meet
- module: scenes
- evidence: sB3 [7039] F1: "Talk to every villager in town, and to Tortimer ...". V ([43719]) lists the villagers but not who has been met; the job finished silently with "Job step done" at [43742].
- suggestion: During FIRSTJOB_INTRODUCTIONS, add "not met yet: Huggy, Otis, Tortimer" to F1 or V, using the animal memory / mNpc friend check and mSC_check_ArbeitPlayer.

## [minor] Acre announcements land between conversation pages
- module: world
- evidence: sB3 [8717] Teddy's first page, then [8721] "Acre B-5, Teddy's house, Vesta's house". [28075] Otis's first page, then [28087] "Acre C-2, Otis's house, waterfall". Both come 4 to 12 frames after DLG open.
- suggestion: Hold ambient acre announcements while a talk demo is requested or starting, not only once the dialogue is open.

Worked:
- Tracker Buildings, then Page Down to "Nook's Cranny, 10 north, 31 east, 12 of 18", then End walks into the store every time (32 steps from home, 106 from acre F-2). Entry announces "Nook's Cranny".
- Store interior: the Items category and Ctrl+F name every good with its price ("Candy, 100 Bells", "Ponderosa bonsai, 1,800 Bells", "Desert camo, 320 Bells"). End to a good says "Arrived, <good>" then "Press Space to buy". After a purchase the spot is announced "Sold out" (sH4 [14045]); paper correctly stays on sale.
- Buy dialogue fully spoken: "That's candy. The price is 100 Bells.", the choices "I'll buy it!, Never mind...", "100 Bells it is!". Wallet and pockets update (B: 307 Bells; P: candy, 4 sheets of misty paper). Not enough money is spoken clearly. Clothing gets the "I'll try it on, No, thanks..., I'm not buying!" choice.
- Talking to Nook after the job gives "I'd like to sell, See my catalog, Other things, Never mind...". Sell mode opens with "Sell which item? X marks several"; each slot reads "saw horse, sells for 225 Bells"; quest items read "handkerchief, Delivery for Oxford from Vesta, can't sell"; X gives "..., marked, ..."; the popup is "Sell All, Quit"; Nook's total "my price comes to 407 Bells"; "anything else?" Yes/No; the wallet is correct.
- Choice narration with C is excellent: "Choices: Yes, No. Selected: No, 2 of 2. B picks No."
- Part-time job narration: an ambient line for each step ("Part-time job: deliver the axe to Teddy.", "Job step done. Report back to Tom Nook.", "Part-time job finished."), step-specific F1 help with routes, and O listing errands and favours.
- Planting through pockets ("white tulip bag: Grab, Plant, Quit"), the refusal "You can't plant anything here!", and Alt+F to tell grass from stone.
- Letter writing: address book ("Neighbors: Huggy, 1 of 6"), editor ("Letter to Teddy. Body, up to 6 lines"), the "Is this OK?" choices, "Letter written." Post office: Pelly's "Mail a letter" choice, the send menu ("Letter to Teddy from ! !, written by you. On simple paper. Letter slot 1 of 10"), "Send, Quit".
- Bulletin board: post list read, editor, "Posted on the bulletin board."
- Give menu for deliveries ("Give saw horse?", "saw horse: Give, Quit"). Tortimer is found through Landmarks, Wishing well, then the Characters category.
- Gyroid Save & Quit cycle works every time ("Game saved."), so play can resume from staged saves.

# Playtest stage: town

Test folder: C:/Users/<user>/AppData/Local/Temp/claude/C--Users-user-ACGC-PC-Port/e1f6ca80-166f-496b-bfbd-191e0ec1d952/scratchpad/pt_town. It has copies of rom/ and shaders/, and keybindings.ini and settings.ini copied from pt_fixture. Before every run I deleted save/ and access_marks.txt and copied the fixture back in as save/. I did not build, did not edit any repo file, and did not touch the user's bin, save or settings folders. All runs were hidden and muted, one at a time, from my folder. The game ran at about 58 fps (9,982 frames in 171 s), so the ms-based timeouts behave as they would in real play.

Runs and logs (each copied to <name>_access_log.txt in the folder):
- r1: info keys outdoors, plus a full listing of every tracker category.
- r2: marker save and walk-back, bulletin board, post office approach.
- r3: board page flipping, post office inside (Pelly, letter menu), look cursor indoors.
- r4: Otis's house, dump, wishing well, police station.
- r5: police and Booker, Copper, museum and Blathers.
- r6: F7 step mode, look cursor outdoors, aquarium and fossil room.
- r7: Mint's house, Tortimer, marker triple-tap clear.
- r8 and r9: free walk across an acre border, lost-and-found claim.
- r10: art gallery, insect room, markers indoors.

flow.txt is the combined tour, refined over 5 tries. It now runs end to end in about 25,000 frames: info keys, marker, F7, look cursor, bulletin board, post office (Pelly menu), Otis's house, dump, police lost-and-found claim, wishing well, museum (Blathers, aquarium sign), then a marker walk back to the start.

Script lessons:
- Booker, Copper and Blathers start or extend conversations by themselves, and their last page only takes a button after a delay, so the script mashes B many times.
- The first A on the post office door always comes after the false "Could not reach the door" message.

Test limit (not a layer bug): step mode can't be driven by a script. pca_pad_user_stick_xy reads the raw stick, and script mode zeroes it. In r6 at frames 3478-3560, holding the stick with step mode on did not move the player. So only the F7 toggle and its speech were tested; walking one tile at a time was not.

## [major] Post office: tracker End says 'Could not reach the door' and never says 'Press Space to enter', but Space works from that spot
- module: tracker
- evidence: r2 5626 'Arrived, Post office', approach mode=2 point=(1500,1030) rad=18, 5643 'approach end: stalled far' then 'Could not reach the door'. Same at r2 10655/10672, r3 4507/4524 and flow 8019. In r3, pressing A at 4586 gave SCENE 14 'Post office' at 4746; flow 8240 the same. The player stops on tile (36,26), centre about (1460,1060), about 50 units from the door point. The reach is rad 18 + 16 = 34, and the building blocks any progress, so TRK_AP_STALL_MS (250 ms, 17 frames) fires and the 'stalled far' branch runs. The only recovery is the automatic facing read about 150 frames later: 'Post office door, press Space facing north-east' (r2 5800). tracker.c:807 struct_door(si, -40, 50, 0x6000, 18, 1).
- suggestion: Fix the POST_OFFICE door point or radius, or treat a stall within one tile of an A-door as 'in position' and say 'Press Space to enter'. Never say 'Could not reach the door' when the facing tile is that door.

## [major] Tracker labels villagers 'at home' from the stale is_home flag; End leads to the house of a villager who is outside
- module: tracker
- evidence: At load, r1 5570 and 5603 say 'Otis, at home (43,54)' and 'Mint, at home (86,58)', while V at r1 3522 says both are 'out near home'. Inside Otis's house (r4 4039-5939) the tracker has only Furniture and Exit and Ctrl+F names no Otis. Otis was outside: just after leaving, the facing reader said 'Otis' (r4 7992, 8074). In r7, End on 'Mint, at home' (3175) gave 'NAV stuck at 86,59 toward 86,58' (3858), then 'Arrived near Mint, at home' at (84,57) and 'TRACK walk ended ... no approach' (3941). No Space hint followed, and A did nothing. V at r7 4851: 'Mint, ... out near home, in C-5'. Minutes later the label changes to 'Mint's house, out' (r7 7812) and 'Otis's house, out' (flow 10143). tracker.c:1683 uses a->is_home; info.c:614-635 uses the NPC schedule.
- suggestion: Take the at-home/out state from mNPS_get_schedule_area (IN_HOUSE or SLEEP means at home), as the info module does, rather than Animal_c.is_home.

## [minor] V says a villager is 'here' inside their house when they are not there
- module: info
- evidence: r4 4851 and flow 11357, both inside Otis's house: 'Otis, house C-2, out near home, here.' The tracker lists no villager there (only Furniture and Exit), Ctrl+F names none, and Otis was outside right after (r4 7992). info.c find_npc_actor only skips ACTOR_STATE_INVISIBLE. tracker.c scan_npcs (1498-1506) also skips ct_proc != NULL, condition_info.hide_flg, and parked actors at negative positions. The phrase 'out near home, here' contradicts itself.
- suggestion: Apply the same visibility tests as scan_npcs (hide_flg, negative position, ct_proc) before adding ', here' or ', in <acre>'.

## [minor] 'Step movement on. F1 explains it', but F1 gives the part-time job hint; step, look-cursor and walking help can't be reached while the job is active
- module: scenes
- evidence: r6 2553 'Step movement on. F1 explains it'. F1 at 2646, 2949 and 3012 all said 'Part-time job: plant the flower bags...'. With the look cursor active, F1 at r6 4234 gave the same job text. Indoors F1 also gives only the job hint: post office r3 5770, museum r5 21727, aquarium r6 9842. nav_help only answers tap 1, and the scenes help function wins tap 1 first. F1 inside conversations and the board still works (r9 6340, r3 4271).
- suggestion: Let nav_help (walking, cursor, step mode just toggled) take priority over the job hint, or append the job hint after the context help. Otherwise change the F7 message.

## [minor] Look cursor calls the post office counter and Pelly's tile 'empty' (walkable), while the facing reader calls the counter 'Wall'
- module: nav
- evidence: r3: the tracker puts Pelly at (4,2) (6073), and nav says Pelly is unreachable (6610 'near: target unreachable'). From (4,4) facing north, the facing reader says 'Wall' (8400). Then CURSOR_UP reads 'empty, 2 north' at CURSOR 4,2 (8626). CURSOR_RESET reads 'empty, 1 north' at CURSOR 4,3, the counter tile (8938). C on 3,1 reads 'Nothing, on floor, walkable, ... unreachable' (8815).
- suggestion: Mark indoor counter and wall tiles as blocked, as the facing reader does, and include NPC actors standing on the cursor tile.

## [minor] Museum entrance hall lists a second, unreachable 'Exit'
- module: tracker
- evidence: flow 21618 'Exit, 6 south, 2 west, 5 of 6' (5,12) and flow 21638 'Exit, 8 south, 2 west, 6 of 6', key 9000E005 at (5,14), dist=-1. The Buildings count in the hall is 6 (r5 22408).
- suggestion: Merge exit tiles that belong to the same door, or drop exit units the walking flood can't reach.

## [minor] Town tracker lists unreachable island objects without saying they are on the island; the Flowers category is entirely island flowers
- module: tracker
- evidence: r1 6852 and r3 2654: 'Flowers, 34. Blue cosmos, 94 south, 16 east'. All 34 are at z 131-141 with dist=-1 (r1 list); the town has none. Island shells are in Items (idx 20-22, dist -1), 'Bud's cottage' is in Buildings, and 'Dock' and 'Town flag' are in Landmarks, all with dist -1.
- suggestion: Leave island acres out of the town lists (or move them to an 'Island' group), or add ', on the island' to their names.

## [minor] Museum exhibit spots are filed under a different category in each room
- module: tracker
- evidence: Aquarium: 'Signs, 5. Fish tank sign 3...' (r6 10145). Insect room: 'Signs, 6. Insect display sign 6...' (r10 7613). Fossil room: 'Furniture, 25. Empty fossil stand' (r6 13032). Art gallery: 'Landmarks, 15. Empty frame 5' (r10 5428).
- suggestion: Use one category for all exhibits (Signs, or a dedicated Exhibits category).

## [minor] Bulletin board gives no feedback when flipping past the newest post
- module: menu2
- evidence: r3: the board opens on 'Post 4 of 4' (2942). Stick right at 3094 produced no speech. Stick left at 3252 gave 'Post 3 of 4'.
- suggestion: Say 'Newest post' or 'Oldest post', or play the wrap/edge cue, when a flip does not change the page.

## [minor] O key and F1 describe the planting job differently
- module: info
- evidence: O at r1 4484: 'plant the flower seeds in front of the shop' (info.c:687). F1 at r2 7205: 'anywhere outdoors in town' (scenes.c:1184). Tom Nook in the game: 'plant some trees and flowers around my shop' (pt_fixture run10 34885).
- suggestion: Use one wording in both modules that matches what actually completes the task.

## [minor] F reads a different tile than the one the approach just said 'Press Space to read' for
- module: tracker
- evidence: r6 10762: 'Arrived, Fish tank sign 1...', approach mode=3 win=2800, 'in position', 'Press Space to read'. F at 10883 said 'Floor'. A at 10986 still read 'Awaiting a kind donation'. After the dialogue the facing reader said 'Fish tank sign 1..., press Space facing north' (11472). The approach accepts up to about 56 degrees off north, but F uses the 45-degree yaw_dir4 sector.
- suggestion: After a read approach, turn the player into the dir4 sector of the target (or narrow the window to under 0x2000), so F and the hint agree.

## [minor] C re-reads stale context after an automatic facing announcement
- module: world
- evidence: r8: F at 6051, during Booker's dialogue, said 'Floor'. The automatic facing read said 'Booker' at 6232. C at 6410 said 'Nothing. Ground floor. Tile 5, 8', but Booker is at (5,8), 1 north (7882). Same pattern in r5 at 9615, 9792 and 9974.
- suggestion: Update pca_set_context_text when the automatic facing reader speaks, or clear the facing context when the facing tile changes.

## [minor] Acre announcement held back during auto-walk is spoken in the middle of the next conversation
- module: world
- evidence: r2 8701: 'Porter: Ooh! Eek!...' then 8706 'Acre A-3, Train station, Statue'. r6: 5931 Porter page, then 5941 the acre line.
- suggestion: Drop or shorten the deferred acre line once a dialogue opens, or speak it right on arrival before the A press.

## [minor] 'Can't walk now' does not say why (a conversation's last page is still open)
- module: tracker
- evidence: r8 5118: End right after Booker's last page 'You can take anything, I think...' (4838) said only 'Can't walk now'. The dialogue stayed open until another button press (closed at 6174). Same at r5 8682, 11309, 13701 and flow 17208/17270. A blind player can't tell that a dialogue is still waiting.
- suggestion: When msg_open, say 'Can't walk now: conversation open, press Space or Left Shift', and consider a short 'page done / waiting' cue in the dialog module.

## [minor] Look cursor wording: lowercase 'empty' and internal 'unit X Y' in the C details
- module: nav
- evidence: r6 3716 'empty, 2 south'. r6 4031 'Nothing, on stone, walkable, 4 south, 2 west, 5 steps away, acre B-3, unit 8 9'. flow 5709 '... unit 9 9'.
- suggestion: Capitalize the first word ('Empty' or 'Open ground'), and drop 'unit X Y' or say 'column/row' as Alt+G does.

## [minor] Only 'Can't' is spoken when sending an empty letter slot at the post office
- module: menu
- evidence: r3 7318 'Send which letter?', 7333 'Empty letter slot', then each A gives an error buzzer and only 'Can't' (7525-7875). The player has no letters (P: 'No letters').
- suggestion: Say 'No letter in this slot', or announce 'You have no letters' when the menu opens.

Worked:
- Fixture load: town and acre spoken on arrival ('! !, acre B-3'); leaving any building announces the town and acre
- Info keys outdoors and indoors all answer: T (adds 'Outside: clear' indoors), B, G, Alt+G, H, P, V, N, U, M, O, F, Alt+F, Ctrl+F, C
- Tracker lists every category with count, name, direction and step count (plus the acre on Home); End walks to buildings, NPCs, landmarks, signs and markers with 'Walking to X, N steps' and 'Arrived, X'
- Bulletin board: reached via tracker with 'press Space facing north'; opening reads post count, number, date and text; left/up/down flip and read each post; F1 gives board help; B says 'Closed'
- Post office inside: 'Post office', Pelly in the tracker, 'Arrived near Pelly', dialogue and the 3-option choice read with position ('Save a letter, 2 of 3'), the letter menu, and the exit back to town
- Villager house: End on Otis's house gave 'Arrived, Otis's house' and 'Press Space to enter'; A entered; the room was named and furniture listed in tracker and Ctrl+F; the exit walk-out worked
- Dump and wishing well: arrival, acre label ('Acre A-4, Dump, railroad'; 'Acre D-4, Wishing well') and F 'Dump, blocked' / 'Wishing well, blocked'
- Police station: Booker's automatic dialogue read; lost-and-found items named 'Keg, lost and found'; 'Press Space to claim it'; the claim dialogue and choice read; the keg appears in P; Copper's goodbye on exit read
- Museum: 'Museum entrance hall', Blathers' dialogue and 3-option choice, room doors named ('Door to Museum aquarium' etc.), each room named on entry, exhibit signs read with 'Fish tank sign 3, 0 of 9 on display', and 'Press Space to read' then 'Awaiting a kind donation'
- Tortimer's introduction dialogue with a 4-option choice fully read
- Markers: 'Marker 1 empty. Double tap Alt+1 to save this spot', 'Marker 1 saved here', 'Marker 1, here', double-tap walk-back over 24 and 57 steps, triple tap 'Marker 1 cleared'; markers are kept per scene
- Look cursor: Ctrl+arrows name the tile and offset ('Empty house, 4 south', 'Bulletin board, blocked, 2 north'); C gives details; Ctrl+Enter walks there; Ctrl+Backspace resets
- F7 announces 'Step movement on' / 'Step movement off'
- Free walking across an acre border announces the new acre ('Acre B-2, bridge, river'); the facing reader names things while walking (house, mailbox, door with its Space hint, gyroid)
- No unwanted repeated speech found across 15 runs; every repeat came from the script's own key presses

