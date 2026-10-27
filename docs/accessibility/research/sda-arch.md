# Stardew Access: design digest and a C architecture for the ACGC PC port

Scope: the Stardew Access mod (SDA) at `C:/Users/<user>/stardew-access`. It is C#, SMAPI and Harmony, version `1.7.0-beta.2` per `stardew-access/manifest.json`, and its git HEAD is `c3568b6`. This report covers how SDA talks to screen readers, how it narrates menus, dialogue, text entry and warnings, how it handles config and keybindings, and how it does i18n. It ends with a concrete C11 architecture for `C:/Users/<user>/ACGC-PC-Port/pc/src/pc_access_*.c`.

All SDA paths below are relative to `C:/Users/<user>/stardew-access/stardew-access/` unless they start with `docs/` or are absolute. I modified no repository files.

---

## 0. TL;DR

1. **Screen reader layer.**
   - **Current SDA.** No Tolk call is left in today's code. Since commit `86e9a74` (2024-03-06, "Implement CrossSpeak") SDA uses the NuGet package `TOWK.Utility.CrossSpeak 1.0.0`, which wraps Tolk on Windows. The calls it makes are `TrySAPI(true)`, `Initialize()`, `DetectScreenReader()`, `Output(text, interrupt)` and `Close()`.
   - **Historical SDA.** The older `ScreenReaderWindows.cs` called `Tolk.TrySAPI(true)`, `Tolk.Load()`, `Tolk.DetectScreenReader()`, `Tolk.Output(text, interrupt)` and `Tolk.Unload()`.
   - **Calls SDA never makes.** It never calls `Silence`, `IsSpeaking`, `PreferSAPI` or `Braille`. The only way it stops speech is by passing `interrupt=true` on the next output.
2. **DLLs.**
   - The current SDA tree contains no Tolk or NVDA DLLs.
   - The history (`86e9a74^:stardew-access/libraries/windows/`) had `Tolk.dll`, `nvdaControllerClient64.dll` and `SAAPI64.dll`. All three are x64 only (PE machine `0x8664`, which I verified). No 32-bit versions exist anywhere in the repo.
   - The repo root carries `LICENSE-TOLK` (LGPL-3.0) and `LICENSE-NVDA` (LGPL-2.1).
   - The ACGC port already vendors a 32-bit Prism `pc/lib/prism/prism.dll` (PE machine `0x014c`, verified). Prism embeds the NVDA controller RPC stubs (it imports `RPCRT4.dll`; see `NOTICE-PRISM.txt`), so **no `nvdaControllerClient32.dll` is needed**.
3. **Deduplication.** SDA dedups by **state, not by time**. Each "channel" keeps the last query string (general, menu, chat, tile) and drops a message whose query equals the previous one. Menu narration builds the query as `text + index` so that two identical items in different slots are both spoken. Menu state is cleared when a menu closes (`Cleanup`).
4. **Speech history.** History is a 20-entry ring with no consecutive duplicates. Repeat-last speaks with `excludeFromBuffer=true`, so repeating does not pollute the history. Pressing repeat several times, each press within 500 ms of the last, steps one entry further back. After 500 ms idle it resets to the newest entry.
5. **Interrupt vs queue.** Almost everything **interrupts**: menus, dialogue, tile reading, hotkey answers, warnings, location and slot changes, HUD messages. A few things **queue** (`interrupt=false`): chat auto-read, "You've got mail" (TTS fallback), letter-viewer button hints (they follow the letter body), debug tile indexes appended after a tile name, intro and cutscene text, and festival race text.
6. **Menu narration.**
   - Every frame a draw postfix finds the hovered or focused element and builds a string, which goes through `SayWithMenuChecker`.
   - String order is **name first, then state or details, then description**.
   - Position counters ("x of y") are used only for paged or grouped content: letters ("Page 2 of 3"), item lists, and object-tracker groups ("12-40, 2 of 5").
   - Inventory slots do **not** speak their index.
   - Menu titles and instructions are spoken once on entry through a one-shot "NoQuery" prefix.
7. **Dialogue narration.**
   - SDA speaks the **whole current page at once**, without waiting for the typewriter effect, and suppresses it while the box is transitioning.
   - NPC dialogue is formatted `"{npc} said, {text}"`.
   - Questions are formatted `"{question}\n1: {answer}"` the first time; after that only `"2: {answer}"` is spoken as the cursor moves.
   - A manual re-read key bypasses dedup.
8. **Text entry.** While a text box is selected, the **whole current text** is re-spoken (interrupting) every time it changes. A global "a text box is active" flag gates hotkeys so that typing does not trigger them. Esc deselects the box.
9. **Warnings.**
   - Health and stamina warn when they cross 50, 25 or 10 percent going down.
   - Time warns at midnight and at 1 am.
   - After a warning, the auto tile reader pauses for 2.5 s so it cannot interrupt the warning.
   - A full inventory has **no dedicated code**. It is spoken through generic HUD-message narration, which drops repeats: digits are stripped before comparing, and the same object within 5000 ms is ignored.
10. **Config.** Config is a flat JSON POCO with bool toggles, ints, and `KeybindList` strings. In those strings `+` means a combo and `,` separates alternatives. Toggle commands write the config back to disk immediately. Verbosity is controlled by many independent `Disable*`/`Verbose*` flags rather than a single level.
11. **i18n.** SDA uses Project Fluent `.ftl` files split by category (default, menu, mini_games, character_creation_menu, static_tiles, commands, dynamic_tiles).
    - Named tokens and selectors (`{$x -> [0] .. *[1] ..}`) are used for plurals and states.
    - Custom functions: `EMPTYSTRING()`, `SIGNOFNUMBER()`, `PLURALIZE()`.
    - A key suffix `key[3]` appends " 3".
    - A missing key returns the key itself.
12. **C port.** Reuse the existing `pc_access_speech.c` (Prism) and `pc_access_audio.c`, and add:
    - a feature table with per-frame `update` and `on_key` functions;
    - per-channel "checker" dedup and menu prefix/suffix;
    - a 500 ms multi-tap repeat;
    - a keybind parser with exact-modifier matching;
    - a **keyboard "access layer"**: while an unbound modifier is held, `PADRead` ignores game key bindings. This is the C equivalent of SMAPI `Input.Suppress`.
    - a narrator for each game subsystem that polls state and diffs it against the previous frame;
    - a key=value string table for i18n;
    - an `access.ini` config file.
13. **Hotkey conflicts.** The ACGC default keymap uses W, A, S, D, arrows, Space, LShift, Return, X, Y, Z, Q, E, I, J, K, L, plus Tab (typing), Esc (pause) and F3 (speedhack). Most SDA default keys (J, K, L, I, Q, arrows, LShift+…) **conflict** and must be remapped (section 11.6).

---

## 1. Files read

| Area | Path(s) |
|---|---|
| Entry and lifecycle | `ModEntry.cs` (class `MainClass`) |
| Screen reader | `ScreenReader/IScreenReader.cs`, `ScreenReader/ScreenReaderImpl.cs`; history: `git show 86e9a74^:stardew-access/ScreenReader/{ScreenReaderWindows,ScreenReaderAbstract,ScreenReaderController,NativeMethods,ScreenReaderLinux}.cs`, `86e9a74^:stardew-access/stardew-access.csproj` |
| Features | `Features/FeatureManager.cs`, `Features/FeatureBase.cs`, `Features/PlayerTriggered.cs`, `Features/GameStateNarrator.cs`, `Features/Warnings.cs`, `Features/ReadTile.cs`, `Features/Radar.cs`, `Features/ObjectTracker.cs`, `Features/TrackedObjects.cs`, `Features/GridMovement.cs`, `Features/TileViewer/TileViewer.cs` |
| Utils | `Utils/BoundedQueue.cs`, `Utils/InventoryUtils.cs`, `Utils/ClickableComponentUtils.cs`, `Utils/OptionsElementUtils.cs`, `Utils/CommonUIButton.cs`, `Utils/MouseUtils.cs`, `Utils/InputUtils.cs`, `Utils/CurrentPlayer.cs`, `Utils/Category.cs`, `Utils/TileInfo.cs` (priority chain), `Utils/MovementHelpers.cs`, `Utils/Pathfinder.cs` |
| Patches | `Patches/OtherMenuPatches/{DialogueBoxPatch,ChooseFromListMenuPatch,NamingMenuPatch,TextEntryMenuPatch,ConfirmationDialogMenuPatch,LetterViewerMenuPatch,NumberSelectionMenuPatch,BuildingSkinMenuPatch,PurchaseAnimalsMenuPatch}.cs`, `Patches/MenuWithInventoryPatches/{ShopMenuPatch,ItemGrabMenuPatch}.cs`, `Patches/GameMenuPatches/{InventoryPagePatch,MapPagePatch,GameMenuPatch}.cs`, `Patches/TitleMenuPatches/{TitleMenuPatch,LoadGameMenuPatch,CharacterCustomizationMenuPatch}.cs`, `Patches/MiscPatches/{TextBoxPatch,ChatBoxPatch,IClickableMenuPatch,Game1Patch,InstanceGamePatch,SoundsHelperPatch,DrawAboveAlwaysFrontLayerPatch,FarmerTeamPatch}.cs`, `Patches/QuestPatches/{QuestLogPatch,BillboardPatch}.cs`, `Patches/MiniGamesPatches/FishingMiniGamePatch.cs` |
| Commands | `Commands/CommandManager.cs`, `Commands/OtherCommands.cs` |
| Config | `ModConfig.cs`, `docs/config.md` |
| i18n | `Translation/{Translator,CustomFluentFunctions,ILanguageHelper,EnglishHelper}.cs`, `i18n/en.ftl`, `i18n/menu.en.ftl`, `i18n/commands.en.ftl`, `i18n/mini_games.en.ftl`, `i18n/static_tiles.en.ftl` |
| Sounds | `CustomSoundEffects.cs`, `assets/sounds/*.wav` |
| Data | `assets/TileData/tiles.json`, `dynamic_tile_categories.json` |
| Docs | `docs/README.md`, `docs/features.md`, `docs/keybindings.md`, `docs/commands.md`, `docs/config.md`, `docs/setup.md`, `docs/guides/stardew-access-guides.md`, `docs/guides/general-guides.md` |
| Licenses | `/LICENSE-TOLK` (LGPL v3), `/LICENSE-NVDA` (LGPL v2.1), `/invalid-selection-license.txt` (Pixabay) |
| ACGC side (context) | `pc/DOCUMENTATION.md`, `pc/include/pc_access.h`, `pc/src/pc_access_speech.c`, `pc/src/pc_access_audio.c`, `pc/lib/prism/prism.h`, `pc/src/pc_keybindings.c`, `pc/src/pc_pad.c`, `pc/src/pc_main.c` (event loop), `pc/src/pc_typing.c`, `pc/include/pc_settings.h`, `pc/src/pc_settings.c` |

---

## 2. Screen reader layer

### 2.1 Current SDA implementation (CrossSpeak)

`ScreenReader/ScreenReaderImpl.cs:59-100`:

```csharp
public BoundedQueue<string> SpokenBuffer { get; set;} = new BoundedQueue<string>(size: 20, allowDuplicacy: false);

public void InitializeScreenReader()
{
    Log.Info("Initializing CrossSpeak...");
    CrossSpeakManager.Instance.TrySAPI(true);
    if (!CrossSpeakManager.Instance.Initialize())
    {
        Log.Error("None of the supported screen readers is running");
        return;
    }
    string name = CrossSpeakManager.Instance.DetectScreenReader();
    if (name != null) Log.Info($"The active screen reader driver is: {name}");
    else Log.Info("Screen reader successfully initialized.");
}

public void CloseScreenReader() => CrossSpeakManager.Instance.Close();

public bool Say(string text, bool interrupt, bool excludeFromBuffer = false)
{
    if (string.IsNullOrWhiteSpace(text)) return false;
    if (!MainClass.Config.TTS) return false;                 // master TTS toggle
    if (text.Contains('^')) text = text.Replace('^', '\n');  // game uses ^ as line break
    if (!excludeFromBuffer) SpokenBuffer.Add(text);          // history BEFORE output
    if (!CrossSpeakManager.Instance.Output(text, interrupt))
    {
        Log.Error($"Failed to output text: {text}");
        return false;
    }
#if DEBUG
    Log.Verbose($"Speaking(interrupt: {interrupt}) = {text}");
#endif
    return true;
}
```

Lifecycle:

- **Lazy init.** `MainClass.ScreenReader` (`ModEntry.cs:35-48`) creates `ScreenReaderImpl` and calls `InitializeScreenReader()` the first time it is accessed.
- **Close.** `CloseScreenReader()` runs from `AppDomain.DomainUnload`/`ProcessExit` (`ModEntry.cs:109-121`) and from a Harmony prefix on `InstanceGame.Exit` (`Patches/MiscPatches/InstanceGamePatch.cs`).
- **Re-init.** The console/chat command `refsr` calls `InitializeScreenReader()` again (`Commands/OtherCommands.cs`, `RefreshScreenReader_refsr`). This is how a user recovers after starting NVDA late.
- **Startup announcement.** On the first `Display.Rendering` event SDA says `menu-title-stardew_access_loaded` = "Stardew Access version {$version} Loaded {with cheats enabled}", with `interrupt=true` (`ModEntry.cs:180-192`).

### 2.2 Historical Tolk implementation (before 2024-03-06)

From `git show 86e9a74^:stardew-access/ScreenReader/ScreenReaderWindows.cs`:

```csharp
public override void InitializeScreenReader()
{
    if (MainClass.ModHelper is not null)
    {
        string dllDirectory = Path.Combine(MainClass.ModHelper.DirectoryPath, "libraries", "windows");
        NativeMethods.SetDllDirectory(dllDirectory);   // kernel32 SetDllDirectoryW
    }
    Log.Info("Initializing Tolk...");
    Tolk.TrySAPI(true);      // allow SAPI fallback when no screen reader is running
    Tolk.Load();
    Log.Info("Querying for the active screen reader driver...");
    string name = Tolk.DetectScreenReader();
    if (name != null) { Log.Info($"The active screen reader driver is: {name}"); isLoaded = true; }
    else { Log.Error("None of the supported screen readers is running"); isLoaded = false; }
}
public override void CloseScreenReader() { if (isLoaded) { Tolk.Unload(); isLoaded = false; } }
public override bool Say(string text, bool interrupt)
{
    if (string.IsNullOrWhiteSpace(text)) return false;
    if (!isLoaded) return false;
    if (!MainClass.Config.TTS) return false;
    if (text.Contains('^')) text = text.Replace('^', '\n');
    if (!Tolk.Output(text, interrupt)) { Log.Error(...); return false; }
    return true;
}
```

Notes:

- `NativeMethods.cs` declares `[DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)] static extern bool SetDllDirectory(string lpPathName);`. SDA calls it before `Tolk.Load()` so that Tolk finds `nvdaControllerClient64.dll` and `SAAPI64.dll` beside itself (commit `32db14b`, "add <modpath>/libraries/windows to the dll search path before loading Tolk").
- Quirk: if `DetectScreenReader()` returns null, `isLoaded=false` and nothing is ever spoken. With `TrySAPI(true)`, Tolk normally reports "SAPI", so this only happens when even SAPI fails.
- Linux used `libspeechdwrapper.so` with exports `Initialize`, `Speak(GoString, bool)` and `Close`. macOS used `libspeak.dylib`. Neither matters for the port.

### 2.3 How the DLLs were shipped, and what exists now

| Where | File | Size | Arch | Status |
|---|---|---|---|---|
| `git 86e9a74^:stardew-access/libraries/windows/Tolk.dll` | Tolk | 123392 | x64 (`0x8664`) | removed by `86e9a74` |
| `git 86e9a74^:stardew-access/libraries/windows/nvdaControllerClient64.dll` | NVDA controller client | 153600 | x64 | removed |
| `git 86e9a74^:stardew-access/libraries/windows/SAAPI64.dll` | System Access API | 85984 | x64 | removed |
| `git 86e9a74^:stardew-access/TolkDotNet.dll` | managed wrapper | 4096 | AnyCPU | removed |
| current tree | none | | | CrossSpeak NuGet bundles its own natives (`BundleExtraAssemblies=ThirdParty` in `stardew-access.csproj`) |
| `/LICENSE-TOLK` | LGPL-3.0 text | 7814 | | still shipped |
| `/LICENSE-NVDA` | LGPL-2.1 text | 26938 | | still shipped |

- The old csproj copied each native DLL with `<None Update="libraries\windows\Tolk.dll"><CopyToOutputDirectory>Always</CopyToOutputDirectory></None>` and the same for the others.
- **No 32-bit Tolk, NVDA client or SAAPI DLL exists anywhere** in the repo, its history, or under `C:\Users\<user>` (I searched `stardew-access`, `.nuget`, `ACGC-PC-Port` and the temp folders).
- **What the 32-bit ACGC exe has instead:**
  - `C:/Users/<user>/ACGC-PC-Port/pc/lib/prism/prism.dll`: 756224 bytes, **x86 (`0x014c`)**, Prism v0.18.3, built by `pc/tools/build_prism_x86.ps1` with MSVC Win32.
  - Its import table lists `ADVAPI32, KERNEL32, OLEAUT32, RPCRT4, SHLWAPI, UIAutomationCore, USER32, XmlLite, ole32` and **no** `nvdaControllerClient*.dll`.
  - `NOTICE-PRISM.txt` says: "On Windows, Prism includes NVDA controller client RPC definitions … (and generated RPC stubs …)". NVDA is therefore reached directly over RPC.
  - Licenses to ship: `LICENSE-PRISM.txt` (MPL-2.0) and `NOTICE-PRISM.txt`.

### 2.4 Tolk C API reference

I took these signatures from upstream `Tolk.h` (dkager/tolk, and the ndarilek fork that SDA's README links). **Tolk.h is not in the SDA repo, so check it against the copy you link.**

```c
#define TOLK_CALL __cdecl   /* in Tolk.h, all exports are __cdecl */
void           TOLK_CALL Tolk_Load(void);                 /* init COM + load drivers */
bool           TOLK_CALL Tolk_IsLoaded(void);
void           TOLK_CALL Tolk_Unload(void);
void           TOLK_CALL Tolk_TrySAPI(bool trySAPI);      /* include SAPI in the driver list (default false) */
void           TOLK_CALL Tolk_PreferSAPI(bool preferSAPI);/* put SAPI first instead of last */
const wchar_t* TOLK_CALL Tolk_DetectScreenReader(void);   /* L"NVDA", L"JAWS", L"SAPI", ... or NULL */
bool           TOLK_CALL Tolk_HasSpeech(void);
bool           TOLK_CALL Tolk_HasBraille(void);
bool           TOLK_CALL Tolk_Output(const wchar_t* str, bool interrupt); /* speech + braille */
bool           TOLK_CALL Tolk_Speak(const wchar_t* str, bool interrupt);  /* speech only */
bool           TOLK_CALL Tolk_Braille(const wchar_t* str);
bool           TOLK_CALL Tolk_IsSpeaking(void);           /* false for NVDA/JAWS (unsupported) */
bool           TOLK_CALL Tolk_Silence(void);
```

- Strings are UTF-16, so the C side needs `MultiByteToWideChar(CP_UTF8, …)`.
- Tolk loads its drivers by DLL name from the search path. The 32-bit names are `nvdaControllerClient32.dll`, `SAAPI32.dll` and `dolapi32.dll`. JAWS, Window-Eyes, ZoomText and SAPI are reached over COM.
- **NVDA controller client API.** The MIDL-generated exports are `error_status_t __stdcall nvdaController_testIfRunning(void)` (returns 0 when NVDA is running), `nvdaController_speakText(const wchar_t*)`, `nvdaController_cancelSpeech(void)` and `nvdaController_brailleMessage(const wchar_t*)`. Newer clients also export `nvdaController_speakSsml` and `nvdaController_getProcessId`.
  - `speakText` queues. To interrupt, call `cancelSpeech()` first; Tolk's NVDA driver does exactly that when `interrupt=true`.
  - On 32-bit, `__stdcall` matters: check the export names with `objdump -p`.
- **Recommendation: don't add Tolk at all.** The port already has Prism, which covers everything SDA used plus `is_speaking`, braille and rate/volume control. Mapping:

| Tolk / CrossSpeak | Prism (`pc/lib/prism/prism.h`) | Already used in `pc_access_speech.c`? |
|---|---|---|
| `Tolk_Load()` | `prism_init(NULL)` then `prism_registry_acquire_best(ctx)` | yes |
| `Tolk_TrySAPI(true)` | automatic: Prism's registry ranks SAPI and OneCore as lower-priority fallbacks | n/a |
| `Tolk_PreferSAPI(true)` | `prism_registry_acquire(ctx, PRISM_BACKEND_SAPI)` (or `PRISM_BACKEND_ONE_CORE`) | no; could become a config option `speech_backend=sapi` |
| `Tolk_DetectScreenReader()` | `prism_backend_name(backend)` | yes (logged) |
| `Tolk_Output(s, interrupt)` | `prism_backend_output(backend, utf8, interrupt)` (speech + braille) | yes |
| `Tolk_Speak(s, interrupt)` | `prism_backend_speak(...)` | resolved, unused |
| `Tolk_Braille(s)` | `prism_backend_braille(backend, utf8)` | no |
| `Tolk_Silence()` | `prism_backend_stop(backend)` | yes (`pc_access_silence`) |
| `Tolk_IsSpeaking()` | `prism_backend_is_speaking(backend, &out)` (check `PRISM_BACKEND_SUPPORTS_IS_SPEAKING` via `prism_backend_get_features`) | no |
| `Tolk_Unload()` | `prism_backend_free`, `prism_shutdown` | yes |
| re-init (`refsr`) | `acquire_backend()` again | yes (`pc_access_speech_redetect`, also triggered automatically when output fails) |

Backend IDs are at `prism.h:255-275`, for example `PRISM_BACKEND_NVDA 0x89CC19C5C4AC1A56`, `PRISM_BACKEND_SAPI 0x1D6DF72422CEEE66`, `PRISM_BACKEND_JAWS 0xAC3D60E9BD84B53E`, `PRISM_BACKEND_ONE_CORE 0x6797D32F0D994CB4`.

### 2.5 Dedup "checkers" (port these exactly)

`ScreenReaderImpl.cs` holds one "previous query" string per channel. Every variant returns `true` only if it actually spoke.

| Method (line) | State it compares | Rule |
|---|---|---|
| `Say` (82) | none | always speaks (if non-blank and TTS is on) |
| `SayWithChecker(text, interrupt, customQuery)` (110) | `prevText` | `query = customQuery ?? text`; skip if the query is blank or `== prevText`; else store it and `Say` |
| `SayWithMenuChecker(text, interrupt, customQuery)` (132) | `prevMenuText`, `prevMenuPrefixText`, `prevMenuSuffixText` | skip only if the query **and** current prefix **and** current suffix all equal the stored ones. Speaks `NoQueryPrefix + Prefix + text + Suffix + NoQuerySuffix`, then **clears the NoQuery prefix and suffix (one-shot)** |
| `SayMenuElement(IScreenReadable)` (160) | reference equality with `prevMenuElement`, plus text, prefix and suffix | speaks `text + "\n" + description`, where the description is included only if it changed or the element changed |
| `SayMenuElement(text, description, …)` (179) | `prevMenuText` + prefix/suffix, `prevMenuElementDescription` | same, keyed on a string |
| `SayWithChatChecker` (197) | `prevChatText` | separate channel so chat cannot clobber menu state |
| `SayWithTileQuery(text, x, y, …)` (206) | `prevTextTile` | query is `$"{text} x:{x} y:{y}"`, so the same name on a different tile is spoken again |
| `Cleanup()` (217) | resets `PrevMenuQueryText`, `MenuPrefixText`, `MenuSuffixText`, `prevMenuElementDescription` | called whenever a menu closes |

`SayWithMenuChecker`, verbatim (`ScreenReaderImpl.cs:132-150`):

```csharp
customQuery ??= text;
if (string.IsNullOrWhiteSpace(customQuery)) return false;
if (prevMenuText == customQuery && prevMenuSuffixText == MenuSuffixText && prevMenuPrefixText == MenuPrefixText)
    return false;
prevMenuText = customQuery;
prevMenuSuffixText = MenuSuffixText;
prevMenuPrefixText = MenuPrefixText;
bool re = Say($"{MenuPrefixNoQueryText}{MenuPrefixText}{text}{MenuSuffixText}{MenuSuffixNoQueryText}", interrupt, excludeFromBuffer: excludeFromBuffer);
MenuPrefixNoQueryText = "";
MenuSuffixNoQueryText = "";
return re;
```

How the prefix and suffix are used:

- **`MenuPrefixNoQueryText` (one-shot context, not part of the dedup key).** It speaks a menu title or instruction once, ahead of the next element. Examples:
  - `LoadGameMenuPatch.cs:59`: "Really delete farm? " before "OK button".
  - `PurchaseAnimalsMenuPatch.cs:88`: "Enter the name of animal in the name text box."
  - `BuildingSkinMenuPatch.cs:32`: the current skin name, followed by `PrevMenuQueryText = ""` to force a re-speak.
  - `PondQuerMenuPatch.cs:58`.
- **`MenuSuffixText` (persistent, part of the key).** `BillboardPatch.cs:77` sets it to "Left click to accept quest."; while it stays set, the same element is not repeated.
- **Forcing a re-speak.** Code that wants the current element spoken again sets `MainClass.ScreenReader.PrevMenuQueryText = ""` (`MasteryTrackerMenuPatch.cs:23`, `PrizeTicketMenuPatch.cs:28`).

**Tile channel reset.** `ReadTile.Run` (`Features/ReadTile.cs:130-133`) clears `PrevTextTile` whenever the facing tile changes. As a result, walking from rock A to grass to rock A says "rock" twice, while standing still in front of a rock says it only once.

**Inventory slot dedup key.** `InventoryUtils.CheckAndSpeak` is `SayWithMenuChecker(toSpeak, true, $"{toSpeak}:{hoveredInventoryIndex}")` (`Utils/InventoryUtils.cs:466-467`). Two "Empty Slot" entries in adjacent slots are both spoken because the key includes the index.

**Shop key.** `$"{__instance.currentItemIndex}:{__instance.currentlySnappedComponent.myID}:{toSpeak}"` (`ShopMenuPatch.cs:133`).

### 2.6 History buffer and "speak previous"

- **Buffer.** `Utils/BoundedQueue.cs` is a circular buffer of size 20 with `allowDuplicacy:false`. `Add()` ignores null or blank values and **ignores a value equal to the last element** (it only checks consecutive duplicates). When full, it overwrites the oldest. `this[^n]` indexes from the end (`[^1]` is the newest).
- **Repeat key.** Default is `LeftAlt + Space, RightAlt + Space` (`ModConfig.cs:417`). The handler is `Features/PlayerTriggered.cs:22-55`:

```csharp
private static Timer repeatTextTimer = new(500);
private static int repeatTextIndex, repeatTextTimerCount;
// ctor: repeatTextTimer.Elapsed += (_, _) => { repeatTextTimerCount--; if (repeatTextTimerCount == 0) { repeatTextIndex = 1; repeatTextTimer.Stop(); } };
if (MainClass.Config.RepeatLastTextKey.JustPressed())
{
    MainClass.ScreenReader.Say(MainClass.ScreenReader.SpokenBuffer[^repeatTextIndex], true, excludeFromBuffer: true);
    repeatTextIndex++;          // next press goes one older
    repeatTextTimerCount++;     // 500 ms after the LAST press → reset to newest
    repeatTextTimer.Start();
    return true;
}
```

  The repeat key works everywhere, including inside menus, because it is checked before the "exit if in a menu" guard.
- **`rlt <n>` command** (`OtherCommands.cs`). It speaks `SpokenBuffer[^n]` with `excludeFromBuffer: true`.
- **Second buffer for HUD messages.** `GameStateNarrator.HudMessagesBuffer` is a `BoundedQueue(size: 9, allowDuplicacy: true)`. While the chat box is open, RightAlt+1..9 (or LeftAlt+LeftShift+1..9) reads the nth newest HUD message (`ChatBoxPatch.cs:312-346`). LeftAlt+1..9 reads the nth newest chat message. While Alt is held, text input is blocked so the digit is not typed.

### 2.7 Interrupt vs queue: complete policy table

I took these from every `Say*` call site; the full list of `interrupt=false` calls came from grepping `Say...(..., false)`.

| Message type | Call | interrupt | Dedup |
|---|---|---|---|
| Hovered or focused menu element (all menus) | `SayWithMenuChecker` / `TranslateAndSayWithMenuChecker` | **true** | menu channel |
| Dialogue page and answer cursor | `SayWithMenuChecker(text, true, checkQuery)` | **true** | menu channel, key = answer text |
| Dialogue manual re-read (key R) | `Say(text, true)` | **true** | none |
| Confirmation dialog / number selection / naming | menu checker | **true** | menu |
| Text box contents while typing | `Say(text, true)` when text changed | **true** | own `textBoxQuery` |
| Letter body (with page prefix) | `SayWithMenuChecker(toSpeak, true)` | **true** | menu |
| Letter hovered buttons / grabbable items | `Say(toSpeak, false)` behind the local `letterViewerQueryText` check | **false (queued after the body)** | local |
| Auto read tile (facing tile) | `SayWithTileQuery(name, x, y, true)` | **true** | tile channel |
| Manual read tile (J / Alt+J) | `Say(Translate("feature-read_tile-manually_triggered_info"), true)` | **true** | none |
| Debug tile indexes after the name | `Say(output, false)` | **false** | none |
| Hotkey answers (position, location, health, money, time) | `Say` / `TranslateAndSay(..., true)` | **true** | none |
| Location changed "X Entered" | `Say(..., true)` | **true** | reference compare with the previous location |
| Selected toolbar item changed "X Selected" | `Say(..., true)` | **true** | reference compare with the previous item |
| HUD messages (incl. "Inventory full") | `Say(toSpeak, true)` | **true** | digit-normalised + 5000 ms + object-identity |
| Warnings (health, stamina, time) | `Say(..., true)` then `ReadTile.PauseUntil(2500)` | **true** | threshold-crossing logic |
| You've got mail (TTS mode) | `TranslateAndSayWithChecker(..., false)` | **false** | general channel |
| Chat newest message (auto) | `SayWithChatChecker(toSpeak, false)` | **false** | chat channel |
| Chat browse PgUp/PgDn, Alt+n | `Say(..., true)` | **true** | none |
| NPC speech bubble "X says Y" | `SayWithChecker(..., true)` | **true** | general |
| Festival race text, Calico statue text | `SayWithChecker(..., false)` | **false** | general |
| Intro and Grandpa cutscene captions | `TranslateAndSay(..., false)` / `Say(..., false)` | **false** | none |
| Object tracker cycling and "Moving to x-y" | `Say` / `TranslateAndSay(..., true)` | **true** | none |
| Tile viewer cursor move "name, x, y" | `Say(..., true)` | **true** | none |
| Toggle feedback ("Grid movement status: Active") | `TranslateAndSay(..., true)` | **true** | none |
| Repeat last | `Say(buffer[^i], true, excludeFromBuffer: true)` | **true** | excluded from history |

Policy, in short:

- **Interrupt** for anything that answers the user's last action: navigation, key presses, a new menu or dialogue page.
- **Queue** only for supplementary info that should follow what is being spoken (hints after content, debug detail), and for ambient events that should not cut the user off (chat, mail, cutscene captions).
- To keep ambient auto-narration from cutting off important speech, SDA **pauses the auto-reader** (`ReadTile.PauseUntil(2500)`) instead of relying on a speech priority system.

### 2.8 Existing ACGC `pc_access_speech.c` compared with SDA

What the existing file already does:

- **Speech output and dedup.** `pc_access_speak(text, interrupt)` skips leading spaces and newlines, then drops text identical to the last text **within 400 ms** (`DEDUP_MS`, a time-based guard against polling jitter).
- **History.** A 32-entry ring (`HIST_COUNT`) that skips consecutive duplicates.
- **Repeat.** `pc_access_speech_repeat(step_older)` speaks from history, and `output_raw` does not push history, which matches SDA's `excludeFromBuffer`.
- **Re-acquire.** It re-acquires the backend automatically when output fails.

What SDA has that the port lacks:

1. **State-based dedup per channel** (`checker` variants) with an explicit custom query. The 400 ms time guard is no substitute: a menu cursor resting on an item must stay silent forever, not repeat every 400 ms. Keep the time guard only as a safety net.
2. **Menu prefix and suffix** and the **one-shot NoQuery prefix** (menu title on entry).
3. **Menu cleanup on close** (reset channel state).
4. **Automatic multi-tap repeat (500 ms window).** Today the caller has to pass `step_older`; the hotkey layer should compute it from a timer.
5. **Global TTS toggle** (`Config.TTS`) that suppresses `Say` but still allows history.
6. **`^` → newline replacement.** The AC equivalent is converting game control codes and line breaks during text decoding.
7. **A narration pause API**, for example `pca_autoread_pause(ms)`, so that warnings are not cut off by the auto readers.

---

## 3. Feature framework (FeatureManager / FeatureBase)

`Features/FeatureBase.cs`:

```csharp
public abstract class FeatureBase {
    public abstract void Update(object? sender, UpdateTickedEventArgs e);                // every game tick (60/s)
    public virtual bool OnButtonPressed(object? sender, ButtonPressedEventArgs e) => false; // true = handled, stop chain
    public virtual void OnButtonsChanged(object? sender, ButtonsChangedEventArgs e) {}
    public virtual void OnPlayerWarped(object? sender, WarpedEventArgs e) {}
}
```

`Features/FeatureManager.cs:11-22` defines the order, which matters because `OnButtonPressed` stops at the first feature that returns `true`:

```csharp
private static readonly List<FeatureBase> AllFeatures = [
    KonamiCode.Instance, PlayerTriggered.Instance, ReadTile.Instance, TileViewer.Instance,
    GridMovement.Instance, ObjectTracker.Instance, GameStateNarrator.Instance, Warnings.Instance, Radar.Instance ];
```

- **`UpdateEvent`** calls every feature's `Update` inside a try/catch. It logs the exception and rethrows.
- **`OnButtonPressedEvent`** first simulates mouse clicks for menus: LeftCtrl+Enter or `[` gives a left click, LeftShift+Enter or `]` gives a right click, but only when no text box is active. It then runs the feature chain.
- **`OnPlayerWarpedEvent`** fans out to every feature.

`ModEntry.cs` wiring:

- `Input.ButtonPressed` / `ButtonsChanged` go to FeatureManager.
- `GameLoop.UpdateTicked` runs, in order:
  1. a fallback menu-draw narrator for menus whose draw hook did not fire;
  2. `TileManager.EnsureLocationLoaded`;
  3. `FeatureManager.UpdateEvent`.
- `OneSecondUpdateTicked` runs the mail check.
- `DayStarted` resets `CheckedMailToday` and refreshes the tracker.
- `MenuChanged` calls `IClickableMenuPatch.Cleanup(oldMenu)` and clears `TextBoxPatch.activeTextBoxes`.
- `Player.Warped` runs `TileUtils.CleanupMaps`, then each feature's `OnPlayerWarped`.
- `Content.LocaleChanged` re-initialises the translator.

**Throttles.**

| Feature | Throttle |
|---|---|
| ReadTile auto | at most once per 100 ms (`_delay = 100`, `ReadTile.cs:33`); `PauseUntil(int time = 2500)` |
| GameStateNarrator HUD check | once per 300 ms |
| Radar sweep | every `Delay = 3000` ms within `Range = 5` tiles (BFS) |
| ObjectTracker auto-refresh | runs one of 7 change detectors (debris, objects, furniture, resourceClumps, terrainFeatures, largeTerrainFeatures, special) every 5 ticks, round-robin; rebuilds the list when any count changed |
| TileViewer key auto-repeat | 200 ms |

**Gating.** Most features return early when `!Context.IsPlayerFree`, meaning a menu, event or cutscene is up. ObjectTracker and GridMovement have an exception for the Haley beach event `id == "13"`.

**Threading note for the port.** SDA uses `System.Timers.Timer` and `Task.Delay` continuations that flip flags on worker threads. In C, do all of this on the game thread with `SDL_GetTicks()` deadlines checked inside `update()`. No threads are needed.

---

## 4. Menu narration patterns

### 4.1 Generic engine (`Patches/MiscPatches/IClickableMenuPatch.cs`)

- **Patched methods.** Postfixes on `IClickableMenu.draw(SpriteBatch)`, `draw(SpriteBatch,int,int,int)` and `drawHoverText(...)`. A postfix on `exitThisMenu` and a prefix on `Game1.exitActiveMenu` (`Game1Patch.cs`) call `Cleanup(menu)`.
- **Resolving the active menu** (`ActiveMenuOrSubMenu`, lines 134-170):
  1. `Game1.textEntry` (the on-screen keyboard) wins.
  2. Otherwise follow `GetChildMenu()` down to the deepest child.
  3. A TitleMenu with a `subMenu` resolves to the submenu.
  4. A GameMenu resolves to its current page (tab).
  5. A menu with a parent returns null, so the parent's draw can handle it.
- **Menus with custom code.** `SkipMenuTypes` (lines 19-102) lists menus that have a hand-written patch; the generic narrator skips them.
- **Fallback chain**, `DrawPatchDefaultHandler` (252-308), in order:
  1. if `currentlySnappedComponent` has `ScreenReaderText`, use it (`ClickableComponentUtils.NarrateComponent`);
  2. otherwise narrate options lists found by reflection (`OptionsElementUtils.NarrateOptionSlotsInMenuUsingReflection`, which needs fields `List<OptionsElement>`, `optionSlots` and `currentItemIndex`);
  3. reflection over every `ClickableComponent` field of the menu that is hovered. Non-generic fields come first so the **field name** maps to a common button label (`CommonUIButton.FromFieldName`: `okButton` gives "OK button", `upArrow` gives "Scroll up button", and so on);
  4. `allClickableComponents`;
  5. set `_tryHoverPatch = true`, so the next `drawHoverText` (the tooltip) is spoken: item details if there is an item, otherwise `"{boldTitle}, {text}"`.
- **`allowFallback` menus.** For OptionsPage, AdvancedGameOptions, LanguageSelectionMenu and MineElevatorMenu, the narrator falls back from `ScreenReaderText` to `name`, then to `label`.
- **`Cleanup(menu)`** (500-552) calls the per-menu `Cleanup()` (letters, crafting, dialogue, quest log, naming, number selection, …), then `ScreenReader.Cleanup()` and `InventoryUtils.Cleanup()`, and resets `activeTextBoxes`, `CurrentMenu` and the hover flags.

**What this means for C.** SDA fires on draw, every frame, and dedups by string. The same works in C as a per-frame poll of each menu's cursor index and contents, with dedup on the final string: no hover detection is needed. Port it as:

- a **dispatch table keyed by menu type** of narrator functions;
- a **generic fallback** that speaks the cursor index and whatever label is available;
- one **cleanup function per menu type**, called when the active menu changes.

### 4.2 How hover changes are detected

There is no explicit "hover changed" event. Every frame each patch:

1. reads the mouse position (in gamepad/snappy mode the game moves the mouse to the snapped component);
2. finds the component whose bounds contain it;
3. builds the full string;
4. calls `SayWithMenuChecker`. Unchanged strings produce silence.

When content can change while the cursor stays put (a value changes, a page turns), the string changes too and so it is spoken. Several patches keep extra "previous" fields to speak only the part that changed. For example `NumberSelectionMenuPatch.cs:52-71` keeps `previousValueNPriceText` and `previousHoveredButton` and concatenates only what changed:

```csharp
if (firstTimeInMenu) { ___numberSelectedBox.Selected = false; firstTimeInMenu = false; toSpeak = ___message; }
if (valueNPriceText != previousValueNPriceText) { previousValueNPriceText = valueNPriceText; toSpeak = $"{toSpeak} {valueNPriceText}"; }
if (hoveredButton != previousHoveredButton) { previousHoveredButton = hoveredButton; toSpeak = $"{toSpeak} {hoveredButton}"; }
MainClass.ScreenReader.SayWithMenuChecker(toSpeak, true);
```

That is SDA's **"say only the delta" pattern**: menu message the first time, then value changes, then button changes.

### 4.3 String format catalog (verbatim from `i18n/*.ftl`)

The general order is `name[, state][, details…][, description]`, joined with ", ". Empty parts are dropped (`string.Join(", ", parts.Where(!IsNullOrEmpty))`).

**Generic controls** (`menu.en.ftl`):

```
common-ui-ok_button = OK button            common-ui-cancel_button = Cancel button
common-ui-scroll_up_button = Scroll up button   common-ui-next_page_button = Next page button
common-ui-close_menu_button = Close menu button common-ui-back_button = Back button
options_element-button_info = {$label} button
options_element-text_box_info = {$label} text box{$value -> [null] {EMPTYSTRING()} *[other] : {$value} }
options_element-checkbox_info = {$is_checked -> [0] Disabled *[1] Enabled } {$label} checkbox
options_element-dropdown_info = {$label} dropdown, option {$selected_option} selected
options_element-slider_info = {$is_percentage -> [0] {$slider_value} {$label} slider *[1] {$slider_value}% {$label} slider }
options_element-plus_minus_button_info = {$selected_option} selected of {$label}
options_element-input_listener_info = {$label} is bound to {$buttons_list}. Left click to change.
menu-game_menu-tab_names = {$tab_name} Tab {$is_active -> [0] {EMPTYSTRING()} *[1] Active }
menu-collections_page-tabs = {$tab_name} tab {$is_selected -> [0] .. *[1] selected }
```

Notice that the checkbox puts the **state before the label** ("Enabled Music checkbox"), while a dropdown says "label dropdown, option X selected".

**Inventory slot** (`InventoryUtils.GetItemDetails`, 118-208):

- Name. It gets the count prefix via `common-util-pluralize_name = {$item_count} {PLURALIZE($item_count, $name)}`, unless the item is not stackable.
- Then a highlight prefix or suffix, then `item-suffix-not_usable_here = {$content}, not usable here` when the menu greys the item out. That case also plays the **`invalid-selection`** sound, but only when the slot index changed.
- Then `, donatable`.
- Then the details, in this order: **category, quality, equipped bait, tackle, enchantments, requirements, price**. When verbose (`giveExtraDetails`), these follow: **description, health/stamina recovery, buffs**.
- Empty slot: `inventory_util-empty_slot = Empty Slot`. Locked slot: `inventory_util-locked_slot = Locked Slot`.
- The slot index is **not** spoken.
- Quality: `item-quality_type = {..} Quality` (Silver, Gold, Iridium). Price: `item-sell_price_info = Sell Price: {$price}g`.

**Equipment slot:** `common-ui-equipment_slots = {Hat|Left ring|…} slot{$is_empty -> [0] : {$item_name}, {$item_description} *[1] }`. An empty slot reads "Boots slot".

**Shop item** (`ShopMenuPatch.cs:130-133`): `string.Join(", ", name, requirements, price, description, healthAndStamina, buffs, ingredients)` with `menu-shop-buy_price_info = Buy price: {$price}g`.

**Hovering the drop-item zone** speaks "Drop item button" and plays the `drop_item` sound, but only if speech actually happened.

**Choose-from-list** (a jukebox, for example): `Select {$option} button`, `Previous option: {$option} button`, `Next option: {$option} button`.

**Confirmation dialog:** with no button hovered, it says the message. With a button hovered: `menu-confirmation_dialogue-ok_button = {$dialogue_message}\n Ok button`, so the message is spoken together with the button.

**Number selection:** `{$value} {$price -> [0] .. *[other] Price: {$price}}`, plus "Decrease value button" or "Increase value button".

**Item list:** `menu-item_list-ok_button = {$title}\n{$item_list}\nPage {$current_page} of {$total_pages}\nOk button`.

**Letter:** `menu-letter_viewer-letter_message = {$message_content}{, Got {$received_money}g}{, {learned recipe}}{, Left click to accept quest}`, wrapped in `menu-letter_viewer-pagination_text-prefix = Page {$current_page} of {$total_pages}\n{$content}` when the letter has more than one page.

**Load-game slot:** `menu-load_game-farm_details = {$index} {$farm_name} Farm, {$farmer_name}, {$money}g, {$date}, {$hours_played} hours played`. The index here is the 1-based position in the list.

**Quest list:** `menu-quest_log-quest_brief = {$name} {, N days left | completed!}`. Quest detail: `{$name} , Description: {..}, Objectives: {1: .., 2: ..} , N days left …`.

**Object tracker** (`en.ftl:5-47`):

```
feature-object_tracker-read_selected_object = {$object_name} {$only_tile -> [0] is {$direction} {$distance} *[1] } at {$object_x}-{$object_y}, player at {$player_x}-{$player_y}
feature-object_tracker-read_selected_object_in_group = {$object_x}-{$object_y}{$read_position -> [0] *[1] , {$pos_in_group} of {$count} }
feature-object_tracker-group_info = Group, {$count -> [one] 1 item *[other] {$count} items }
feature-object_tracker-end_of_list = End of list.     feature-object_tracker-start_of_list = Start of list.
```

Cycling categories speaks `"{Category}, {FirstObject}"`; cycling groups speaks `"{Object}, Group, N items[, End of list.]"`.

**Position info ("x of y"):** only paged or grouped content uses it (letters, item lists, tracker groups, quest objectives "1: …", dialogue answers "1: …"). There is no generic "3 of 10" for menu items.

### 4.4 Other menu idioms worth copying

- **First time in a menu.** A static `firstTimeIn…` flag, reset in `Cleanup()`, speaks the title, message or instructions once. Examples: `NumberSelectionMenu`, `NamingMenu` (it also deselects the text box so the user does not land in typing mode), `PurchaseAnimals`, `LoadGame` delete confirmation, quest detail.
- **`PrimaryInfoKey` (C)** re-reads the full details of the current context: quest, blueprint, animal, pond. It is implemented by forcing the "first time" path again or calling `TranslateAndSay` without dedup.
- **Snap keys.** `I` jumps to the first slot of the player inventory and `LShift+I` to the first slot of the other inventory (chest or shop). They call `snapMouseCursorToCenter()` and `setCurrentlySnappedComponentTo(id)` (`ShopMenuPatch.cs:26-37`, `ItemGrabMenuPatch.cs:161-172`).
- **Snap to the important button.** The letter viewer snaps to "accept quest" (`LetterViewerMenuPatch.cs:74-76`) and the billboard does the same.
- **Title screen.**
  - "Left click to skip the title screen" is said once.
  - Nothing is narrated while `isTransitioningButtons`.
  - Returning to the title (`ReturnToMainTitleScreenPatch`) forces `snapToDefaultClickableComponent()` and turns gamepad mode and snappy menus back on.
  - At startup SDA forces `Game1.options.setGamepadMode("force_on")` (`ModEntry.cs:75`) so that **every menu has a snapped cursor** that keyboard and pad can drive. This is the most important trick for Stardew. AC menus are already cursor-driven.
- **Menu movement override.** `IClickableMenuPatch.HandleMenuMovementKeyPress` maps the move keys to `applyMovementKey(0..3)` for `LoadGameMenu`.
- **Mouse click simulation** (`MouseUtils.cs`). Not needed for AC: AC menus use the A and B buttons directly.

---

## 5. Dialogue narration pattern (`Patches/OtherMenuPatches/DialogueBoxPatch.cs`)

There is one postfix, on `DialogueBox.draw(SpriteBatch)`, which runs every frame:

```csharp
private static void DrawPatch(DialogueBox __instance) {
    if (__instance.transitioning) return;                        // box opening/closing animation → silent
    if (NarrateCharacterDialogue(__instance)) return;            // NPC speech (characterDialogue != null)
    if (NarrateQuestionDialogue(__instance)) return;             // isQuestion with responses (TV, shop counter …)
    NarrateBasicDialogue(__instance.getCurrentString());         // plain message boxes ("No mail")
}
```

Rules:

1. **Whole page at once.** `getCurrentString()` returns the full current page even while the characters are still being revealed, so speech starts as soon as the box finishes opening. The dedup key is the text itself, so advancing to the next page (new text) speaks it, and a repeated identical page is suppressed.
2. **NPC prefix.** `menu-dialogue_box-npc_dialogue_format = {$is_appearing_first_time -> [0] {EMPTYSTRING()} *[1] {$npc_name} said,} {$dialogue}`. `isDialogueAppearingFirstTime` becomes false only after a question has been spoken. In practice, plain NPC lines always get "Name said, …" and question cursor moves drop it.
3. **Answers.** The format is `"{index+1}: {responseText}"` (`GetCurrentResponseText`). If `selectedResponse < 0`, which happens while the text is still typing, it defaults to `"1: " + responses[0]`.
   - **First time:** `"{dialogueOrQuestion}\n{response}"`.
   - **After that:** only `"{response}"`, with the response text as the dedup key, so moving the cursor speaks just the new answer.
4. **Toggles and manual read.** `AutoReadCharacterDialog`, `AutoReadQuestionDialog` and `AutoReadBasicDialog` gate each type. When a type is off, it is spoken only when `ManualReadDialogKey` (R) is pressed. The manual key always uses plain `Say(text, true)`, which ignores dedup, so it doubles as "read again".
5. **Reset.** `Cleanup()` resets `isDialogueAppearingFirstTime = true` when the dialogue box closes.

Related ambient dialogue:

- **Speech bubbles** (`DrawAboveAlwaysFrontLayerPatch.cs:30-49`). When `textAboveHeadTimer > 2900` (the bubble is fresh; the timer starts at 3000), SDA calls `SayWithChecker($"{displayName} says {textAboveHead}", true)`. This is gated by `AutoReadCharacterBubbles`.
- **HUD messages** (`GameStateNarrator.cs:120-149`). SDA reads the newest entry in `Game1.hudMessages`. It normalises the text by removing digits (`Regex.Replace(toSpeak, "[0-9]+", "")`) and speaks when **(timeout expired OR text not similar) AND it is a new object**. The timeout is `HudDuplicateMessageTimeout = 5000` ms. Every spoken message is pushed to `HudMessagesBuffer`.

How this maps to AC: the AC message window (the talk box: speaker name, page text, choice list) corresponds to `DialogueBox`. Implementation:

- Poll the message-window state each frame.
- When it reaches the "fully open" state, decode the **whole page buffer**, not the characters revealed so far, and speak `"{speaker} said, {page}"` on the menu channel with the page text as the key.
- For a choice window, speak `"{question}\n{n}: {choice}"` once, then `"{n}: {choice}"` on each cursor move.
- Re-read key: `Say(page, interrupt=1)` without dedup.
- Optionally use "queue" mode for pages after the first, so that fast A-pressing does not cut them off. SDA does not do this; it always interrupts.

---

## 6. Text entry pattern

- **`TextBoxPatch.cs`** is a prefix on `TextBox.Draw`.
  - Each text box is identified by `"{X}:{Y}:{Height}:{Width}"`.
  - While `Selected`, its id is added to the global string `activeTextBoxes`; `IsAnyTextBoxActive` means that string is non-empty.
  - Whenever `Text != textBoxQuery`, SDA calls `Say(Text, true)`, i.e. **the whole field contents, interrupting**, after each keystroke.
  - Pressing Esc deselects the box and removes its id.
- **Gating.** `FeatureManager.OnButtonPressedEvent` skips mouse simulation while `IsAnyTextBoxActive`. `NamingMenuPatch` returns early (does not narrate buttons) while typing. `ModEntry.OnMenuChanged` and `Game1.closeTextEntry` clear `activeTextBoxes`.
- **`NamingMenuPatch.cs`.**
  - On first draw it sets `textBox.Selected = false`, so the user arrives "on" the field, not in it.
  - When the name changes while not typing (for example after "Random"), it speaks the name.
  - Hovering the field speaks `"{title} text box: {value}"`.
  - Buttons: "Done button", "Random button".
- **`TextEntryMenuPatch.cs` (on-screen keyboard).**
  - A constructor postfix labels the special keys: Backspace, Space, Submit button, Upper case toggle button, Symbols toggle button.
  - A `ShowKeyboard(index)` prefix sets each key's `ScreenReaderText` to its character for the current letter map (lower, upper or symbols).
  - The draw prefix forwards to `TextBoxPatch.DrawPatch(target)`, so the field is read out as it changes.
  - The `Close` prefix clears `activeTextBoxes`.
- **`ChatBoxPatch.cs`.**
  - The newest message is spoken automatically (queued, chat channel).
  - PageUp/PageDown move through history, clamped, not wrapping. The index is reset to newest whenever no browse key is pressed.
  - There is a 200 ms debounce (`isChatRunning`).
  - Alt+digit reads the nth newest message.
  - SDA's own commands typed into chat run through `CommandManager` (a `runCommand` prefix).

How this maps to AC:

- The port has `pc_typing.c`. Tab toggles typing mode inside the editor overlay (`m_editor_ovl.c`), and `SDL_TEXTINPUT` is mapped to game character codes and pushed to `g_pc_typing_queue`. The flags are `g_pc_typing_mode` and `g_pc_editor_active`.
- Copy SDA's pattern:
  - while the editor is active, poll the edit buffer and cursor index;
  - when the text changes, speak it. Speaking just the typed character (and "deleted X" on backspace) is better than SDA's re-read of the whole field;
  - give hotkeys for "read whole text", "read the character at the cursor" and "read the current line";
  - on editor entry speak "Typing mode on, press Tab to type with the keyboard" one time;
  - while typing mode is on, **disable all access hotkeys that use printable keys**, which is SDA's `IsAnyTextBoxActive` gating.
- For the pad-driven AC character grid (no typing mode), narrate the character under the grid cursor plus the current text, just like SDA's on-screen keyboard labels.

---

## 7. Warnings and game-state narration

**`Features/Warnings.cs`** runs only when `Context.IsPlayerFree && Config.Warning`.

```csharp
// health & stamina: thresholds 50/25/10 % crossed DOWNWARD since last tick (prev starts at 100)
if ((stamina <= 50 && _prevStamina > 50) || (stamina <= 25 && _prevStamina > 25) || (stamina <= 10 && _prevStamina > 10))
{ Say(Translate("feature-warnings-stamina", new { value = stamina }), true); ReadTile.Instance.PauseUntil(); }
// time: hours = timeOfDay/100 (Stardew clock runs 600..2600)
if (hours < 1 && _prevHour > 2 || hours >= 1 && _prevHour < 1)   // NOTE: this compares hours<1 i.e. 0:xx; Stardew uses 24..26 for past-midnight so this is effectively a legacy check
{ Say(Translate("feature-warnings-time", new { value = timeOfDay }), true); ReadTile.Instance.PauseUntil(); }
```

Strings: `feature-warnings-health = Warning! Health is at {$value} percent!`, `feature-warnings-stamina = Warning! Stamina is at {$value} percent!`, `feature-warnings-time = Warning! Time is {$value}`.

Pattern to port:

- keep the **previous value**;
- warn **once per downward crossing** of each threshold;
- **pause the ambient auto-readers for 2.5 s** after a warning so the next facing-tile announcement does not cut it off.

**Full inventory.** `docs/features.md` claims "Warnings are also included for full inventory". The code only narrates the game's own HUD message, through `GameStateNarrator`'s dedup (digits stripped, 5 s window). No inventory-count check exists. For AC the pockets hold 15 slots. Add an explicit check: "Pockets full" when the free-slot count drops to 0, and maybe a "1 slot left" warning when it drops to 1. Also speak it immediately when a pickup fails, if a hook is available.

**Mail** (`ModEntry.OnOneSecondUpdateTicked`, 140-150). Once per day, when on the Farm and `player.mailbox.Count > 0`, SDA plays `youve_got_mail.wav` (`Config.YouveGotMailSound = true`), or otherwise calls `TranslateAndSayWithChecker("feature-speak_youve_got_mail", false)` ("You've got mail!").

**`GameStateNarrator`** runs while the player is free. It speaks:

- `"{item} Selected"` when the toolbar item changes, by reference compare (`feature-speak_selected_slot_item_name`);
- `"{location} Entered"` when the location changes (`feature-speak_location_name`);
- HUD messages, as described in section 5.

**On-demand hotkeys** (`PlayerTriggered.cs`, only outside menus apart from repeat):

| Key | String |
|---|---|
| K (position) | `feature-speak_position = {$verbose_coordinates -> [0] {$x_pos}, {$y_pos} *[1] X: {$x_pos}, Y: {$y_pos} }` |
| LAlt+K | location name |
| H | `Health is {$health} % and Stamina is {$stamina} %` (or the normal format); inside the inventory page it also lists buffs |
| R (money) | `You have {$money}g`; inside the inventory page or at festivals the extended version: farm name, funds, total earnings, date, festival scores |
| Q | `Time is {$time_of_day} and it is {$day} {$date} of {$season}`; `CurrentPlayer.TimeOfDay` gives "h:mm AM/PM" or 24 h per `Use24HourFormat` |

---

## 8. Other SDA features (ideas for AC)

| SDA feature | How it works | AC equivalent |
|---|---|---|
| **ReadTile** (`Features/ReadTile.cs`) | Every 100 ms reads the facing tile name through the priority chain in `TileInfo.GetTranslationKeyWithCategoryAtTile` (`Utils/TileInfo.cs:174-464`): other farmer or character (with monster and pet specifics) > farm animal > door/warp > user static tile > SDA static tile > dynamic tile > object > water (only if colliding) > resource clump > large terrain feature > terrain feature > bundle > dropped item. Speaks with `SayWithTileQuery`. Plays a `colliding` sound when the facing tile is blocked and changed. Manual J: "{name}, Category: {cat}"; Alt+J reads the standing tile. | "Facing" reader: villager > item on ground > tree, rock or stump > building door/sign/mailbox > fence/cliff/water/beach edge > flower, weed or hole. Speak on change and play a bump cue when blocked. |
| **TileViewer** | A virtual cursor offset from the facing tile; arrows move it one tile, Shift+arrows by 8 px. Speaks `"{name or blocked or empty}, x, y"` (and the player's name if the cursor is on the player's tile). Ctrl+Enter auto-walks there with the game's `PathFindController`; "Reached destination" on arrival; any movement, tool or Esc cancels. Relative-lock toggle (L). The cursor resets when the player moves or turns, unless locked. | "Look cursor" over the acre grid. Auto-walk must be built by injecting stick input (section 11.7), since AC has no player pathfinding. |
| **ObjectTracker** (+ favourites) | Builds `SortedList<category, Dictionary<name, List<SpecialObject>>>` for the whole map, sorted by proximity within each group (or alphabetically, toggled with ~). Ctrl+PgUp/PgDn: category; PgUp/PgDn: group; Shift+PgUp/PgDn: instance. Home speaks "X is north-east 5 at 12-40, player at 10-44"; End speaks coordinates only. Ctrl+Home walks to the nearest adjacent walkable tile (4-neighbour, then diagonal). Edges are announced with "End of list." / "Start of list." Favourites: Alt+digit tap, double-tap and triple-tap (500 ms window) to read, set or travel, and clear; per save and per location; stacks with Alt+-/=. | Categories: Villagers, Items on ground, Trees (fruit/cedar/palm), Rocks, Buried spots, Flowers, Weeds, Bugs, Fish shadows, Buildings and doors, Signs and bulletin boards, Other players' houses, Furniture (indoors). Same keys (remapped) and same output strings. |
| **Directions** | `MovementHelpers.GetDirectionTranslationKey`: 8-way using the tan(π/8) ratio test; `dy` is inverted (screen y grows downward); "Current tile" when equal. Distance is Euclidean, rounded. | Same math on the AC world X/Z grid (north = -Z on screen). |
| **GridMovement** | Each key press moves exactly one tile: the first press only turns ("dwop" sound), then the player is teleported one tile when the path is valid, and a terrain footstep plays. Hold to repeat at `(2000 - 960*speed%) / movementSpeed` ms. Doors are activated with pressActionButton. Ctrl held disables it. | Optional "step mode": pulse the stick until the player crosses the next unit boundary, then stop and play a step cue. |
| **Radar** | Every 3 s, BFS within 5 tiles; for each non-excluded object, play an `npc_*` or `obj_*` cue chosen by direction (top, right, left, bottom), stereo or mono, positioned with `localSound`. Exclusion and focus lists are editable by command. Marked experimental. | `pc_access_beacon(dx, dz, freq, wave)` already exists. Use category-specific timbres. |
| **Fishing minigame** | Continuous sine with pitch = distance from bobber to bar (1200 Hz ± 4 Hz per px); stops while in the bar. `bobber_progress` blips at each 20 % step (normal pitch going up, -100 going down). Wall-collision `axchop`. Config can cap difficulty and fix the motion type. | AC fishing has no bar, but the **nibble vs real bite** distinction is critical. `PC_ACCESS_CUE_NIBBLE` and `PC_ACCESS_CUE_BITE` already exist in `pc_access.h`. |
| **Footstep suppression** | `SoundsHelperPatch`: stop footstep sounds when the player is "walking" into a wall (`IsCollidingAtTile(facing)`), so the absence of steps signals being blocked. | The AC port can mute steps or play a bump cue when the player's velocity is 0 while the stick is held. |
| **Custom sounds** | `CustomSoundEffects.cs` loads WAVs as XACT cues. "Sound" category cues get `instanceLimit=1, ReplaceOldest`. | The port synthesises all cues (`pc_access_audio.c`), so no assets are needed. |
| **Static tile data** | `assets/TileData/tiles.json`: `{ "LocationName": [ { "NameOrTranslationKey": "static_tile-common-stool[1]", "X": [2], "Y": [13], "Category": "furniture", "WithMods": [...], "Conditions": ..., "IsEvent": ... } ] }`. Users add `tiles_user.json` from the in-game Tile Info menu. | A data file of named landmarks per acre or room (for example "Nook's counter", "Museum front desk", "Wishing well") that works without game code changes. |

---

## 9. Config and keybinding design

### 9.1 Storage and live edits

- **Storage.** `config.json` in the mod folder is a SMAPI-serialised `ModConfig` POCO (`ModConfig.cs`, 550 lines). Defaults are property initialisers, and the file is created on first run.
- **Live edits.**
  - Toggle hotkeys and commands flip the field and call `ModHelper.WriteConfig(Config)` **immediately** (`PlayerTriggered.cs:57-64`, `OtherCommands.*`).
  - `refmc` re-reads the file.
  - Generic Mod Config Menu (`ModConfigMenu.cs`) gives an in-game settings UI.
- **Keybinding syntax: SMAPI `KeybindList.Parse`.**
  - `+` joins keys that must be held together; `,` separates alternatives. Example: `"LeftAlt + D1, RightAlt + D1"`.
  - Pad buttons are allowed (`LeftStick`, `LeftShoulder`).
  - `JustPressed()` means every key in some alternative is down and at least one went down this tick.
  - `IsDown()` means every key of some alternative is held.
  - SMAPI does **not** enforce exact modifiers, so plain `J` also matches while Alt is held. SDA avoids clashes by checking order: Alt+J before J.

### 9.2 Full option list (grouped)

**Mouse simulation:** `LeftClickMainKey="LeftControl + Enter"`, `RightClickMainKey="LeftShift + Enter"`, `LeftClickAlternateKey="OemOpenBrackets"`, `RightClickAlternateKey="OemCloseBrackets"`.

**Chat:** `ChatMenuNextKey="PageUp"`, `ChatMenuPreviousKey="PageDown"`.

**Read tile:** `ReadTile=true`, `ReadTileKey="J"`, `ReadStandingTileKey="LeftAlt + J"`, `ReadFlooring=false`, `ReadFlooringKey=""`, `DisableDescriptiveFlooring=false`, `WateredToggle=true`, `ReadTileDebug=false`, `ReadHoedDirtInMineShafts=false`.

**Tile viewer:**

- `TileCursor{Up,Right,Down,Left}Key="Up|Right|Down|Left"`
- `TileCursorPrecise*Key="LeftShift + <arrow>"`
- `ToggleRelativeCursorLockKey="L"`, `AutoWalkToTileKey="LeftControl + Enter"`, `OpenTileInfoMenuKey="LeftShift + Enter"`
- `LimitTileCursorToScreen=false`, `TileCursorPreciseMovementDistance=8`

**Radar:** `Radar=false`, `RadarStereoSound=true`.

**Menu keys:**

- `PrimaryInfoKey="C"`
- character creation: `CharacterCreationMenuDesignToggleKey`, `CharacterCreationMenuInputModifierKey`, `CharacterCreationMenuDesignDefaultEnabled=true`
- bundle menu: `BundleMenu*Key` (I, C, P, V, Back)
- `SnapToFirstInventorySlotKey="I"`, `SnapToFirstSecondaryInventorySlotKey="LeftShift + I"`, `CraftingMenuCycleThroughRecipesKey="C"`

**Grid movement:** `GridMovementActive=true`, `ToggleGridMovementKey="I"`, `GridMovementOverrideKey="LeftControl"`, `GridMovementSpeedPercent=100` (clamped 0-120), `GridMovementTilesPerStep=1`, `GridMovementDelayAfterFirstStep=300`.

**Object tracker:**

- `OTCycleUp/DownCategory="LeftControl + PageUp/PageDown"`
- `OTFavorite1..10="LeftAlt + D1.., RightAlt + D1.."`, `OTFavoriteDecrease/IncreaseStack="LeftAlt + OemMinus/OemPlus …"`, `OTFavoriteSaveCoordinatesToggle="LeftAlt + OemTilde …"`, `OTFavoriteSaveDefault="LeftAlt + Back …"`
- `OTCycleUp/DownObjectGroup="PageUp/PageDown"`, `OTCycleUp/DownInGroup="LeftShift + PageUp/PageDown"`
- `OTMoveToSelectedObject="LeftControl + Home"`, `OTReadSelectedObject="Home"`, `OTReadSelectedObjectTileLocation="End"`, `OTCancelAutoWalking="Escape"`, `OTSwitchSortingMode="OemTilde"`
- `OTAutoRefreshing=true`, `OTSortByProximity=true`, `OTWrapLists=false`, `OTRememberPosition=true`

**Others:**

- query keys: `HealthNStaminaKey="H"`, `HealthNStaminaInPercentage=true`, `PositionKey="K"`, `LocationKey="LeftAlt + K"`, `MoneyKey="R"`, `TimeNSeasonKey="Q"`, `RepeatLastTextKey="LeftAlt + Space, RightAlt + Space"`
- narration switches: `VerboseCoordinates=true`, `SnapMouse=true`, `Warning=true`, `TTS=true`
- auto-read switches: `AutoReadCharacterBubbles=true`, `AutoReadCharacterDialog=true`, `AutoReadQuestionDialog=true`, `AutoReadBasicDialog=true`, `ManualReadDialogKey="R"`
- verbosity switches: `TrackDroppedItems=true`, `DisableInventoryVerbosity=false`, `DisableBushVerbosity=false`, `DisableDescriptiveDebris=false`, `DisableColorfulSlime=false`, `ExtraColors=false`, `DisableInventoryFluentPluralization=false`
- misc: `YouveGotMailSound=true`, `EnableCheats=false`, `MacSpeechRate=220`

**Misc:** `MaximumFishingDifficulty=999`, `FixFishingMotionType=999`, `Use24HourFormat=false`, `EggHuntTimerMultiplier=1` (clamped 1-3), `HudDuplicateMessageTimeout=5000`.

### 9.3 Verbosity philosophy

There is no global verbosity level. Instead:

- **feature toggles**: TTS, ReadTile, Warning, Radar, GridMovementActive, the AutoRead* switches;
- **detail toggles**: Disable*Verbosity, VerboseCoordinates, HealthNStaminaInPercentage, Use24HourFormat, WateredToggle;
- **on-demand detail keys**: PrimaryInfoKey C, Home vs End in the tracker, J vs auto-read.

The user's NVDA settings matter too. `docs/features.md` tells users to turn off "Speech interrupt for typed characters", or use sleep mode or an app profile, because otherwise every key press silences the game's speech.

### 9.4 Commands

Commands are registered by reflection over static methods (`CommandManager.RegisterAll`). Method `X_alias` is exposed as `alias`. They are available both on the SMAPI console and through the in-game chat box.

Feedback goes to `chatBox.addInfoMessage` (and so is narrated as chat) or to the log.

List: `readtile`, `flooring`, `watered`, `mark`, `marklist`, `buildlist`, `buildsel`, `refsr`, `refmc`, `refut`, `hnspercent`, `snapmouse`, `warning`, `tts`, `rlt`, and the radar commands (`radar`, `rdebug`, `rstereo`, `rfocus`, `rdelay`, `rrange`, `readd/reremove/relist/reclear/recount`, `rfadd/rfremove/rflist/rfclear/rfcount`).

Toggle feedback has the form `commands-other-tts_toggle = … {$is_enabled -> [0] off. *[1] on.}`.

---

## 10. i18n approach

- **Library.** Project Fluent, through the dependency mod `Shockah.ProjectFluent` (manifest `Dependencies`). `Translator.Initialize` (`Translation/Translator.cs:48-80`) loads one `IFluent<string>` per category:

```csharp
public enum TranslationCategory { Default, Menu, MiniGames, CharacterCreationMenu, StaticTiles, CustomCommands, DynamicTiles }
DefaultEntries = fluentApi.GetLocalizations(locale, manifest);               // i18n/en.ftl
MenuEntries    = fluentApi.GetLocalizations(locale, manifest, "menu");       // i18n/menu.en.ftl  (… etc.)
```

- **`Translate(key, tokens, category, disableWarning)`** (82-171):
  1. If the key matches `^(.*?)\[(.*?)\]$`, the bracket part is an "extra" appended after a space. This gives numbered duplicates: `static_tile-common-stool[3]` becomes "Stool 3".
  2. If the key exists, it formats with an anonymous object or a dictionary of named tokens.
  3. Otherwise it **returns the key unchanged** and logs a debug message unless `disableWarning`.
- **`IsAvailable(key, category)`** lets a lookup fall back softly; `CATEGORY.ToString()` uses it to fall back to the raw keyword.
- **Selectors** encode all conditional phrasing:
  - booleans are passed as `0/1` ints (`is_enabled = x ? 1 : 0`);
  - `null` sentinel strings are passed for "absent" (`value = string.IsNullOrEmpty(t) ? "null" : t`);
  - selector variants: `[0]`, `*[1]`, `[null]`, `*[other]`, `[one]`.
- **Custom functions** (`CustomFluentFunctions.cs`):
  - `EMPTYSTRING()` produces nothing (Fluent cannot have an empty variant otherwise);
  - `SIGNOFNUMBER(n)` returns "positive", "negative", "zero" or "unknown";
  - `PLURALIZE(count, word)` dispatches to a per-locale `ILanguageHelper`. `EnglishHelper` handles multi-word strings by pluralising the last word, irregular and invariant words from locale JSON, "modified irregulars" ("pairs of …"), and the rules s/x/z/ch/sh → es, consonant+y → ies, f/fe → ves, consonant+o → es (with exceptions), else s.
- **Game-provided strings** (item names, NPC display names, `Game1.content.LoadString(...)`) are used as-is in the game's language. SDA only translates its own glue text.
- **Locale changes** trigger re-initialisation (`ModEntry.OnLocaleChanged`).

**Recommendation for C.** Full Fluent is overkill. Use one string table keyed by symbolic IDs with **printf-style or named placeholders**, and do the selection **in C code** (choose key A or key B, or call a plural helper). Details in section 11.10.

---

## 11. Proposed C architecture for the ACGC port

### 11.1 Constraints and facts on the port side

- **Toolchain.** 32-bit MinGW GCC, C11, SDL2. All game logic runs on the game thread inside `graph_main()`, and the PC layer pumps SDL events in `VIWaitForRetrace()` (`pc_main.c` event switch around lines 170-215).
- **Speech.** `pc_access_speech.c` (Prism, x86) and `pc_access_audio.c` (synthesised cues on their own SDL device, `MAX_VOICES 24`, 44.1 kHz float) already exist. `pc/CMakeLists.txt:381` already globs `src/pc_access*.c`.
- **Keyboard state.** `PADRead()` (`pc_pad.c:54+`) reads the raw `SDL_GetKeyboardState`, so **any key held for an access hotkey is also seen by the game** if it is bound.
  - Defaults (`pc_keybindings.c`): A=Space, B=LShift, X=X, Y=Y, Start=Return, Z=Z, L=Q, R=E, stick=WASD, C-stick=arrows, D-pad=IJKL.
  - The SDL key loop also handles F3 (speedhack), Esc (pause menu) and Tab (typing toggle in the editor, through `pc_typing_handle_event`).
  - While `g_pc_typing_mode && g_pc_editor_active`, keyboard-to-pad mapping is already suppressed.
- **Settings.** `settings.ini` uses a flat key parser (`pc_settings.c:apply_setting`; sections are ignored). Keybindings live in `keybindings.ini`.
- **Text encoding.** Game strings use AC character codes. `pc_typing.c:pc_utf8_to_game_code` holds the UTF-8 to game mapping, including accented `CHAR_*` from `m_font.h`. The access layer needs the **inverse**, plus stripping of message control codes (handled in the message-system research).
- **PC-layer menus** (pause menu, settings menu, keybinding capture) belong to us and can call `pca_say` directly.

### 11.2 Module layout

```
pc/include/pc_access.h            (exists; extend with the API below)
pc/src/pc_access_speech.c         (exists; add channels/checkers, TTS toggle, braille, pause)
pc/src/pc_access_audio.c          (exists; cues/beacons)
pc/src/pc_access_core.c           NEW: init/shutdown, feature table, per-frame update, state snapshots, menu-change detection
pc/src/pc_access_input.c          NEW: keybind parser, edge detection, exact modifiers, multi-tap, key-layer suppression
pc/src/pc_access_config.c         NEW: access.ini load/save (+ write-back on toggle)
pc/src/pc_access_strings.c        NEW: string table (en) + optional override file, formatter, plural helper
pc/src/pc_access_text.c           NEW: game-encoding → UTF-8, control-code strip, number/time formatting
pc/src/pc_access_menu.c           NEW: submenu dispatcher (one narrator per menu type) + generic fallback
pc/src/pc_access_dialog.c         NEW: message window / choice window / letters
pc/src/pc_access_editor.c         NEW: text editor narration (typing mode + grid)
pc/src/pc_access_world.c          NEW: facing-tile reader, location/acre change, held-item change, mail
pc/src/pc_access_warn.c           NEW: warnings (pockets full, late hour, shop closing, wasp, etc.)
pc/src/pc_access_tracker.c        NEW: object tracker (categories/groups/instances, favorites)
pc/src/pc_access_nav.c            NEW: auto-walk/step mode via pad override, look cursor
pc/src/pc_access_pcmenus.c        (or inline calls in pc_pause_menu.c / pc_settings_menu.c)
```

### 11.3 Core header additions (sketch)

```c
/* ---- channels / checkers (port of ScreenReaderImpl) ---- */
typedef enum {
    PCA_CH_GENERAL = 0,   /* SayWithChecker */
    PCA_CH_MENU,          /* SayWithMenuChecker (+prefix/suffix) */
    PCA_CH_DIALOG,        /* message window pages/choices (separate from menu so a menu over a dialog doesn't clobber) */
    PCA_CH_TILE,          /* SayWithTileQuery */
    PCA_CH_CHAT,          /* ambient notifications */
    PCA_CH_COUNT
} PCAChannel;

enum { PCA_F_INTERRUPT = 1, PCA_F_NO_HISTORY = 2, PCA_F_FORCE = 4 /* bypass checker */ };

int  pca_say(const char* utf8, int flags);                                   /* Say() */
int  pca_sayf(int flags, const char* fmt, ...) __attribute__((format(printf,2,3)));
int  pca_say_checked(PCAChannel ch, const char* utf8, const char* query, int flags); /* query NULL → text */
int  pca_say_tile(const char* utf8, int tx, int tz, int flags);              /* query = text+coords */
void pca_channel_reset(PCAChannel ch);                                       /* force next say */
void pca_menu_set_prefix(const char* s);          /* persistent; part of dedup key */
void pca_menu_set_suffix(const char* s);
void pca_menu_set_oneshot_prefix(const char* s);  /* MenuPrefixNoQueryText; cleared after next menu say */
void pca_menu_set_oneshot_suffix(const char* s);
void pca_menu_cleanup(void);                      /* ScreenReader.Cleanup() + per-menu cleanups */

/* ---- history ---- */
void pca_repeat_press(void);       /* multi-tap: newest, then older while presses are <500 ms apart */
void pca_repeat_nth(int n);        /* rlt n */

/* ---- ambient pause (ReadTile.PauseUntil) ---- */
void pca_autoread_pause_ms(Uint32 ms);   /* default 2500 after warnings */
int  pca_autoread_paused(void);

/* ---- lifecycle ---- */
void pc_access_init(void);         /* after pc_platform_init */
void pc_access_shutdown(void);
void pc_access_update(void);       /* once per frame, game thread, after scene->exec */
int  pc_access_handle_sdl_event(const SDL_Event* e);   /* returns 1 = consumed */
void pc_access_filter_pad(PADStatus* st);              /* called at end of PADRead() */
int  pc_access_keyboard_layer_active(void);            /* PADRead: skip keyboard mapping when 1 */
```

Implementation of `pca_say_checked`, ported directly:

```c
typedef struct { char query[PC_ACCESS_SPEECH_MAX]; char prefix[256]; char suffix[256]; } PCAChanState;
static PCAChanState s_ch[PCA_CH_COUNT];
static char s_menu_prefix[256], s_menu_suffix[256], s_once_prefix[256], s_once_suffix[256];

int pca_say_checked(PCAChannel ch, const char* text, const char* query, int flags) {
    char buf[PC_ACCESS_SPEECH_MAX];
    if (!query) query = text;
    if (!query || !*query) return 0;
    if (!(flags & PCA_F_FORCE) && strcmp(s_ch[ch].query, query) == 0 &&
        (ch != PCA_CH_MENU || (strcmp(s_ch[ch].prefix, s_menu_prefix) == 0 && strcmp(s_ch[ch].suffix, s_menu_suffix) == 0)))
        return 0;
    snprintf(s_ch[ch].query, sizeof s_ch[ch].query, "%s", query);
    if (ch == PCA_CH_MENU) {
        snprintf(s_ch[ch].prefix, sizeof s_ch[ch].prefix, "%s", s_menu_prefix);
        snprintf(s_ch[ch].suffix, sizeof s_ch[ch].suffix, "%s", s_menu_suffix);
        snprintf(buf, sizeof buf, "%s%s%s%s%s", s_once_prefix, s_menu_prefix, text, s_menu_suffix, s_once_suffix);
        s_once_prefix[0] = s_once_suffix[0] = '\0';
        text = buf;
    }
    return pca_say(text, flags);
}
```

`pca_say`:

- returns early when TTS is off in config, or on blank text;
- normalises line breaks;
- pushes history unless `PCA_F_NO_HISTORY`;
- calls the existing `output_raw`.

Keep the existing 400 ms identical-text guard only for unchecked `pca_say` calls coming from ambient polling. Bypass it for `PCA_F_FORCE` (manual reads, repeat).

### 11.4 Feature table (port of FeatureManager)

```c
typedef struct PCAFeature {
    const char* name;
    int  (*enabled)(void);                       /* config toggle */
    void (*init)(void);
    void (*update)(const PCAFrame* f);           /* every frame */
    int  (*on_hotkey)(int action, const PCAFrame* f); /* return 1 = handled (stop chain) */
    void (*on_location_change)(const PCAFrame* f);   /* OnPlayerWarped */
    void (*on_menu_change)(int old_menu, int new_menu);
} PCAFeature;

static const PCAFeature* s_features[] = {
    &g_pca_feat_global,    /* repeat, silence, help, toggles  (PlayerTriggered) */
    &g_pca_feat_menu,      /* submenu narration                (IClickableMenuPatch + per-menu patches) */
    &g_pca_feat_dialog,    /* message/choice windows           (DialogueBoxPatch) */
    &g_pca_feat_editor,    /* text editor                      (TextBoxPatch / TextEntryMenu) */
    &g_pca_feat_world,     /* facing tile, location, held item (ReadTile + GameStateNarrator) */
    &g_pca_feat_nav,       /* look cursor, auto-walk, step mode(TileViewer + GridMovement) */
    &g_pca_feat_tracker,   /* object tracker                   (ObjectTracker) */
    &g_pca_feat_warn,      /* warnings                         (Warnings) */
    &g_pca_feat_beacon,    /* radar-style cues                 (Radar) */
};
```

`PCAFrame` is a **snapshot struct filled once per frame** from game globals: scene id, play/menu state, player position, facing direction, acre, held item, active submenu type, cursor index, message-window state, time, and so on. Features compare it with the previous snapshot. This is the polling strategy the task asked for.

Rules carried over from SDA:

- every feature checks `player_free` (no menu, no message window, no event) before ambient narration, as SDA does with `Context.IsPlayerFree`;
- when the active menu changes, call `on_menu_change`, which runs `pca_menu_cleanup()` and resets each narrator's "first time" flags;
- when the location (room or acre) changes, call `on_location_change`: refresh the tracker, speak "X entered", reset the tile channel.

### 11.5 Throttles and timers (no threads)

```c
typedef struct { Uint32 next; } PCATimer;
static inline int pca_every(PCATimer* t, Uint32 ms) { Uint32 n = SDL_GetTicks(); if ((Sint32)(n - t->next) < 0) return 0; t->next = n + ms; return 1; }
```

| Use | Interval |
|---|---|
| facing-tile reader | 100 ms |
| warnings | every frame (cheap) |
| beacon | 3000 ms (configurable) |
| tracker change detection | round-robin, one detector per 5 frames |
| HUD-like notification check | 300 ms |
| multi-tap repeat window | 500 ms |
| favourite double/triple tap | 500 ms |
| look-cursor key auto-repeat | 200 ms |

### 11.6 Input and hotkeys

**Edge detection.** Keep `static Uint8 prev[SDL_NUM_SCANCODES]`, update it at the end of `pc_access_update()`, and compute `just_pressed = cur && !prev`. Alternatively use `SDL_KEYDOWN` events with `!repeat` through `pc_access_handle_sdl_event()`. Events are better for exact modifiers and are already routed in `pc_main.c`.

**Keybind string format** (mirrors SMAPI): `"LCtrl+PageUp, RCtrl+PageUp"`. Parse each name with `SDL_GetScancodeFromName`, plus aliases LCtrl, RCtrl, LAlt, RAlt, LShift, RShift. Store the result as:

```c
typedef struct { SDL_Scancode key; Uint16 mods; } PCAChord;  /* mods = exact KMOD_* set required (normalised L/R) */
typedef struct { PCAChord alt[4]; int count; } PCAKeybind;
```

**Exact-modifier matching.** "H" must not fire on Ctrl+H. This fixes SMAPI's ordering hack.

**Multi-tap.** `pca_tap_count(action)` returns 1, 2 or 3 if the same action was pressed again within 500 ms. It drives repeat-older and favourites.

**Keyboard access layer.** This is the critical piece for AC.

- Problem: `PADRead` reads raw key state, so access hotkeys must not use game keys.
- Default rule: access hotkeys use **only unbound keys**, or **an unbound modifier (LCtrl, LAlt, RCtrl, RAlt) plus any key**.
- While one of those modifiers is held, `pc_access_keyboard_layer_active()` returns 1 and `PADRead` skips its keyboard section. This is a one-line `#ifdef PC_ACCESS` check next to the existing `g_pc_typing_mode` suppression.
- It is the C equivalent of SMAPI `Input.Suppress`: Ctrl+arrows can then move the look cursor without moving the C-stick.

**Gamepad.** SDL `BACK` and `GUIDE` are unbound (the GC pad has no Select). Use Back as the access modifier on controllers, for example Back+D-pad for the tracker. Optional.

**Proposed default keymap** (avoids every default ACGC binding; all of it configurable in `access.ini`):

| Action (SDA analogue) | Default |
|---|---|
| Repeat last; multi-tap goes older (`RepeatLastTextKey`) | `R` (also `LAlt+R`) |
| Stop speech (Tolk_Silence) | `LCtrl` tap, or `F2` |
| Help: speak key list | `F1` |
| Read facing tile (J) / standing tile (Alt+J) | `F` / `LAlt+F` |
| Where am I: acre, building or room (LAlt+K) | `G` |
| Coordinates (K) | `LAlt+G` |
| Time, date, weekday, weather (Q) | `T` |
| Bells in wallet (+ loan / savings) (R) | `B` |
| Held item / equipped tool (slot change) | `H` |
| Pockets summary: free slots, item count | `P` |
| Re-read current dialogue / menu details (ManualReadDialogKey, PrimaryInfoKey) | `C` |
| Object tracker: category prev/next | `LCtrl+PageUp` / `LCtrl+PageDown` |
| Object tracker: group prev/next | `PageUp` / `PageDown` |
| Object tracker: instance prev/next | `LAlt+PageUp` / `LAlt+PageDown` (SDA used Shift, but LShift is B) |
| Tracker: read selected (Home) / coordinates only (End) | `Home` / `End` |
| Tracker: auto-walk to selected | `LCtrl+Home` |
| Tracker: toggle sort proximity/alphabetical | `` ` `` (grave) |
| Favourites 1-10 (tap read, double set or go, triple clear) | `LAlt+1..0` |
| Favourite stack -/+ | `LAlt+-` / `LAlt+=` |
| Look cursor move (TileViewer arrows) | `LCtrl+Arrows` (game keys suppressed by the layer) or numpad 8/4/6/2 |
| Look cursor: auto-walk there / reset to player | `LCtrl+Return` / numpad 5 |
| Cancel auto-walk (OTCancelAutoWalking) | any movement key, or `Backspace` (Esc opens the pause menu in the port) |
| Toggle step mode (GridMovement I) | `LAlt+S`? No: S is the stick, but the layer suppresses it while LAlt is held, so it works. `N` also works. |
| Toggle facing-tile auto-read (ReadTile) | `F5` |
| Toggle beacons (Radar) | `F6` |
| Toggle warnings | `F7` |
| Cycle verbosity preset | `F8` |
| Restart speech backend (refsr) | `F9` |
| Cue volume down / up | `F10` / `F11` |

Caution: check `g_pc_keybindings` at startup and warn in speech if a user rebinding collides with an access key.

### 11.7 Auto-walk, step mode and look cursor (equivalent of SMAPI PathFindController)

- `pc_access_filter_pad(PADStatus* st)` runs at the end of `PADRead()`.
- While auto-walk is active, it overwrites `stickX`/`stickY` with a vector toward the next waypoint, scaled to `STICK_MAGNITUDE`, and clears A and B.
- Any real movement input, B, or the cancel key aborts it and speaks "Stopped moving".
- On arrival it speaks "Reached destination" and faces the target.
- Pathing: grid BFS or A* over walkable units from the game's collision data (another subsystem report covers this). Retry when no progress is made for 500 ms, as `Pathfinder` does with `CheckPointTimeout`. After 5 retries say "Target lost".
- Step mode (GridMovement): pulse the stick toward a direction until the player crosses the next unit boundary, then zero it and play `PC_ACCESS_CUE_STEP`. The first press only turns the player and plays a turn cue. Holding repeats at a speed-scaled interval.
- Pause the facing-tile auto-read during auto-walk, as SDA does with `ReadTile.Pause()`/`Resume()`.

### 11.8 Menu narration engine for AC (port of the IClickableMenuPatch idea)

```c
typedef struct {
    int menu_type;                                  /* AC submenu id */
    void (*narrate)(const PCAFrame* f, int first);  /* builds string(s), calls pca_say_checked(PCA_CH_MENU, text, key, PCA_F_INTERRUPT) */
    void (*cleanup)(void);
    const char* title_key;                          /* spoken once via pca_menu_set_oneshot_prefix on entry */
} PCAMenuNarrator;

/* per-frame */
if (f->menu_type != prev.menu_type) { cleanup(prev); pca_menu_cleanup(); first = 1; if (n->title_key) pca_menu_set_oneshot_prefix(S(n->title_key)); }
n ? n->narrate(f, first) : pca_menu_generic(f);     /* generic: "{menu name}, item {i}" or label if known */
```

Formatting rules, from SDA:

- **Item:** `name[, quantity][, state][, price][, description]`. No slot index by default; an optional `position_in_list` config adds ", 3 of 15".
- **Empty slot:** "Empty slot". Unusable here: `"{name}, not usable here"` plus a fail cue the first time the cursor lands on it.
- **Buttons:** `"{label} button"`; toggles: `"{Enabled|Disabled} {label}"`; values: `"{label}: {value}"`.
- **Tabs:** `"{tab} tab[, active]"`.
- **Paged content:** `"Page {cur} of {total}\n{content}"`.
- **Choice lists:** `"{n}: {text}"`.
- **Dedup key:** `"{menu}:{index}:{text}"`.
- **Delta pattern:** when one value changes on the same element (a quantity selector, for example), speak only the new value.

### 11.9 `access.ini` (proposed format and defaults)

This mirrors the flat parser style of `pc_settings.c`. Section headers are for humans only.

```ini
[Speech]
tts = 1                    ; master switch (Config.TTS)
backend = auto             ; auto|nvda|jaws|sapi|onecore  (Tolk_PreferSAPI analogue)
braille = 1                ; also send to braille display when backend supports it
interrupt_dialog = 1       ; 0 = queue subsequent dialogue pages
[Narration]
auto_read_dialog = 1       ; AutoReadCharacterDialog
auto_read_choices = 1      ; AutoReadQuestionDialog
auto_read_basic = 1        ; AutoReadBasicDialog
auto_read_facing = 1       ; ReadTile
read_position_in_lists = 0 ; speak "3 of 15"
verbose_coordinates = 1    ; VerboseCoordinates
use_24h = 0                ; Use24HourFormat
inventory_verbose = 1      ; !DisableInventoryVerbosity
notify_duplicate_ms = 5000 ; HudDuplicateMessageTimeout
[Warnings]
warnings = 1
warn_pockets_full = 1
warn_late_hour = 1
[Audio]
cue_volume = 80
beacons = 0                ; Radar
beacon_interval_ms = 3000
beacon_range = 5
stereo = 1                 ; RadarStereoSound
[Tracker]
sort_by_proximity = 1
wrap_lists = 0
auto_refresh = 1
[Keys]
repeat_last = R, LAlt+R
read_facing = F
...
```

Toggling from a hotkey flips the field, speaks `"{Feature}: on/off"`, and **writes the file right away** (SDA's `WriteConfig`).

### 11.10 i18n in C

- **String table.** An X-macro file `pc_access_strings_en.inc`:

```c
PCA_STR(S_SAID,            "%1$s said, %2$s")         /* menu-dialogue_box-npc_dialogue_format */
PCA_STR(S_CHOICE,          "%1$d: %2$s")
PCA_STR(S_PAGE_OF,         "Page %1$d of %2$d\n%3$s")
PCA_STR(S_EMPTY_SLOT,      "Empty slot")
PCA_STR(S_BUTTON,          "%1$s button")
PCA_STR(S_ENTERED,         "%1$s entered")
PCA_STR(S_SELECTED,        "%1$s selected")
PCA_STR(S_WARN_POCKETS,    "Warning! Pockets are full")
PCA_STR(S_END_OF_LIST,     "End of list")
PCA_STR(S_START_OF_LIST,   "Start of list")
PCA_STR(S_TOGGLE_ON,       "%1$s: on")
PCA_STR(S_TOGGLE_OFF,      "%1$s: off")
PCA_STR(S_DIR_N, "North") /* … 8 directions + "Current tile" */
```

  `enum PCAStrId { #define PCA_STR(id, s) id, … }`. The function is `const char* pca_str(PCAStrId)`.
- **Overrides.** An optional `access_lang/<code>.ini` with `S_SAID = %1$s a dit, %2$s` lines, loaded at init. Missing keys fall back to English; SDA falls back to the key itself.
- **Formatting.** Positional `%n$` placeholders let translations reorder arguments. MinGW's `__mingw_vsnprintf` supports them; with `-D__USE_MINGW_ANSI_STDIO=1` the C99 printf family does too. Check this, or write a tiny `{0}/{1}` replacer.
- **Selectors.** SDA's `{$x -> [0] .. *[1] ..}` becomes C ternaries choosing between two string IDs. `EMPTYSTRING()` is just `""`. `SIGNOFNUMBER` is `(n>0)-(n<0)`. For plurals, use `pca_plural(count, S_ITEM_ONE, S_ITEM_MANY)` plus an English helper for game item names. That is optional: AC item names are already singular in the game data, and counts can be spoken as "3 x Apple" to avoid grammar problems.
- **Game text.** Item, villager and place names come from game data, decoded by `pca_text_from_game()`, and stay in the game's language. Only glue text goes through the table, as in SDA.

### 11.11 Minimal hook points

All of these are in PC-layer files we own. Game-code `#ifdef TARGET_PC` hooks are only for state that cannot be polled; those belong to the subsystem reports.

1. `pc_main.c`, after `pc_platform_init()`: `pc_access_init();`. At exit: `pc_access_shutdown();`.
2. Once per frame on the game thread, **after** the scene exec (so the state is fresh): `pc_access_update();`. The candidate is next to `VIWaitForRetrace` or `graph_main`; see `pc-layer.md` in this research folder for the exact spot.
3. `pc_main.c` `SDL_KEYDOWN` case, before `pc_typing_handle_event(&event)` and after the capture, F3 and Esc checks: `if (pc_access_handle_sdl_event(&event)) break;`. The same goes for `SDL_CONTROLLERBUTTONDOWN` if pad combos are added.
4. `pc_pad.c:PADRead()`: wrap the keyboard block with `&& !pc_access_keyboard_layer_active()`, and call `pc_access_filter_pad(status)` before returning (auto-walk and step mode).
5. `pc_pause_menu.c` and `pc_settings_menu.c`: call `pca_say_checked(PCA_CH_MENU, …)` when the selection or value changes. These menus are fully ours, so no polling is needed.
6. `pc_typing.c`: speak "Keyboard typing on/off" on the Tab toggle, and optionally the typed character on each pushed code. Polling the editor buffer also works.

### 11.12 Suggested build order (fastest route to "playable")

1. **Speech core:** channels, checkers, multi-tap repeat, TTS toggle, `access.ini`, help key. Speak the startup line "Animal Crossing accessibility loaded, speech: {backend}".
2. **Dialogue and choice windows:** "{speaker} said, …", choices "1: …". Most of the game is dialogue.
3. **Title, player-select and save menus;** pause and settings menus.
4. **Pockets, inventory and letters;** shops (buy and sell); quantity selectors; the editor.
5. **World:** location and acre announcements, facing tile, held item, time and bells hotkeys, warnings.
6. **Object tracker and auto-walk.** These give real independence outdoors.
7. **Beacons and fishing bite cues.** Then museum, catalog, town map, NES games (out of scope or later).

---

## 12. SDA design pitfalls to avoid

- `Warnings.CheckForTimeOfDay` compares `hours < 1` against Stardew's clock, which runs 600 to 2600, so after-midnight times are 24 or 25 and the check may never fire as intended. Base the AC version on the real RTC hour and an explicit list of trigger hours (for example shops closing, and 6 am day rollover).
- `DialogueBoxPatch` interrupts every new page. Fast A-presses cut the speech off, and players then lean on repeat. Make queueing of later pages optional.
- SDA has no global "is speaking" or priority system. It relies on interrupt plus pausing ambient readers. Keep that model (simple and predictable), but add a priority so that **ambient** speech (facing tile, beacons, notifications) never interrupts **user-initiated** speech younger than about 1.5 s. Track `last_user_speech_ticks`.
- The text-box narration re-reads the whole field on every keystroke, which is noisy. Speak the character, and give a key for the whole text.
- The whole design depends on the user configuring NVDA not to interrupt speech on typed characters. Document this in the port's README, as SDA does in `docs/features.md`.
