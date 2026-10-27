# Stardew Access world navigation, digested for a C port to Animal Crossing (ACGC PC port)

Source mod: `C:/Users/<user>/stardew-access` (C#, SMAPI). Target: `C:/Users/<user>/ACGC-PC-Port` (C decomp + `pc/` layer).
Nothing in either repo was modified. Line numbers refer to the files as they are now.

Sibling reports in this folder cover the AC side in depth, and this report points into them instead of repeating them:
- `world-grid.md`: coordinates, FG item layer, collision, walkability rules (§3.5, §6.4), doors (§5.4), naming (§6.6), APIs not to call (§6.7).
- `player.md`: player struct, state machine, input pipeline and **synthetic input injection** (§8, §9, §11).
- `pc-layer.md`: the existing `pc_access_*` speech/audio layer.

---

## 0. TL;DR for the implementer

| Stardew Access feature | What it really does (exact behaviour) | AC equivalent to build |
|---|---|---|
| **Read Tile** (auto) | Every **100 ms** while the player is "free", it resolves the **facing tile** (player bbox centre + 64 px in the facing direction, 4 directions). If the tile has a name, it says just the **name** (interrupt). Dedup key is `"{name} x:{x} y:{y}"`, and the key is cleared whenever the facing tile changes. So it speaks once per new tile, and again only if the name on the same tile changes. Empty tiles say nothing. When the facing tile changes **to a colliding tile**, it plays `colliding.wav`. | Poll each frame. Facing unit = 4-way quantised yaw. Speak the name when (unit, name) changes. Play the WALL cue when the newly faced edge or unit is not passable. |
| **Read Tile** (manual) | `J` reads the facing tile, `LeftAlt+J` the standing tile. The format is `"{name}, Category: {category}"`. | Same, plus terrain, height tier, buried, acre. |
| **Tile Viewer** | A virtual cursor in **pixels**. Its default is the facing tile. Arrows move it 1 tile (64 px, auto-repeat every 200 ms while held). Shift+arrows move it 8 px. It snaps back to the facing tile whenever the player moves or turns, unless **relative cursor lock** (`L`) is on, which keeps the offset relative to the player. It speaks `"{name or blocked/empty}, {x}, {y}"`. `Ctrl+Enter` auto-walks to the cursor through the game's `PathFindController`. It says "Reached destination" when the player's tile equals the target. | A unit-grid cursor (global unit coords), the same speech, and A* walk-to-cursor. **Don't use the arrow keys**: they are the C-stick/camera in the PC port. |
| **Object Tracker** | A BFS over **every tile of the map** collects every named tile into `category → name-group → instances`. Categories are alphabetical. Groups are in BFS order (≈ Manhattan proximity) or alphabetical (`~` toggles). Instances are sorted by Euclidean distance. PgUp/PgDn move between groups, Ctrl+PgUp/PgDn between categories, Shift+PgUp/PgDn between instances. Home speaks `"{name} is {8-way compass} {rounded euclid distance} at {x}-{y}, player at {px}-{py}"`. Ctrl+Home auto-travels to the best **adjacent** tile (4 orthogonal neighbours first, then diagonals), chosen by the shortest `PathFindController` path. It retries up to 5 times on stalls. On arrival it turns to face the target and re-reads it. Esc, a movement key, the tool button or the action button cancels. | A scan of the FG layer, actors, doors and landmarks in the current scene, sorted by **true walking distance** (one Dijkstra flood). Speech gives offsets ("3 north, 5 east") or compass plus distance. A* travel to the nearest adjacent passable unit uses the same stage rule. Cancel when the user moves. |
| **Favorites** | Per save, per location: 10 slots × unlimited "stacks". Alt+N once speaks the slot. Twice within 500 ms saves the current selection or travels to the saved one (the travel waits 500 ms in case a 3rd tap comes). Three times clears the slot. Alt+- / Alt+= change stack. Alt+~ switches to saving the facing tile's coordinates. Stored in `favorites.json`. | Per town + player + scene markers file, same tap grammar. |
| **Grid Movement** | It intercepts movement keys. If the player isn't facing that way, it **turns only** and plays `dwop`. Otherwise, if the facing tile collides, nothing happens. Otherwise it validates the tile with `PathFindController`, **teleports** the player by one tile and plays the terrain footstep. First-step/turn delay is 300 ms. While held, the repeat is `(2000 − 960·speed%/100) / player.getMovementSpeed()` ms per tile (≈208 ms by default). Doors are entered by "pressing action". Warps are triggered directly with door-open/close sounds. Holding LeftCtrl gives free movement, `I` toggles. | "Step mode": each press auto-walks exactly one unit with the injected stick, with a turn-only first press. If blocked, play the WALL cue **and say what blocks**. Hold-repeat when the previous step arrives. Ctrl gives free analog movement. |
| **Radar** (experimental, off by default) | Every **3000 ms** (`rdelay` ≥ 1000), a BFS over a **±5 tile square** (`rrange` 2–10). For each named tile that isn't excluded (and isn't the faced tile), it plays `npc_*` (characters) or `obj_*` (everything else) `_{top,right,left,bottom}` by dominant axis. Stereo files are **hard-panned** (left/right only in one channel). Top and bottom are centred and differ in pitch. Mono variants use distinct short tones. The sound goes through `localSound(pos)`, so SDV applies distance volume. Everything fires in one burst. | `pc_access_beacon()` exists already (pan by dx, pitch higher north, muffle south, volume by distance). Use **staggered** pings, plus a continuous **target beacon** for the tracker selection. |
| **Obstacle feedback** | `colliding.wav` on a facing-tile change to a blocked tile. A Harmony patch **suppresses footstep sounds while walking into a blocked facing tile**, so silence means you're walking into a wall. `dwop` on a grid turn. `doorOpen`/`doorClose` on warps. "blocked"/"empty" from the tile viewer. Water is named "Water" only for impassable water tiles. There is no cliff or edge cue. | Poll `actor->bg_collision_check.result.hit_wall` for bumps. WATER/EDGE cues come from the facing unit's attribute and edge heights. |
| **Location narration** | Polls `Game1.currentLocation` each tick and says `"{name} Entered"` (interrupt) on change. `LeftAlt+K` gives the location name, `K` gives `"X: {x}, Y: {y}"`. A mail sound plays when entering the farm with mail. | Scene change → scene name. Acre change → `"Acre C-3"` (+features). Keys for position and location. |

---

## 1. Files read

Docs: `docs/features.md`, `docs/keybindings.md`, `docs/config.md`, `docs/commands.md`, `docs/guides/stardew-access-guides.md`, `docs/guides/general-guides.md`.

Source (`stardew-access/stardew-access/`):
- Features: `FeatureBase.cs`, `FeatureManager.cs`, `ReadTile.cs`, `TileViewer/TileViewer.cs`, `TileViewer/TileInfoMenu.cs`, `ObjectTracker.cs`, `TrackedObjects.cs`, `TileTrackers/TileTrackerBase.cs`, `TileTrackers/TTStardewAccess.cs`, `GridMovement.cs`, `Radar.cs`, `Warnings.cs`, `GameStateNarrator.cs`, `PlayerTriggered.cs`.
- Utils: `CurrentPlayer.cs`, `MovementHelpers.cs`, `Pathfinder.cs`, `Category.cs`, `TileInfo.cs`, `DoorUtils.cs`, `DynamicTiles.cs` (dispatch part), `InputUtils.cs`, `MiscUtils.cs`, `NPCUtils.cs`, `SpecialObject.cs`, `BoundedQueue.cs`, `MouseUtils.cs`, `TileUtils.cs`/`TerrainUtils.cs` (signatures only).
- Tiles: `AccessibleTile.cs`, `ConditionalBase.cs`, `AccessibleTileHelpers.cs`, `AccessibleLocation.cs`, `AccessibleTileManager.cs` (API).
- Commands: `CommandManager.cs`, `ReadTileCommands.cs`, `RadarCommands.cs`, `TileMarkingCommands.cs`, `OtherCommands.cs`.
- Other: `ModConfig.cs`, `ModEntry.cs` (event wiring), `CustomSoundEffects.cs`, `ScreenReader/IScreenReader.cs`, `ScreenReader/ScreenReaderImpl.cs`, `Patches/MiscPatches/SoundsHelperPatch.cs`, `GameLocationPatch.cs`, `Game1Patch.cs`, `i18n/en.ftl`.
- Assets: `assets/sounds/*.wav` (I analysed channels, balance and pitch with Python), `assets/TileData/*.json`.
- AC side, spot-checked: `include/m_field_info.h`, `include/m_collision_bg.h`, `include/m_random_field.h`, `include/m_npc_walk.h`, `include/m_scene.h`, `include/m_actor.h`, `include/m_player_lib.h`, `include/m_name_table.h`, `src/game/m_collision_bg.c:1954`, `src/game/m_tag_ovl.c:2593-2606`, `src/game/m_player_common.c_inc:2201-2277,2578-2590`, `src/game/m_npc_walk.c:655`, `src/game/m_notice.c:260-282`, `pc/include/pc_access.h`, `pc/src/pc_access_audio.c`, `pc/src/pc_pad.c`, `pc/src/pc_keybindings.c`, `pc/src/pc_main.c:185-190`.

---

## 2. Stardew Access runtime architecture (for orientation)

### 2.1 Feature loop
`Features/FeatureManager.cs:11-22` holds a fixed-order list of singleton features:
```csharp
private static readonly List<FeatureBase> AllFeatures =
[
    KonamiCode.Instance,
    PlayerTriggered.Instance,
    ReadTile.Instance,
    TileViewer.Instance,
    GridMovement.Instance,
    ObjectTracker.Instance,
    GameStateNarrator.Instance,
    Warnings.Instance,
    Radar.Instance,
];
```
- `UpdateEvent` (SMAPI `UpdateTicked`, 60 Hz) calls `feature.Update()` on every feature.
- `OnButtonPressedEvent` gives each feature `OnButtonPressed()` in order, and **the first one that returns true consumes the key** (`if (feature.OnButtonPressed(sender, e)) break;`).
- `OnButtonsChangedEvent` gives every feature `OnButtonsChanged()`, used for `KeybindList.JustPressed()` combos.
- `OnPlayerWarpedEvent` sends `OnPlayerWarped()` to all features.

`FeatureBase.cs`:
```csharp
public abstract void Update(object? sender, UpdateTickedEventArgs e);
public virtual bool OnButtonPressed(object? sender, ButtonPressedEventArgs e) { return false; }
public virtual void OnButtonsChanged(object? sender, ButtonsChangedEventArgs e) { }
public virtual void OnPlayerWarped(object? sender, WarpedEventArgs e) { }
```
The C equivalent is one `pc_access_frame(GAME_PLAY*)` that calls `acc_feature_X_update()` in a fixed order, plus one keyboard dispatch that stops at the first handler that consumes the key. Keys a handler consumes must also be removed from the game's input (SDA calls `Input.Suppress(button)`). In the PC port that means filtering in `PADRead()` (see `player.md` §11).

### 2.2 Gating
Almost every world feature returns early unless `Context.IsPlayerFree`: no menu, no event, no cutscene, the player can move. The AC analogue is "gameplay scene, no submenu/message window, player in a free-movement main index". `player.md` §5.2 lists the free indices: 7 WAIT, 8 WALK, 9 RUN, 10 DASH, 13 TURN_DASH. `world-grid.md` §6.1 gives `acc_world_ready()`.

### 2.3 Speech semantics (`ScreenReader/ScreenReaderImpl.cs`)
- `Say(text, interrupt)` (line ~82): skips empty text and TTS-off, replaces `^` with a newline, appends to `SpokenBuffer`, then calls CrossSpeak `Output(text, interrupt)`.
- `SpokenBuffer = new BoundedQueue<string>(size: 20, allowDuplicacy: false)` (line ~57). It drops a string only if it equals the **most recent** entry (`BoundedQueue.Add`: `if (!_duplicacy && val.Equals(_queue[_rear])) return;`).
- `SayWithChecker(text, interrupt, customQuery)`: speaks only if `customQuery ?? text` differs from the previous one.
- **`SayWithTileQuery`** (lines ~206-215), the tile reader's dedup:
```csharp
public bool SayWithTileQuery(string text, int x, int y, bool interrupt, bool excludeFromBuffer = false)
{
    string query = $"{text} x:{x} y:{y}";
    if (prevTextTile == query)
        return false;
    prevTextTile = query;
    return Say(text, interrupt, excludeFromBuffer: excludeFromBuffer);
}
```
- Repeat-last (`PlayerTriggered.cs:45-55`): `LeftAlt+Space` speaks `SpokenBuffer[^repeatTextIndex]` and increments the index. A 500 ms timer resets it, so each press within 500 ms goes one entry older. The repeat itself is excluded from the buffer. The PC port already has `pc_access_speech_repeat(int step_older)`.
- `ReadTile.Instance.PauseUntil(2500)` is called by `Warnings` so the tile reader doesn't talk over a warning. The C version needs `acc_tile_reader_mute_until(ms)`.

---

## 3. Tile reader

### 3.1 Facing tile (`Utils/CurrentPlayer.cs:171-200`)
```csharp
public static Vector2 FacingTile
{
    get
    {
        int x = Game1.player.GetBoundingBox().Center.X;
        int y = Game1.player.GetBoundingBox().Center.Y;
        int offset = 64;
        switch (Game1.player.FacingDirection)
        {
            case 0: y -= offset; break;   // up / north
            case 1: x += offset; break;   // right / east
            case 2: y += offset; break;   // down / south
            case 3: x -= offset; break;   // left / west
        }
        x /= Game1.tileSize;   // tileSize = 64 px
        y /= Game1.tileSize;
        return new Vector2(x, y);
    }
}
```
SDV facing is always one of 4 directions. Standing tile is `Game1.player.Tile`.

### 3.2 Update loop and dedup (`Features/ReadTile.cs`)
```csharp
// 36-52
public override void Update(object? sender, UpdateTickedEventArgs e)
{
    if (!Context.IsPlayerFree) return;
    if (!MainClass.Config.ReadTile) return;
    if (_isBusy) return;
    if (_shouldPause) return;
    _isBusy = true;
    Run();
    Task.Delay(_delay).ContinueWith(_ => { _isBusy = false; });   // _delay = 100 ms
}
```
```csharp
// 105-191 (Run), condensed but faithful
public void Run(bool manuallyTriggered = false, bool playersPosition = false)
{
    Vector2 tile = playersPosition ? CurrentPlayer.Position : CurrentPlayer.FacingTile;
    int x = (int)tile.X, y = (int)tile.Y;
    if (Context.IsPlayerFree || (Game1.CurrentEvent?.id == "13") || (CarpenterMenu on farm))
    {
        if (!manuallyTriggered && _prevTile != tile)
            MainClass.ScreenReader.PrevTextTile = "";            // new facing tile => allow re-speak
        bool isColliding = TileInfo.IsCollidingAtTile(currentLocation, x, y);
        (string? name, string? category) = TileInfo.GetNameWithCategoryNameAtTile(tile, currentLocation);
        if (name != null)
            if (manuallyTriggered)
                Say(Translate("feature-read_tile-manually_triggered_info", {tile_name=name, tile_category=category}), true);
            else
                SayWithTileQuery(name, x, y, true);             // interrupt = true
        if (Config.ReadTileDebug && manuallyTriggered) { /* speak raw map-layer tile indexes */ }
        if (isColliding && _prevTile != tile)
            Game1.playSound("colliding");                       // bump earcon on facing a blocked tile
        if (!manuallyTriggered)
            _prevTile = tile;
    }
}
```
**Exact semantics to replicate:**
1. Auto reads target the **facing** tile only. The standing tile is never auto-read.
2. It speaks when the facing tile changes **and** that tile has a name. It also speaks when the name on the same tile changes (the query includes the name): an NPC walks in, a crop ripens, an item drops.
3. Facing an empty tile is **silent**. Because the query is cleared on every facing-tile change, turning A → B (empty) → A re-announces A.
4. `colliding.wav` plays once when the facing tile changes to a colliding tile. Holding still against a wall doesn't repeat it.
5. Auto reads interrupt. Manual reads (`J`, `LeftAlt+J`) also interrupt and use the format `"{name}, Category: {category}"` (`en.ftl: feature-read_tile-manually_triggered_info = {$tile_name}, Category: {$tile_category}`).
6. Manual reads don't update `_prevTile`, so they don't disturb the auto dedup.
7. The whole thing runs at 10 Hz rather than per frame. It's throttling, not debouncing.

Keys (`ModConfig.cs`): `ReadTileKey = "J"`, `ReadStandingTileKey = "LeftAlt + J"`, plus the bool `ReadTile = true`. Other knobs: `ReadFlooring=false` (flooring is skipped unless enabled), `WateredToggle`, `ReadTileDebug`, `ReadHoedDirtInMineShafts`.

### 3.3 Name resolution priority (`Utils/TileInfo.cs:174-456`, `GetTranslationKeyWithCategoryAtTile`)
The first match wins:
1. **Characters**: other online farmers on that tile, then `currentLocation.isCharacterAtTile(tile)`. These are Farmers, Monsters (with colour, "dangerous", "armored" and similar decorations), Pets ("can be pet" status changes the category to `pending`), and NPCs/Horses.
2. **Farm animals** (`GetFarmAnimalAt`).
3. **Doors** (`GetDoorAtTile` → `DoorUtils.GetAllDoors`: static doors + warps + doors + interior doors + tile-index doors).
4. **Static tiles**: the user layer first, then the mod layer (`MainClass.TileManager.GetNameAndCategoryAt((x,y), "user"/"stardew-access", location)`).
5. **Dynamic tiles** (`DynamicTiles.GetDynamicTileAt`): panning spot; the "Action" tile property in the Buildings layer; per-location handlers (Beach, Farm, Town, MineShaft...); festival handlers; mod-registered handlers.
6. **Objects** (`isObjectAtTile` → `GetObjectAtTile`). Chests get their colour, signs get their text, pots get their contents, and so on.
7. **Water**: only `if (isWaterTile && !lessInfo && IsCollidingAtTile)` → `("tile-water-name", CATEGORY.Water)`.
8. **Resource clumps**. With `lessInfo`, only the clump's origin tile is reported.
9. **Large terrain features** (bushes, tents).
10. **Terrain features** (trees, crops/hoe dirt, grass, flooring).
11. **Junimo bundles**.
12. **Dropped items** (`debris`), when `TrackDroppedItems` is on: `"{count} {item}"` with category `dropped_items`.
13. Otherwise `(null, Other)`, which means silence.

`lessInfo = true` is the scanner mode used by the object tracker and radar. It drops volatile detail (door open/closed state, "entrance" suffixes) and reports multi-tile things once (at their origin), so the tracker's grouping by name isn't fragmented.

Tile-viewer and manual fallback (`TileInfo.cs:147-162`):
```csharp
public static string GetNameAtTileWithBlockedOrEmptyIndication(Vector2 tile)
{
    String? name = GetNameAtTile(tile);
    if (!(CarpenterMenu on farm) && CurrentPlayer.PositionX == (int)tile.X && CurrentPlayer.PositionY == (int)tile.Y)
        name = $"{Game1.player.displayName}, {name}";             // cursor on the player's own tile
    return name ?? Translate(IsCollidingAtTile(Game1.currentLocation, (int)tile.X, (int)tile.Y)
            ? "feature-tile_viewer-blocked_tile_name"            // "blocked"
            : "feature-tile_viewer-empty_tile_name");            // "empty"
}
```

### 3.4 Collision test (`TileInfo.cs:498-540`, `IsCollidingAtTile`)
- A warp tile always counts as **not colliding** (`if (DoorUtils.IsWarpAtTile((x, y), currentLocation)) return false;`).
- It builds a player-sized rectangle at the tile, checks terrain features by hand, and otherwise calls `currentLocation.isCollidingPosition(tileBoundingBox, viewport, isFarmer: true, ...)`.
- Special case: the Sewer seal tile.

The lesson for AC: "colliding" means "the player can't stand here", computed with the game's own collision for a player-sized body.

### 3.5 Categories (`Utils/Category.cs:44-77`)
These are string keys with translated display names. The list is extensible at runtime (`CATEGORY.FromString` adds unknown names):
`animals, bridges, buildings, bushes, bundles, containers, crops, debris, decor, doors, dropped_items, farmers, fishing, fishponds("fish ponds"), flooring, forageables, furniture, interactables, lights, machines, mine_items, monsters, npcs, other, pending, quest, ready, resource_clumps, trees, unknown, water`.

Two of them are **status** categories rather than kinds: `pending` (needs action, such as unwatered crops or an unpetted pet) and `ready` (harvestable, mailbox with mail, machine output ready). The tracker therefore doubles as a to-do list.

### 3.6 Static tile data format (`assets/TileData/tiles.json`, `Tiles/AccessibleTile.cs`)
The top level is an object keyed by **location name**, or by festival name for event maps. Each value is an array of entries:
```json
"FarmHouse": [
  {
    "NameOrTranslationKey": "static_tile-farmhouse-cellar_door",
    "X": [19, 20],
    "Y": [35],
    "Category": "doors",
    "Conditions": ["FarmHouse:3"]
  }
],
"Festival of Ice": [
  {
    "NameOrTranslationKey": "static_tile-festival_of_ice-pool1",
    "DynamicNameOrTranslationKey": null,
    "X": [74, 75], "Y": [32, 33],
    "DynamicCoordinates": null,
    "Category": "fishing",
    "WithMods": null,
    "Conditions": ["ActiveEvent:festival_winter8"],
    "IsEvent": true,
    "Suffix": null
  }
]
```
Serializer fields (`AccessibleTile.JsonSerializerFormat`):
```csharp
public string? NameOrTranslationKey; public string? DynamicNameOrTranslationKey;
public int[]? X; public int[]? Y;            // cartesian product X×Y => all coordinates
public string? DynamicCoordinates;           // name of a registered coordinate helper
public string? Category;                     // CATEGORY key
public string[]? WithMods;                   // all must be loaded
public string[]? Conditions;                 // "Name:arg" => Condition_Name helper (Farm, FarmHouse, HasQuest, ActiveEvent, JojaMember…)
public bool? IsEvent; public string? Suffix; // suffix fluent token e.g. "suffix-building_door"; "" = no suffix
```
- Exactly one of static or dynamic coordinates must be present, and at least one name.
- `generateCoordinatesCombination` iterates `y` in the outer loop and `x` in the inner loop.
- Locations load as an `OverlayedDictionary` with layers `["stardew-access", "user"]`. The user layer (`tiles_user.json`, written by the in-game Tile Info Menu) overrides the mod layer.
- An entry with `"IsLocationSettings": true` sets location-wide `WithMods`, `Conditions` and `Event` instead of describing a tile.

Other TileData files:
- `DoorTileIndexes.json`: `{"Mine,UndergroundMine": {"112":"Elevator","115":"Up Ladder","173":"Down Ladder","174":"Shaft"}}`. The comma-separated key applies to several locations. A map tile index in the Buildings layer becomes a door name. Duplicates are numbered ("Down Ladder 2").
- `BundleLocations.json`: `{location: {bundleName: [x, y]}}`.
- `QualifiedItemIds.json`: `{category: {translationKeyOrEmpty: ["(O)313", ...]}}`. It overrides the category and name of objects by ID.
- `dynamic_tile_categories.json`: `{"dynamic_tile-luau-luau_soup": "interactables"}`.
- `resource_clump_name_translation_keys.json`: clump index to name key.
- `favorites.json` is written at runtime (§5.9).

### 3.7 Door naming rules (`Utils/DoorUtils.cs`), useful patterns for AC
- **Warps** (`GetWarps`): the name is the static name if one exists. Otherwise it's `"{TargetName with _→space} Entrance"`, or just the target name with `lessInfo`.
- **Doors** (`GetDoors`): a named door becomes `"{name} Door"`. Unnamed doors get `"Door1"`, `"Door2"`..., and **adjacent unnamed doors share one name** (Manhattan distance 1 to the previous unnamed door). A double door therefore reads as one door.
- **Interior doors** (`GetInteriorDoors`): `"Interior Door N"` plus `": opened "`/`": closed "` unless `lessInfo`. The adjacency merging is the same.
- The caches are invalidated on location change (`CheckAndInvalidateCache`).

---

## 4. Tile viewer (`Features/TileViewer/TileViewer.cs`)

### 4.1 Cursor model
All positions are **map pixels**. `GetTileCursorPosition()` (73-89):
```csharp
Vector2 target = PlayerPosition;                       // player bounding-box centre (px)
if (_relativeOffsetLock) target += _relativeOffsetLockPosition;
else                     target += PlayerFacingVector + _viewingOffset;   // facing vector = ±64 px
return target;
// GetViewingTile() = (int)(pos / 64)
```
- **Default**: the cursor sits on the faced tile, so `_viewingOffset = 0`.
- **Reset** (`Update`, 398-404): when the player's facing or pixel position changes, `_viewingOffset = Vector2.Zero`. The cursor snaps back to the faced tile on any movement or turn. The locked offset is not reset.
- **Relative cursor lock** (`L`, 120-136): on enable, `_relativeOffsetLockPosition = PlayerFacingVector + _viewingOffset`. The cursor is then "player + fixed offset" no matter which way the player faces. It follows the player around while keeping the offset. Speech: `"Relative cursor lock: Enabled/Disabled"`.
- **Bounds** (`TryMoveTileView`, 333-350; `IsPositionOnMap`, 445-456): the destination must be inside the map's display size, or be a warp tile (warps can sit one tile off the map). With `LimitTileCursorToScreen` it must also be on screen. An invalid move is **silently ignored**, with no speech and no sound. Don't copy that; play the EDGE cue.
- **Mouse snap** (`SnapMouseToPlayer`, with `SnapMouse=true`): the OS mouse is moved to the cursor, so tools and clicks target the cursor tile. This doesn't apply to AC, where tools always act on the unit in front.

### 4.2 Keys and speech
| Key (default) | Action |
|---|---|
| Up/Right/Down/Left | Move 64 px (1 tile). **Held auto-repeat**: polled in `Update`, with a per-direction flag re-armed after 200 ms (`Task.Delay(200)`), so 5 tiles/s. |
| LeftShift + arrows | Move `TileCursorPreciseMovementDistance` = 8 px. |
| L | Toggle relative cursor lock. |
| LeftControl + Enter | Auto-walk to the cursor tile. |
| LeftShift + Enter | Open the Tile Info Menu for the cursor tile. |
| Escape | Cancel auto-walk (shared key `OTCancelAutoWalking`). |

Speech after each move (`CursorMoveInput`, 276-331):
```csharp
string name = TileInfo.GetNameAtTileWithBlockedOrEmptyIndication(GetViewingTile());
MainClass.ScreenReader.Say(precise
    ? $"{name}, {position.X}, {position.Y}"                 // pixel coords in precise mode
    : $"{name}, {(int)(position.X / 64)}, {(int)(position.Y / 64)}", true);  // tile coords
```
Examples: `"Mailbox, 68, 15"`, `"blocked, 70, 15"`, `"empty, 71, 15"`, `"Abigail, 20, 33"`.

### 4.3 Auto-walk to the cursor (`StartAutoWalking` 215-242, `Update` 408-425, `StopAutoWalking` 248-256)
```csharp
private void StartAutoWalking()
{
    PathFindController controller = new(Game1.player, Game1.currentLocation, GetViewingTile().ToPoint(), Game1.player.FacingDirection)
    { allowPlayerPathingInEvent = true };
    if (controller.pathToEndPoint != null && controller.pathToEndPoint.Count > 0)
    {
        Game1.player.controller = controller;                // the game drives the farmer along the path
        IsAutoWalking = true;
        _finalTile = GetViewingTile();
        ReadTile.Instance.Pause();                           // silence auto tile reads while walking
        Say("Moving to {x}-{y}.")
    }
    else Say("Cannot move to {x}-{y}.")
}
// Update while walking:
if (Game1.activeClickableMenu != null) { StopAutoWalking(); return; }         // menu opened => silent stop
if (Vector2.Distance(_prevTile, CurrentPlayer.Position) >= 2f) { _prevTile = CurrentPlayer.Position; Game1.player.checkForFootstep(); }  // footstep every 2 tiles
if (_finalTile != Vector2.Zero && _finalTile == CurrentPlayer.Position) { Say("Reached destination"); StopAutoWalking(); }
// StopAutoWalking(wasForced): controller = null; IsAutoWalking = false; ReadTile.Resume(); if (wasForced) Say("Stopped moving");
```
Input while auto-walking (`OnButtonPressed` 162-212):
- Esc stops with "Stopped moving" and the key is suppressed.
- Any movement key stops with "Stopped moving". The movement is not suppressed, so the player starts walking manually.
- Use-tool stops, then calls `Game1.pressUseToolButton()`.
- Action stops, then calls `Game1.pressActionButton(...)`.
- **Every other key is suppressed** except inventory slot keys, toolbar swap and LeftControl.

### 4.4 Tile Info Menu (`TileViewer/TileInfoMenu.cs`)
A dialogue box with three options:
1. **Mark this tile**: a 0-9 slot used by the building-placement commands. Farm only.
2. **Add to user tile data**: a child form (`TileDataEntryMenu`) where the user picks a name, a category and optional conditions (mod, farm type, quest, event, Joja). It writes `tiles_user.json`. If data already exists there, the options become Edit/Delete.
3. **Speak detailed tile info**: speaks the name with the blocked/empty fallback and logs layer indexes.

The AC analogue is a "name this spot" marker that then shows up as an object in the tracker's **Markers** category.

---

## 5. Object tracker (`Features/ObjectTracker.cs`, `TrackedObjects.cs`, `TileTrackers/*`, `Utils/Pathfinder.cs`, `Utils/MovementHelpers.cs`)

### 5.1 Data model
```csharp
// TrackedObjects.cs:15
private readonly SortedList<string, Dictionary<string, List<SpecialObject>>> Objects = [];
//                       category ──► object-group name ──► instances
// SpecialObject.cs
public class SpecialObject {
    public string name; public Vector2 TileLocation; public Vector2? PathfindingOverride;
    public NPC? character; public bool reachable = true; public string? unreachable_reason;
}
// ObjectTracker selection state
internal string? SelectedCategory; internal string? SelectedObjectGroup; internal int? SelectedObjectIndex;
internal Vector2? SelectedCoordinates;   // set when a coordinate favorite is being travelled to
```

### 5.2 Scanning (`TTStardewAccess.FindObjects` → `Radar.SearchLocation`, `Radar.cs:175-228`)
```csharp
toSearch.Enqueue(Game1.player.Tile); searched.Add(Game1.player.Tile);
while (toSearch.Count > 0) {
    Vector2 item = toSearch.Dequeue();
    tileInfo = CheckTile(item, currentLocation, true);          // lessInfo = true
    if (tileInfo.Item1 && tileInfo.name != null)
        detectedTiles.Add(item, (tileInfo.name, tileInfo.category));
    for (int i = 0; i < 4; i++) {                               // 4-neighbour flood
        Vector2 dir = new(item.X + dirX[i], item.Y + dirY[i]);
        if (!searched.Contains(dir) && (DoorUtils.IsWarpAtTile(dir) || currentLocation.isTileOnMap(dir))) {
            toSearch.Enqueue(dir); searched.Add(dir);
        }
    }
}
```
- The flood ignores collision. It covers **every tile on the map**, ordered by BFS rings, which is Manhattan distance from the player.
- `TTStardewAccess` then calls `AddFocusableObject(category, name, tile)` for each hit. A category named `"animal"` is skipped. The comparison is against the translated category string, so it's probably ineffective.
- `TrackedObjects.AddObjects` then sorts **instances within each group** by Euclidean distance to the player.

### 5.3 Ordering
- **Categories**: `SortedList<string,…>` gives **alphabetical** order by display string, always.
- **Object groups in a category**: a `Dictionary` keeps insertion order. Insertion is BFS order, so groups are effectively ordered by the Manhattan distance of their nearest member. That is "sort by proximity" (default `OTSortByProximity = true`).
- **Alphabetical mode** (`~` toggles, speaking `"Sort by Proximity: Enabled/Disabled"`) re-inserts groups ordered by key (`TrackedObjects.FindObjectsInArea` 31-43).
- **Instances in a group** are always ordered nearest-first (Euclidean).

### 5.4 Keys (`ModConfig.cs` defaults; the docs omit the in-group keys)
| Key | Config | Action |
|---|---|---|
| Ctrl+PgUp / Ctrl+PgDn | `OTCycleUpCategory` / `OTCycleDownCategory` | Previous/next category. Speaks `"{Category}, {first group name}"` and appends `", End of list"`/`", Start of list"` at the edges. |
| PgUp / PgDn | `OTCycleUpObjectGroup` / `OTCycleDownObjectGroup` | Previous/next group. Speaks `"{group name}"` plus `", Group, N items"` when N > 1, plus the edge suffix. |
| Shift+PgUp / Shift+PgDn | `OTCycleUpInGroup` / `OTCycleDownInGroup` (not in docs) | Previous/next instance. Speaks `"{x}-{y}, {i} of {n}"`. At the edge, the position part is dropped and the edge suffix is added. |
| Home | `OTReadSelectedObject` | Refreshes, then reads with direction and distance. |
| End | `OTReadSelectedObjectTileLocation` | Refreshes, then reads coordinates only. |
| Ctrl+Home | `OTMoveToSelectedObject` | Refreshes, reads, then auto-travels. |
| Escape | `OTCancelAutoWalking` | Cancels travel. |
| ~ (OemTilde) | `OTSwitchSortingMode` | Toggles proximity/alphabetical. |
| Alt+1..0, Alt+-, Alt+=, Alt+~, Alt+Backspace | favorites | §5.9 |

Config flags: `OTWrapLists=false` (no wrap; stops at the edge and says "End of list"), `OTAutoRefreshing=true`, `OTSortByProximity=true`, `OTRememberPosition=true` (unused).

The cycling helper is `MiscUtils.Cycle` (line ~27). It increments or decrements first, then clamps (or wraps), and returns `edgeOfList` when it clamped or wrapped.

### 5.5 Speech strings (`i18n/en.ftl`, verbatim)
```
feature-object_tracker-read_selected_object = {$object_name} {$only_tile ->
    [0] is {$direction} {$distance}
    *[1] {EMPTYSTRING()}
  } at {$object_x}-{$object_y}, player at {$player_x}-{$player_y}
feature-object_tracker-read_selected_coordinates = Coordinates {$coordinates} {$only_tile ->
    [0] is {$direction} {$distance}
    *[1] {EMPTYSTRING()}
  } player at {$player_x}-{$player_y}
feature-object_tracker-read_selected_object_in_group = {$object_x}-{$object_y}{$read_position ->
    [0] {EMPTYSTRING()}
    *[1] , {$pos_in_group} of {$count}
  }
feature-object_tracker-group_info = Group, {$count -> [one] 1 item *[other] {$count} items }
feature-object_tracker-moving_to = Moving to {$object_x}-{$object_y}.
feature-object_tracker-could_not_find_path = Could not find path to object.
feature-object_tracker-no_objects_found = No objects found.
feature-object_tracker-end_of_list = End of list.
feature-object_tracker-start_of_list = Start of list.
feature-object_tracker-read_favorite = Favorite {$favorite_number} is {$target_object} ({$target_category})
feature-object_tracker-read_favorite_stack  = Favorite stack {$stack_number}
feature-object_tracker-favorite_unset = Favorite {$favorite_number} is unset
feature-object_tracker-favorite_save = Saving {$selected_object} ({$selected_category}) to {$location_name} favorite {$favorite_number}
feature-object_tracker-favorite_save_coordinates = Saving coordinates {$coordinates} to {$location_name} favorite {$favorite_number}
feature-object_tracker-favorite_cleared = {$location_name} favorite {$favorite_number} cleared
feature-object_tracker-no_destination_selected = No destination selected
direction-north = North … direction-north_east = Northeast … direction-current_tile = Current tile
```
Concrete outputs:
- Home: `"Mailbox is Northeast 7 at 68-15, player at 64-20"`.
- End: `"Mailbox at 68-15, player at 64-20"`. The template gives `"Mailbox  at …"` with a double space.

**Distance has no unit.** It's `Math.Round(Euclidean)`.

### 5.6 Direction and distance (`Utils/MovementHelpers.cs:116-157`, verbatim)
```csharp
internal static string GetDirectionTranslationKey(Vector2 start, Vector2 end)
{
    double tan_Pi_div_8 = Math.Sqrt(2.0) - 1.0;           // tan(22.5°) ≈ 0.4142
    double dx = end.X - start.X;
    double dy = start.Y - end.Y;                          // screen-y inverted => +dy is north
    if (Math.Abs(dx) > Math.Abs(dy)) {
        if (Math.Abs(dy / dx) <= tan_Pi_div_8) return dx > 0 ? "direction-east" : "direction-west";
        else if (dx > 0) return dy > 0 ? "direction-north_east" : "direction-south_east";
        else             return dy > 0 ? "direction-north_west" : "direction-south_west";
    } else if (Math.Abs(dy) > 0) {
        if (Math.Abs(dx / dy) <= tan_Pi_div_8) return dy > 0 ? "direction-north" : "direction-south";
        else if (dy > 0) return dx > 0 ? "direction-north_east" : "direction-north_west";
        else             return dx > 0 ? "direction-south_east" : "direction-south_west";
    } else return "direction-current_tile";
}
internal static double GetDistance(Vector2? player, Vector2? point)
{   /* null checks */
    double value = Math.Sqrt(Math.Pow((point.Value.X - player.Value.X), 2) + Math.Pow((point.Value.Y - player.Value.Y), 2));
    return Math.Round(value);
}
```
In C:
```c
static const char* acc_dir8_name(int dx, int dz /* +z = south */) {
    const double t = 0.41421356237;            /* tan(22.5°) */
    double ex = dx, ny = -dz;                  /* north positive */
    if (dx == 0 && dz == 0) return "here";
    if (fabs(ex) > fabs(ny)) {
        if (fabs(ny / ex) <= t) return ex > 0 ? "east" : "west";
        return ex > 0 ? (ny > 0 ? "northeast" : "southeast") : (ny > 0 ? "northwest" : "southwest");
    }
    if (fabs(ex / ny) <= t) return ny > 0 ? "north" : "south";
    return ny > 0 ? (ex > 0 ? "northeast" : "northwest") : (ex > 0 ? "southeast" : "southwest");
}
```

### 5.7 Auto-refresh (`ObjectTracker.Tick`, 215-255, called when `e.IsMultipleOf(5)`, every 5 ticks)
A round-robin of cheap change detectors, `updateActions` (72-81). Each compares a stored count with the current one: debris count, objects count, furniture count, resource clumps, terrain features, large terrain features, and a "special" check (egg-festival props, the island hut tree).
- Each Tick runs **one** action.
- At the end of the list, if any count changed, it calls `GetLocationObjects(resetFocus: SortByProximity)`. **In proximity mode a refresh resets focus to the first category's first object**, because the order changed.
- One full cycle is 7 Ticks × 5 frames = 35 frames, about 0.6 s.
- Bug: `MiscUtils.Cycle` pre-increments, and the index is reset to 0, so `updateActions[0]` (debris) never runs.

Other refresh points:
- Every Home, End, Ctrl+Home or `~` press refreshes first (`GetLocationObjects(resetFocus: false)`).
- On warp: `GetLocationObjects(resetFocus: true)` and `FavoriteStack = 0`.

Keeping focus: `GetLocationObjects` keeps the selected category and group if they still exist after the rescan. Otherwise it falls back to the first object (`SetFocusToFirstObject`).

### 5.8 Auto-travel
**Choosing the destination tile** (`MoveToCurrentlySelectedObject` 620-653 → `MovementHelpers.GetClosestTilePath` 93-109):
```csharp
private static readonly List<Vector2>[] Stages = [
    [ new(0,-1), new(1,0), new(0,1), new(-1,0) ],        // stage 1: orthogonal neighbours of the object
    [ new(-1,-1), new(1,-1), new(1,1), new(-1,1) ]       // stage 2: diagonal neighbours
];
internal static Vector2? GetClosestTilePath(Vector2? tilePosition) {
    foreach (var stage in Stages) {
        Vector2? closestTile = GetClosestNavigableTile(stage, tilePosition, Game1.player.Tile);
        if (closestTile != null) return closestTile;     // only try diagonals if no orthogonal tile is reachable
    }
    return null;
}
private static Vector2? GetClosestNavigableTile(List<Vector2> tiles, Vector2? tilePosition, Vector2 playerLocation) {
    foreach (var tile in tiles) {
        Vector2 tileLocation = tilePosition.Value + tile;
        PathFindController controller = new(Game1.player, Game1.currentLocation, tileLocation.ToPoint(), -1);  // game A*
        if (controller.pathToEndPoint != null) {
            int tileDistance = controller.pathToEndPoint.Count;
            double distanceToObject = GetDistance(tileLocation, playerLocation);
            if (closestTileDistance == null || tileDistance <= closestTileDistance && distanceToObject <= closestTileDistance)
            { closestTile = tileLocation; closestTileDistance = tileDistance; }
        }
    }
    return closestTile;
}
```
- The target is the **object's tile + a neighbour**, so the player ends up standing next to the object, which can then be faced and used.
- `SpecialObject.PathfindingOverride` lets a tile be reached through a different anchor.
- A coordinate favorite (`SelectedCoordinates`) is used directly as the destination, with no neighbour search.
- Pathfinding uses SDV's own `PathFindController`, the game's built-in A* over tiles (4-directional, using the location's passability, with a search limit). The mod has **no A* of its own**.

**Running the walk** (`Utils/Pathfinder.cs`):
```csharp
public Pathfinder(Func<int,int,Vector2?,bool> retryAction, Action<Vector2?> stopAction,
                  int minMillisecondsBetweenSteps = 300, int maxRetryAttempts = 5, int defaultDirection = -1,
                  int checkPointTimeout = 500, int msBetweenCheckingPathfindingController = 1000)
// footstepTimer = minMs + 50 = 350 ms: while player.controller != null => currentLocation.playTerrainSound(player.Tile)
// checkPathingTimer = 1000 ms:
if (player.controller != null && (Game1.activeClickableMenu == null || Game1.IsMultiplayer))
    if (player.controller.timerSinceLastCheckPoint > CheckPointTimeout)      // stalled > 500 ms
        if (pathfindingRetryAttempts < MaxRetryAttempts) {
            pathfindingRetryAttempts++;
            /* dead code: "> MaxRetryAttempts" can't be true inside this branch -> "Pathfinding forcibly stopped. Target Lost." never spoken */
            if (pathfindingRetryAttempts == 1) Say("Target unreachable, re-trying...", true);
            bool shouldContinue = retryAction.Invoke(attempt, Max, LastTargetedTile);
            if (!shouldContinue) pathfindingRetryAttempts = MaxRetryAttempts + 1;
        }
internal void StartPathfinding(Farmer player, GameLocation location, Point targetTile, int? direction = null) {
    IsActive = true; LastTargetedTile = targetTile.ToVector2(); StopTimers(); StartTimers();
    player.controller = new PathFindController(player, location, targetTile, direction.Value,
        (Character farmer, GameLocation location) => { StopPathfinding(); });   // end-behaviour callback = arrival
}
internal void StopPathfinding() { IsActive = false; StopTimers(); stopAction.Invoke(LastTargetedTile); player.controller = null; }
```
Retry action (`ObjectTracker.RetryPathfinding`, 257-277):
- If the focus is still valid, it **ghosts NPCs**. Any NPC standing on the player's tile gets `IsInvisible = true` for 100 ms (`NPCUtils.GhostNPC(npc, sameTile: true)`), so the player can walk through.
- Otherwise it rescans and gives up.

Stop action (`ObjectTracker.StopPathfinding`, 279-286), which also runs on normal arrival:
```csharp
FixCharacterMovement();                                    // clears eating/tool/slingshot flags, CanMove = true, dismount
if (lastTargetedTile != null) FacePlayerToTargetTile(lastTargetedTile.Value);   // 8-way dir; only N/E/S/W cases face, diagonals don't
ReadCurrentlySelectedObject();                             // re-announce: "Mailbox is North 1 at …" = arrival confirmation
GetLocationObjects(resetFocus: SortByProximity);
pathfinder?.Dispose();
```
Note that `FacePlayerToTargetTile` turns toward the **destination tile** (where the player now stands), not toward the object. The direction is then usually "current tile", so the player doesn't turn at all. This is a bug in SDA. For AC, face the **object**.

**Cancel behaviour** (`ObjectTracker.OnButtonPressed` 122-171, `Update` 97-120):
- Esc stops and suppresses the key.
- Any held movement key stops and suppresses the key.
- Use-tool stops, then uses the tool.
- Action stops, then performs the action.
- When the player stops being "free" (menu, event), it stops and calls `completelyStopAnimatingOrDoingAction()`. This is silent.

Speech flow on Ctrl+Home:
1. `ReadCurrentlySelectedObject` gives "X is NE 7 at …".
2. `"Moving to {x}-{y}."`, or `"Could not find path to object."`.
3. On a stall: "Target unreachable, re-trying...".
4. On arrival: the object is read again.

There's no explicit "arrived" phrase in the tracker. The tile viewer says "Reached destination".

### 5.9 Favorites (`ObjectTracker.cs:655-976`)
- **Storage**: `Dictionary<saveFileName, Dictionary<locationName|festivalName, Dictionary<int slot, (string? name, string? category)>>>` serialised to `assets/TileData/favorites.json`. The `""` save key holds the default set, which is copied into new saves.
- A coordinate favorite is stored as `("x, y", "coordinates")` and parsed back with `StringToVector2`.
- **Slot number** = `key (1..10) + FavoriteStack * 10`. `FavoriteStack` (≥0) is changed with Alt+- / Alt+= and speaks "Favorite stack N". It resets to 0 on warp.
- **Tap grammar** (`HandleFavorite` 737-878). `lastPressTimer` is 500 ms, `AutoReset=false`, and resets the count when it elapses.
  - 1 tap: `"Favorite N is {obj} ({cat})"`, or `"Favorite N is unset"`.
  - 2 taps, slot set: `navigateToFavorite = N; navigationTimer.Start()` (500 ms). When it fires: `SetFromFavorites(N)` then `MoveToCurrentlySelectedObject()`. The delay lets a 3rd tap cancel.
  - 2 taps, slot unset: save the current selection (or the facing tile's coordinates when `SaveCoordinatesToggle` is on) and speak `"Saving {obj} ({cat}) to {location} favorite N"`. With no selection, it says "No destination selected".
  - 3+ taps: stop the pending navigation, delete the slot, and speak `"{location} favorite N cleared"`.
  - Alt+~: toggle coordinate-saving mode ("Save coordinates: Enabled").
  - Alt+Backspace: 1 tap = set this save's favorites as the defaults, 2 taps = clear the defaults.
- Saving by object stores the **group name and category**, not a position. Travel re-resolves the nearest instance of that name at travel time, which is robust to objects moving.
- Bug: `GetFromFavorites` tests `!TryGetValue(...) || _saveFileFavorites != null`, which is always true. It reloads the defaults over the save's favorites on every read. Don't port it.

---

## 6. Grid movement (`Features/GridMovement.cs`)

### 6.1 Constants and state
```csharp
private const int TimerInterval = 1000;              // used as warp watchdog
private const int SpeedMinimum = 2000;               // ms numerator at 0 % speed
private const int SpeedMaximum = 1040;               // ms numerator at 100 % speed
private readonly int tilesPerStep = Config.GridMovementTilesPerStep;  // footstep every N tiles (default 1)
public bool is_warping, is_moving;
readonly Timer timer;                                // re-arms is_moving=false
private static int? LastGridMovementDirection; private static InputButton? LastGridMovementButtonPressed;
directionVectors = { 0:(0,-1), 1:(1,0), 2:(0,1), 3:(-1,0) };   // up, right, down, left
```
Config: `GridMovementActive=true`, `ToggleGridMovementKey="I"` (speaks "Grid movement status: Active/Inactive"), `GridMovementOverrideKey="LeftControl"` (while held, normal free movement), `GridMovementSpeedPercent=100` (clamped 0..120), `GridMovementTilesPerStep=1`, `GridMovementDelayAfterFirstStep=300`.

### 6.2 Press handling (`OnButtonPressed` 88-149)
- If a menu is open, the key passes through.
- If `is_warping`, the key is suppressed.
- If the player can't move, the key is consumed (returns true).
- If LeftCtrl is held or the feature is off, the key passes through.
- If the key is the game's move-up/right/down/left key (or a D-pad direction):
  - `timer.Interval = GridMovementDelayAfterFirstStep` (300 ms) if the timer isn't running. Otherwise `is_moving = false; timer.Stop()`, which allows an immediate re-step on a new press.
  - Then `HandleGridMovement(direction, key)` and **suppress the key**, so the game never sees the real movement.

### 6.3 Held repeat (`Update` 62-86)
If the last grid key is still down, not moving, no menu, and no override:
```csharp
timer.Interval = (SpeedMinimum - (SpeedMinimum - SpeedMaximum) * (Config.GridMovementSpeedPercent / 100d)) / player.getMovementSpeed();
HandleGridMovement(LastGridMovementDirection.Value, LastGridMovementButtonPressed.Value);
```
At 100 %: 1040 / movementSpeed. With SDV's base farmer speed of about 5, that's ~208 ms per tile. At 0 %: 2000/5 = 400 ms.

### 6.4 One step (`HandleGridMovement` 183-230, `HandlePlayerDirection` 232-242, `HandlePlayerMovement` 244-258)
```csharp
if (is_warping || is_moving || Game1.IsChatting || !player.CanMove || (event && !canMoveAfterDialogue)) return;
if (HandlePlayerDirection(direction)) return;      // not facing that way: faceDirection(dir); playSound("dwop"); is_moving=true; timer.Start(); => TURN ONLY
is_moving = true; timer.Start();
Vector2 tileLocation = player.Tile + directionVectors[direction];
if (TileInfo.IsCollidingAtTile(Game1.currentLocation, CurrentPlayer.FacingTile)) return;   // blocked: no move, no extra sound
                                                                                            // (the 100 ms ReadTile poll already played "colliding" when the facing tile became this one)
Warp warp = location.isCollidingWithWarpOrDoor(tileRect, Game1.player);
if (warp != null) HandleWarpInteraction(warp, location, tileLocation);
else HandlePlayerMovement(tileLocation, direction);
CenterPlayer();                                    // snap pixel position to tile grid

private void HandlePlayerMovement(Vector2 tileLocation, int direction) {
    PathFindController pathfinder = new(player, location, tileLocation.ToPoint(), direction);
    if (pathfinder.pathToEndPoint != null) {       // reachability sanity check
        player.Position = tileLocation * Game1.tileSize;           // TELEPORT one tile
        if (++StepCounter % tilesPerStep == 0) location.playTerrainSound(tileLocation);   // grass/stone/wood… footstep
        CenterPlayer();
    }
}
```
Doors and warps (`HandleWarpInteraction` 260-320):
- If the target is a **door** (`GetDoorAtTile(..., ignoreWarps: true)` or a dynamic tile in the `Doors` category), it calls `Game1.pressActionButton(...)`. The game's own door logic runs, so locked doors and shop hours are respected.
- Otherwise, for a plain **warp**:
  - It handles the festival out-of-bounds case.
  - It tries `location.checkAction(tile)`. If that succeeds, it stops the timer.
  - Otherwise it calls `timer.Interval = 1000; Game1.playSound("doorOpen"); Game1.player.warpFarmer(warp); is_warping = true;`.
- `OnPlayerWarped` → `HandleFinishedWarping()` plays `doorClose`, re-enables `canMove` and clears flags. If no warp event comes within 1000 ms, the watchdog clears `is_warping` and logs "Failed to walk through entrance".

The design points to keep for AC:
- A turn is a separate action with its own sound. The first press only turns.
- A blocked step does nothing, and the feedback is the collision earcon.
- Every successful step plays a footstep matched to the terrain.
- Doors use the normal interaction path.
- There's a configurable speed, an initial delay and an override modifier.

---

## 7. Radar (`Features/Radar.cs`, experimental, `Radar=false` by default)

### 7.1 Scheduling and area
```csharp
public Radar() { Delay = 3000; Range = 5; Exclusions = ["stone","weed","twig","coloured stone","ice crystal","clay stone",
    "fossil stone","street lamp","crop","tree","flooring","water","debris","grass","decoration","bridge","other"]; }
public override void Update(...) {
    if (!Context.IsPlayerFree) return;
    if (!IsRunning && Config.Radar) { IsRunning = true; Run(); await Task.Delay(Delay); IsRunning = false; }
}
// Run(): SearchNearbyTiles(player.Tile, Range): 4-neighbour BFS limited to |dx|<=Range && |dy|<=Range (a square, 11x11 at R=5)
```
Commands (`RadarCommands.cs`):
- `radar` toggles the feature.
- `rdelay <ms>` sets the delay. It warns if < 1000 but still sets the value.
- `rrange <n>` sets the range. It warns if outside 2..10 but still sets the value.
- `rstereo`, `rfocus` toggle stereo and focus mode.
- `readd/reremove/relist/reclear/recount` manage exclusions. `rfadd/rfremove/rflist/rfclear/rfcount` manage the focus list.
- `rdebug` toggles debugging.

### 7.2 Per-tile decision (`CheckTileAndPlaySound` 263-306, `PlaySoundAt` 308-386)
- Objects are named with `GetObjectAtTile`. Furniture is de-duplicated, so multi-tile furniture plays once. Everything else uses `GetNameWithCategoryAtTile`.
- **The faced tile is skipped**, because the tile reader already speaks it.
- In **normal mode**, a tile is skipped if its category, full name or **any word of its name** is in `Exclusions`. In **focus mode** (`rfocus`), it plays only if one of those is in `Focus` (the exclusions are stashed while focus mode is on).
- Direction quadrant by dominant axis (ties favour top/right):
```csharp
int dx = ox - px, dy = oy - py;
if (dy < 0 && (Math.Abs(dy) >= Math.Abs(dx)))      localSound(GetSoundName(category, "top"), position);
else if (dx > 0 && (Math.Abs(dx) >= Math.Abs(dy))) localSound(GetSoundName(category, "right"), position);
else if (dx < 0 && (Math.Abs(dx) > Math.Abs(dy)))  localSound(GetSoundName(category, "left"), position);
else if (dy > 0 && (Math.Abs(dy) > Math.Abs(dx)))  localSound(GetSoundName(category, "bottom"), position);
```
- Sound name: `"{npc|obj}{_mono if !RadarStereoSound}_{top|right|left|bottom}"`. `npc` is used for Farmers, Animals and NPCs (which include monsters); everything else uses `obj`.
- Playback is `GameLocation.localSound(name, tilePosition)` → `SoundsHelper.PlayLocal(...)`. I found `GetVolumeForDistance`, `ShouldPlayLocal` and `MaxDistanceFromScreen` symbols in `ref/Stardew Valley.dll`: SDV attenuates by distance and culls far sounds, but it does **not** pan. The panning lives in the WAV files (§8).
- **All matching tiles fire in the same frame**, so a busy area gives an overlapping burst. That's one reason the feature is "not recommended". The custom cue definitions for these "Footstep"-type sounds have no instance limit.

### 7.3 What to learn from it
- Dedicated per-direction sounds are crude. Real stereo panning plus a pitch cue for vertical position (which `pc_access_beacon` already does) is better.
- The category split (characters vs objects) is the most useful dimension. Different timbres work well for it.
- Exclusion and focus lists by word are a good, simple UX for "beacon only villagers" or "beacon only fossils".

---

## 8. Sound assets (`stardew-access/assets/sounds`)

Registered in `CustomSoundEffects.cs`:
- `TYPE.Sound` goes to audio category "Sound" with `instanceLimit=1, ReplaceOldest`.
- `TYPE.Footstep` goes to category "Footsteps" with no limit.

I measured the channel balance and approximate pitch with Python.

| File | Format | Measured | Type | Purpose / where played |
|---|---|---|---|---|
| `colliding.wav` | 2ch 44.1 kHz 16-bit, 0.27 s | centred (L=R) | Sound | **Bump**: facing tile changed to a blocked tile (`ReadTile.Run`). |
| `invalid-selection.wav` | 2ch 24 kHz, 0.32 s | centred | Sound | Invalid menu action (menus). |
| `drop_item.wav` | 2ch 44.1 kHz, 1.11 s | slightly left-heavy | Sound | Item dropped (menus/inventory). |
| `youve_got_mail.wav` | 2ch 44.1 kHz, 1.05 s | centred | Sound | Entering the farm while the mailbox has mail (`ModEntry.OnOneSecondUpdateTicked`, once per day). |
| `bobber_progress.wav` | 1ch 16 kHz, 0.58 s | — | Sound | Fishing minigame progress; Konami easter egg. |
| `npc_left.wav` | 2ch 44.1 kHz **24-bit**, 1.42 s | **L only** (R silent) | Footstep | Radar: character to the west. f0 ≈ 865 Hz. |
| `npc_right.wav` | 24-bit, 1.23 s | **R only** | Footstep | Radar: character east. ≈ 817 Hz. |
| `npc_top.wav` | 24-bit, 1.21 s | centred | Footstep | Radar: character north. ≈ 723 Hz. |
| `npc_bottom.wav` | 24-bit, 1.14 s | centred | Footstep | Radar: character south. ≈ 630 Hz (lower than top). |
| `obj_left.wav` | 24-bit, 1.32 s | **L only** | Footstep | Radar: object west. ≈ 1131 Hz. |
| `obj_right.wav` | 24-bit, 1.11 s | **R only** | Footstep | Radar: object east. |
| `obj_top.wav` | 24-bit, 1.14 s | centred | Footstep | Radar: object north. ≈ 2000 Hz. |
| `obj_bottom.wav` | 24-bit, 1.20 s | centred | Footstep | Radar: object south. ≈ 1190 Hz. |
| `npc_mono_{top,right,left,bottom}.wav` | 2ch 8 kHz 16-bit, 0.14–0.42 s, dual-mono | centred | Footstep | Radar with `RadarStereoSound=false`. Direction is encoded only by tone/length (~615–890 Hz). |
| `obj_mono_{top,right,left,bottom}.wav` | 2ch 8 kHz, 0.11–0.32 s, dual-mono | centred | Footstep | Same for objects (~570–1330 Hz). |

The pattern in the stereo set:
- **Characters sound lower** than objects.
- **North (top) is higher-pitched than south (bottom)**.
- **East and west are hard-panned**.

The existing `pc_access_beacon()` (`pc/src/pc_access_audio.c:260-282`) already implements the same idea continuously: pan = dx/max(dist,3), `pitch = 1 + 0.25·(−dz/dist)` (north higher), `muffle 0.6` when south, `vol = 0.55/(1+0.08·dist)`.

Game SFX that SDA reuses: `dwop` (grid turn), `doorOpen` and `doorClose` (grid warps), terrain footsteps via `playTerrainSound`/`checkForFootstep` (grid steps, auto-walk). The AC equivalents are the game's own SE (footsteps exist natively) plus `pc_access_cue()` earcons: `WALL, STEP, WATER, EDGE, MENU_WRAP, ARRIVED, FAIL, ALERT, TOGGLE_ON/OFF`.

---

## 9. Wall, obstacle and hazard feedback in SDA (complete list)

1. **Facing a blocked tile**: `colliding.wav` once, when the facing tile changes to one where `IsCollidingAtTile` is true (`ReadTile.cs:176-179`). That covers turning to face a wall, or walking until the next tile is blocked.
2. **Walking into a wall**: footsteps are muted. `Patches/MiscPatches/SoundsHelperPatch.cs:22-44` prefixes `SoundsHelper.PlayLocal`:
```csharp
if (!Context.IsPlayerFree) return true;
if (!Game1.player.isMoving()) return true;
if (cueName is "grassyStep" or "sandyStep" or "snowyStep" or "stoneStep" or "thudStep" or "woodyStep"
        && TileInfo.IsCollidingAtTile(Game1.currentLocation, CurrentPlayer.FacingTile))
    return false;          // swallow the footstep => silence tells you you're pushing against something
```
3. **Grid movement**: a turn plays `dwop`. A blocked step is silent apart from the colliding sound from #1. A successful step plays the terrain footstep.
4. **Tile viewer**: `"blocked"` vs `"empty"` names (§3.3). Off-map moves are silently refused.
5. **Water**: named "Water" (category `water`) only when impassable. You hear "Water" when you face the shore. The fishing guide relies on this ("Find a spot facing water"). There's no special water sound.
6. **Doors and warps**: named "{Target} Entrance" / "{Name} Door" by the tile reader. Grid movement plays `doorOpen` and `doorClose`.
7. **No cliff, edge or ledge cues.** SDV has no fall hazards.
8. **Status warnings** (`Features/Warnings.cs`): health or stamina crossing 50/25/10 %, and time passing midnight or 1 AM. Each is spoken with interrupt, and the tile reader is paused for 2.5 s.
9. **Auto-walk stall**: "Target unreachable, re-trying..." after a stall of more than 500 ms (detected on the 1 s check), up to 5 times.

---

## 10. Location and map narration in SDA

- **Location change** (`Features/GameStateNarrator.cs:~92-115`): every tick while free, it compares the `Game1.currentLocation` reference with the previous one. On change it speaks `"{name} Entered"` with interrupt (`feature-speak_location_name = {$location_name} Entered`). Farm buildings use the internal `Name`; everything else uses `DisplayName`.
- **Keys** (`PlayerTriggered.cs:72-91`):
  - `LeftAlt+K` speaks the location name.
  - `K` speaks the position: `"X: {x}, Y: {y}"`, or `"{x}, {y}"` with `VerboseCoordinates=false`.
  - `Q` speaks time and season: "Time is {t} and it is {day} {date} of {season}".
  - `H` speaks health and stamina. `R` speaks money.
- **Held-item change**: `"{item} Selected"`.
- **HUD messages**: read with a duplicate-suppression window (`HudDuplicateMessageTimeout` 5000 ms; digits are normalised away when comparing). The last 9 are buffered.
- **Mail**: once per day, when on the farm with mail in the mailbox, it plays `youve_got_mail.wav` (or speaks "You've got mail!").
- There's no description of what's around you when you enter. The object tracker plays that role.

---

## 11. Quirks and bugs in SDA (don't port these)

1. `ObjectTracker.Tick`: `updateActions[0]` (debris count) never runs (§5.7).
2. `Pathfinder.CheckPathingTimer_Elapsed`: the "forcibly stopped" branch is unreachable. After 5 retries it just keeps walking or idling (§5.8).
3. `ReadCurrentlySelectedObject`: when `SelectedCoordinates != null`, the tokens are built but **nothing is spoken**, because the `Say` sits in the `else` branch.
4. `FacePlayerToTargetTile(lastTargetedTile)` faces the destination tile, not the object, and ignores diagonals.
5. `GetFromFavorites` reloads the defaults over the per-save favorites on every call.
6. `GetClosestNavigableTile` compares a Euclidean distance against a path length.
7. `TTStardewAccess.ignored_categories = ["animal"]` is compared against translated plural category strings, so it does nothing.
8. Tile viewer off-map and off-screen moves give no feedback.
9. Radar plays everything in one burst every 3 s, and the faced tile is never pinged.
10. `rdelay`/`rrange` "validate" but still apply out-of-range values.
11. Proximity-sort auto-refresh **moves the user's focus** whenever object counts change. That's disorienting.

---

## 12. Proposed C designs for Animal Crossing

Key AC facts are summarised from `world-grid.md` and `player.md`. Verify the details there.

- Unit = 40×40 world units. Acre = 16×16 units. The outdoor field is 7×10 blocks. The town is bx 1..5 × bz 1..6, labelled `"QABCDEF"[bz]` + `'0'+bx` (`src/game/m_notice.c:261-279`), for example "C-3".
- Global unit: `ux = (int)(x/40)`, `uz = (int)(z/40)` (`mFI_POS2UT`). Outdoors that's 112 × 160 units. Indoors each room is one 16×16-unit block.
- Yaw (`s16`): `0` = south (+Z), `0x4000` = east, `0x8000` = north, `0xC000` = west (verified at `src/game/m_player_common.c_inc:2209-2237`).
- The camera looks north (yaw 0x8000). **The PC C-stick, which is on the arrow keys by default, rotates the camera ±16°.** Screen-up is therefore almost always north.
- The FG item layer is one `u16` per unit (`mFI_UtNum2UtFG`). The buried flag is separate (`mFI_UtNum2DepositGet`). Collision is a `u32` per unit with 5 heights + attribute (`mFI_UtNum2UtCol`), and it's available **for all blocks** (`g_fdinfo->block_info[n].bg_info.collision`).
- Doors: outdoor door units are FG `DOOR_START..`/`EXIT_DOOR` warp names (`NAME_TYPE_WARP`, 0x4000-0x40FF). Indoor exits come from `play->door_info` (`Door_info_c` at `GAME_PLAY` +0x2000).
- Player: `GET_PLAYER_ACTOR_NOW()`. `actor_class.world.position`, `shape_info.rotation.y`, `bg_collision_check.result.hit_wall` (`mCoBG_HIT_WALL_FRONT` = 1<<1), `.is_in_water`, `.unit_attribute`. The game also computes `p->forward_ut_pos` / `p->item_in_front`.
- PC default `borderless_acres = 1`: walking between acres is continuous, with no "wade" scroll demo.
- Default keyboard bindings (`pc/src/pc_keybindings.c`): Space=A, LShift=B, X, Y, Enter=Start, Z, Q=L, E=R, **WASD=stick**, **arrows=C-stick**, **IJKL=D-pad**. Esc opens the pause menu (`pc_main.c:189`) and F3 is taken.

### 12.1 Module layout

```
pc/src/pc_access_world.c    unit model: classify + name a unit, facing unit, terrain words, acre labels
pc/src/pc_access_nav.c      walkability grid, A*, Dijkstra flood, path follower (stick injection), step mode
pc/src/pc_access_reader.c   auto/manual tile reader, wall/water/edge cues, location narration
pc/src/pc_access_cursor.c   tile viewer cursor
pc/src/pc_access_tracker.c  object tracker, favorites/markers, target beacon
pc/src/pc_access_radar.c    periodic radar sweep
pc/include/pc_access_world.h shared types
```
One per-frame entry point, called from the a11y frame hook (`world-grid.md` §6.1 suggests right after `Game_play_move` in `play_main`, `src/game/m_play.c:~892`):
```c
void pc_access_world_frame(GAME_PLAY* play) {
    if (!acc_world_ready()) { acc_nav_cancel(ACC_CANCEL_SILENT); return; }
    acc_location_update(play);    /* scene / acre change narration           (§12.10) */
    acc_nav_update(play);         /* path follower + step mode               (§12.4, §12.5) */
    acc_reader_update(play);      /* facing-unit auto read, bump/water/edge  (§12.2, §12.9) */
    acc_cursor_update(play);      /* resets cursor offset on move/turn       (§12.6) */
    acc_tracker_update(play);     /* change detection, target beacon         (§12.7) */
    acc_radar_update(play);       /* periodic sweep                          (§12.8) */
}
```
Keyboard handling sits in the a11y key layer (`pc_keybindings` / the SDL event loop). Keys the layer consumes must be filtered out of `PADRead()` so the game doesn't also act on them (`player.md` §11).

### 12.2 Shared types and unit description

```c
typedef enum {
    ACC_CAT_VILLAGER, ACC_CAT_SPECIAL_NPC, ACC_CAT_BUILDING, ACC_CAT_DOOR, ACC_CAT_ITEM,
    ACC_CAT_FRUIT_TREE, ACC_CAT_TREE, ACC_CAT_FLOWER, ACC_CAT_WEED, ACC_CAT_ROCK, ACC_CAT_SIGN,
    ACC_CAT_HOLE, ACC_CAT_BURIED, ACC_CAT_FURNITURE, ACC_CAT_CREATURE, ACC_CAT_WATER,
    ACC_CAT_LANDMARK /* bridge, slope, waterfall, dock, well */, ACC_CAT_MARKER, ACC_CAT_OTHER,
    ACC_CAT_COUNT
} AccCategory;
static const char* const acc_cat_name[ACC_CAT_COUNT] = { "villagers", "visitors", "buildings", "doors",
    "items", "fruit trees", "trees", "flowers", "weeds", "rocks", "signs", "holes", "buried", "furniture",
    "creatures", "water", "landmarks", "markers", "other" };

typedef struct {
    char        name[96];   /* UTF-8, already human readable */
    AccCategory cat;
    u8          blocking;   /* unit itself is not standable                 */
    u8          is_door;    /* walking onto it changes scene                */
    s16         ux, uz;     /* global unit                                   */
    ACTOR*      actor;      /* NPC / creature actor if any (may be NULL)    */
} AccUnitInfo;

/* less_info = scanner mode (like SDA lessInfo): no volatile detail, multi-unit things only at anchor */
int acc_describe_unit(GAME_PLAY* play, int ux, int uz, int less_info, AccUnitInfo* out);
```
Priority chain (a direct port of SDA §3.3):
1. Player's own unit (cursor only): prefix "you,".
2. **Actors on that unit**: villagers and special NPCs (`play->actor_info.list[ACTOR_PART_NPC]`, matched by `mFI_POS2UT(world.position)`), then creatures (insects and fish are their own actors; see `actors.md`).
3. **Doors**: FG `ITEM_NAME_GET_TYPE(it) == NAME_TYPE_WARP`. Name them by owner or structure ("Nook's Cranny door", "Tom's house door", "exit", "upstairs") (`world-grid.md` §5.4, §2.6).
4. **Structures**: `STRUCTURE_START`, NPC house range, `DUMMY_*` footprint units. Name them "Post office", "Bob's house", "Your house", "mailbox".
5. **Static POIs for fixed scenes** (the analogue of SDA's tiles.json): a C table keyed by `SCENE_*` + unit. Examples: Nook's counter, Blathers' desk, museum rooms' exhibits, the post office counter, the Able Sisters' design board.
6. **FG item**: `mIN_copy_name_str` for ITEM1/furniture/signboards, plus our own table for scenery (`world-grid.md` §2.4, §6.6). Add state words: "with fruit", "with bees", "money rock".
7. **Buried** (deposit bit): "buried object" (crack). Only report it if the game shows the crack.
8. **Terrain words**, used only if nothing else matched and the unit is notable: water kinds (river, pond, sea, waterfall), bridge, slope, sand, wooden floor. Plain grass gives silence, like SDV's empty tiles.

Facing unit (4-way, like SDA, to keep chatter down; 8-way optional):
```c
static void acc_facing_unit(const ACTOR* pl, int* fux, int* fuz) {
    static const int dx4[4] = { 0, 1, 0, -1 }, dz4[4] = { 1, 0, -1, 0 };   /* S, E, N, W */
    int dir4 = ((u16)(pl->shape_info.rotation.y + 0x2000)) >> 14;
    int ux = mFI_POS2UT(pl->world.position.x), uz = mFI_POS2UT(pl->world.position.z);
    *fux = ux + dx4[dir4]; *fuz = uz + dz4[dir4];
}
```

### 12.3 Auto tile reader with AC dedup (port of §3.2)

```c
typedef struct { s16 fux, fuz; u32 name_hash; u8 valid; } AccReaderState;
static AccReaderState s_rd;
static u32 s_reader_mute_until_ms;

static void acc_reader_update(GAME_PLAY* play) {
    ACTOR* pl = GET_PLAYER_ACTOR_NOW_ACTOR();
    int fux, fuz; AccUnitInfo info; u32 h;
    if (acc_nav_is_walking() || SDL_GetTicks() < s_reader_mute_until_ms) return;  /* SDA pauses ReadTile during auto-walk */
    acc_facing_unit(pl, &fux, &fuz);
    int tile_changed = !s_rd.valid || fux != s_rd.fux || fuz != s_rd.fuz;
    int has = acc_describe_unit(play, fux, fuz, 0, &info);
    h = has ? acc_hash(info.name) : 0;
    if (tile_changed) {
        /* bump earcon on *becoming* faced to an impassable edge/unit (SDA colliding.wav) */
        int ux = mFI_POS2UT(pl->world.position.x), uz = mFI_POS2UT(pl->world.position.z);
        if (!acc_can_step(ux, uz, fux - ux, fuz - uz)) acc_obstacle_cue(ux, uz, fux, fuz);  /* §12.9 */
    }
    if (has && (tile_changed || h != s_rd.name_hash))
        pc_access_speak(info.name, 1);                 /* name only, interrupt */
    s_rd.fux = (s16)fux; s_rd.fuz = (s16)fuz; s_rd.name_hash = h; s_rd.valid = 1;
}
```
- This polls every frame. Dedup on (unit, name) is enough, and there's no need for SDA's 100 ms throttle. Add a 100 ms minimum between auto speeches so fast turning doesn't produce stutter.
- Manual keys:
  - "Read facing unit" speaks `"{name}, {category}"` + `"; {terrain}"` + `"; buried object"` + `"; upper level"` (`mCoBG_GetLayer`).
  - "Read standing unit" does the same for the player's own unit, and always speaks something, for example `"grass, acre C-3"`.
- AC-specific addition (optional, default on): when the **standing** unit's terrain class changes (onto a bridge, sand, slope, wooden floor, or entering an acre), say the terrain word without interrupting. SDV doesn't need this, but AC has no other way to perceive it.

### 12.4 Walkability grid and pathfinding (replaces SDV's `PathFindController`)

**Edge rules**: use `world-grid.md` §6.4 as-is (`acc_ut`, `acc_unit_blocked`, `acc_forbid`, `acc_can_step`). Heights must match on the shared edge, attribute walls (bridge rails, cliff tops, banks) are respected, water and FG columns (trees, rocks, signs, holes, mailboxes, fences) block, and diagonals are allowed only if both L-paths are legal. To cross-check suspicious edges, the game itself uses `mCoBG_VirtualBGCheck(NULL,&bg,&a,&b,0,FALSE,TRUE,10.0f,-20.0f,1,1,0)` and tests `hit_wall || hit_attribute_wall` (`src/game/m_tag_ovl.c:2593-2606`). That makes a cheap "verify this edge with the real collision code" fallback.

**Grid encoding**:
```c
#define ACC_GRID_W 112   /* 7 blocks * 16 */
#define ACC_GRID_H 160   /* 10 blocks * 16; indoors only 16x16 used */
typedef struct {
    u8  edge[ACC_GRID_H][ACC_GRID_W];   /* bit0..3 N/E/S/W passable, bit4..7 NE/SE/SW/NW, 0xFF = not computed */
    u8  dyn_block[ACC_GRID_H][ACC_GRID_W];  /* temporary blocks (NPC standing there) with frame expiry, see follower */
    int w, h, scene_no;
    u32 fg_stamp;                       /* invalidate on FG change (mFI_FGisUpDate / snapshot hash of nearby acres) */
} AccGrid;
static AccGrid g_grid;                  /* ~36 KB, static, no malloc */
```
- Compute edges lazily, the first time A* expands a node, and cache them.
- Invalidate a whole acre when its FG snapshot hash changes (`world-grid.md` §6.8), and everything on scene change.
- Outdoors 112×160 = 17,920 nodes. A* with a binary heap is under a millisecond.

**A\*** (8-connected, octile heuristic, no corner cutting):
```c
typedef struct { u16 node; u16 f; } AccHeapItem;
static AccHeapItem s_heap[ACC_GRID_W * ACC_GRID_H];
static u16 s_g[ACC_GRID_W * ACC_GRID_H], s_parent[ACC_GRID_W * ACC_GRID_H];
static u8  s_state[ACC_GRID_W * ACC_GRID_H];  /* 0 new, 1 open, 2 closed; reset via generation counter in real code */

#define ACC_COST_ORTHO 10
#define ACC_COST_DIAG  14
static const s8 kdx[8] = { 0, 1, 0, -1, 1, 1, -1, -1 }, kdz[8] = { -1, 0, 1, 0, -1, 1, 1, -1 }; /* N E S W NE SE SW NW */

static int acc_h(int ax, int az, int bx, int bz) {
    int dx = abs(ax - bx), dz = abs(az - bz);
    return ACC_COST_ORTHO * (dx + dz) + (ACC_COST_DIAG - 2 * ACC_COST_ORTHO) * (dx < dz ? dx : dz);
}

/* goal_mask: accept any node for which is_goal(node) returns true (lets us target "any neighbour of object") */
int acc_astar(int sx, int sz, int (*is_goal)(int x, int z, void* u), void* u, int hx, int hz,
              u16* out_path, int max_len);
/* extra terrain costs: +4 for sand/wave (slower to read but fine), +20 for units adjacent to water
   (keeps the blind player off bank edges), +40 for units with dyn_block, slope = normal. */
```
**Targets** (a port of SDA's `GetClosestTilePath` stage rule):
- Stage 1 goals are the 4 orthogonal neighbours of the object unit that are standable and whose edge **into the object** isn't a hard wall. That way the player can face and use the object. For a tree that means a neighbour from which it can be shaken.
- If none is reachable, stage 2 uses the diagonal neighbours.
- Run **one** multi-goal A* with an admissible heuristic (the minimum over goals, or just Dijkstra), rather than SDA's 4-8 separate searches.
- Doors: the goal is the door unit itself (walking onto it enters). Optionally stop at the doorstep (door unit + 1 south outdoors) when the user asked to "go to" rather than "enter".
- Buildings (non-door units): go to the door.
- Indoors: furniture occupancy blocks units (see `world-grid.md` §5.3). Exits are the WARP units.

**Dijkstra flood for the tracker**: one run from the player per refresh gives `dist[node]` (walking cost) for every unit. Use it for sorting and "unreachable" flags, so there's no per-object search. This improves on SDA's Manhattan BFS ordering.

**Hierarchical option** (only if needed): acre-to-acre exits exist as "gates" (`mRF_BlockTypeDirect2GateData(&count, block_type, mRF_DIRECT_*)` returns `mRF_gate_c {int ut0, ut1}` with the unit index packed as `x = ut & 0xF, z = ut >> 4`; used by `mNpcW_GetNearGate`, `src/game/m_npc_walk.c:655`). A gate graph could plan between acres. With fewer than 18k nodes, flat A* is simpler and enough.

### 12.5 Path follower (replaces `player.controller = PathFindController`)
**Drive the player with injected stick input.** Don't teleport it, and don't use the demo-walk state. This keeps normal collision, footsteps, door entry and acre handling. `player.md` §11 has the injection code and math: filter at the end of `PADRead()` (`pc/src/pc_pad.c:54-175`). The stick angle comes from `stick_angle = world_yaw + 0x4000 − camera_yaw`, and `stick_x = R·cos(stick_angle)`, `stick_y = R·sin(stick_angle)`. R ≥ 61 is full tilt.

`mPlib_request_main_demo_walk_type1(game, goal_x, goal_z, speed, wait_flag)` (`src/game/m_player_lib.c:2339`) walks the player to a point in a straight line. That's usable per waypoint, but it puts the player in `mPlayer_INDEX_DEMO_WALK`, which other systems treat as a cutscene state. Prefer stick injection.

```c
typedef struct {
    u16  path[512]; int len, idx;        /* node = uz*W+ux */
    int  active, goal_kind;              /* reach / enter door / step */
    AccUnitInfo target;                  /* for arrival speech + facing */
    f32  best_dist; u32 last_progress_ms; int retries;
    s8   stick_x, stick_y;               /* consumed by PADRead filter */
} AccFollower;

static void acc_nav_update(GAME_PLAY* play) {
    AccFollower* f = &s_follow;
    ACTOR* pl = GET_PLAYER_ACTOR_NOW_ACTOR();
    if (!f->active) return;
    if (!acc_player_is_free()) { acc_nav_cancel(ACC_CANCEL_SILENT); return; }   /* menu, talk, event */
    if (acc_user_moved_stick()) { acc_nav_cancel(ACC_CANCEL_SPOKEN); return; }   /* "Stopped" */
    /* waypoint selection with look-ahead: skip waypoints while straight-line edge chain is clear */
    xyz_t wp; mFI_UtNum2CenterWpos(&wp, f->path[f->idx] % ACC_GRID_W, f->path[f->idx] / ACC_GRID_W);
    f32 dx = wp.x - pl->world.position.x, dz = wp.z - pl->world.position.z;
    f32 d = sqrtf(dx * dx + dz * dz);
    if (d < 10.0f) {                                         /* within a quarter unit: advance */
        if (++f->idx >= f->len) { acc_nav_arrive(play); return; }
        acc_unit_tick();                                     /* optional soft tick per unit crossed */
        return;
    }
    s16 yaw = (s16)(atan2f(dx, dz) * (32768.0f / 3.14159265f));    /* 0 = +z (south) */
    acc_set_stick_toward_yaw(yaw, d < 30.0f ? 40 : 61);              /* slow down near the last waypoint */
    /* stuck detection (SDA: checkpoint > 500 ms, checked every 1 s, 5 retries) */
    u32 now = SDL_GetTicks();
    if (d < f->best_dist - 2.0f) { f->best_dist = d; f->last_progress_ms = now; }
    else if (now - f->last_progress_ms > 600) acc_nav_replan(play);   /* marks blocking NPC unit in dyn_block, re-runs A* */
}
```
Arrival (`acc_nav_arrive`), the SDA stop action with its bugs fixed:
1. Zero the stick.
2. **Turn to face the object.** Either inject a short low-magnitude tap toward the object's yaw, or set `shape_info.rotation.y`/`world.angle.y` while in WAIT. See `player.md` §11 for the safe method.
3. Play `pc_access_cue(PC_ACCESS_CUE_ARRIVED, 0)`.
4. Speak `"{target name}, in front of you"`, or "Arrived" for coordinate targets.
5. Refresh the tracker without moving focus.

Retry policy:
- Up to 3 replans. On the first, say "Blocked, finding another way".
- After the last, play `PC_ACCESS_CUE_FAIL` and say `"Can't reach {name}"`, naming what's in front: "{villager} is in the way" or "tree in the way".
- Instead of SDA's NPC ghosting (setting `IsInvisible`), mark the unit of any NPC actor within one unit of the next waypoint as `dyn_block` for about 2 s and replan around it.

Cancel rules (as SDA):
- Real stick, D-pad or WASD input cancels and speaks "Stopped".
- A or B cancels silently and passes through. Pressing A to talk or pick up is the natural end.
- Pause, menu, talk, scene change or player-state change cancels silently.
- The tracker "travel" key pressed again cancels and speaks "Stopped".

### 12.6 Tile viewer (cursor) for AC
```c
typedef struct { int active_offset_x, active_offset_z; int locked; int lock_dx, lock_dz;
                 s16 last_pux, last_puz, last_dir4; } AccCursor;
/* cursor unit = locked ? (player_unit + lock_d) : (facing_unit + active_offset) */
```
- Reset `active_offset` to (0,0) when the player's unit or `dir4` changes and not locked (§4.1).
- Lock toggle: `lock_d = facing_offset + active_offset`. Speak "Cursor lock on/off".
- A move steps 1 unit. When held, it repeats every 200 ms (like SDA).
  - Off-grid (`!mFI_UtNumCheck` / `!mFI_BlockCheck`): play `PC_ACCESS_CUE_EDGE` and say "edge of map". SDA was silent here.
  - Crossing into a new acre: append ", acre C-4".
- Speech: `"{name|blocked|empty}, {offset words}"`. The offset words default to relative ("3 north, 2 east"), with optional absolute coordinates ("C-3 7,12"). SDA's format is `"{name}, {x}, {y}"`. Relative words suit blind users of a random town better.
- "Read cursor detail" speaks the full description, including the reachability from the Dijkstra map ("12 steps away" or "unreachable").
- "Walk to cursor" runs A* to the cursor unit. If the cursor unit isn't standable (a tree, for example), use the §12.4 neighbour-goal rule. Speech is `"Moving to …"` / `"Can't get there"` / arrival → `"Reached"` (SDA strings).
- "Cursor to player" resets.
- "Mark cursor": add a user marker (the Tile Info Menu analogue). Prompt for a label with the existing PC typing UI (`pc_typing.h`) or just auto-name it "marker N".

### 12.7 Object tracker for AC
**Sources** (current scene):
- Outdoors:
  - The town FG `Save_Get(fg)[bz-1][bx-1].items[uz&15][ux&15]` + `deposit`, valid even for unloaded acres (`world-grid.md` §6.5).
  - NPC and creature actors from `play->actor_info` (only acres near the player are spawned; label far villagers by their house instead).
  - Doors and structures.
  - Landmarks from collision attributes: one entry per bridge (group the connected 27-35 units), slopes, waterfalls, the dock, the wishing well, the pool. Acre kinds come from `mFI_BkNum2BlockKind`.
- Indoors: furniture (by FG/furniture layer), exits (WARP units + `door_info`), NPCs (shopkeepers), static POIs.
- User markers (§12.7.3).

**Data structure** (fixed-size, no malloc):
```c
#define ACC_TRK_MAX 1024
typedef struct { AccUnitInfo info; u16 dist; u8 reachable; u16 group; } AccTrkObj;
typedef struct { char name[96]; AccCategory cat; u16 first, count; u16 best_dist; } AccTrkGroup;
typedef struct {
    AccTrkObj   obj[ACC_TRK_MAX];    int nobj;
    AccTrkGroup grp[512];            int ngrp;
    u16 cat_first[ACC_CAT_COUNT], cat_count[ACC_CAT_COUNT];   /* groups per category, in display order */
    int sel_cat, sel_grp, sel_inst;  /* indices; persisted by (cat, name) across refreshes */
    int sort_alpha;
} AccTracker;
```
**Ordering**:
- Categories go in a **fixed logical order**: villagers, visitors, buildings, doors, items, fruit trees, creatures, rocks, signs, flowers, trees, weeds, holes, buried, landmarks, water, markers, other. Empty categories are hidden. Alphabetical order is an option. Users memorise a fixed order more easily than translated alphabetical order.
- Groups: by `best_dist` from the Dijkstra map (true walking distance, unreachable last) or alphabetical.
- Instances: by `dist`.
- On refresh, keep the selection by (category, group name) and pick the nearest instance. Unlike SDA's proximity mode, **never jump focus**. If the selected group disappeared, say so: "{name} gone".

**Refresh triggers**:
- Scene change (reset focus, like SDA).
- Any navigation key press (cheap: rebuilding is a scan of at most 30 acres × 256 units plus one Dijkstra).
- FG snapshot hash change near the player, at most once per second.
- Actor list change.
- Optionally an "objects changed" earcon when the count in the selected category changes.

**Speech** (port of §5.5 with AC options; the default style is "relative"):
- Group move: `"{name}"` + `", {n} of them"` when n > 1 + `", end of list"` at the edges (no wrap by default, like SDA `OTWrapLists=false`).
- Category move: `"{category}, {first group}"`.
- Instance move: `"{n} of {count}, {relative words}"`.
- Read (Home equivalent), by style:
  - relative: `"{name}, 5 north, 3 west"`, plus `", 12 steps"` if the walking distance is notably longer than straight-line. Outside the current acre, append `", acre B-2"`.
  - compass (SDA): `"{name}, northwest, 6"` (`acc_dir8_name`, rounded Euclidean in units).
  - absolute (End equivalent): `"{name}, acre B-2, unit 7 11; you are acre C-3, unit 2 4"`.
- Unreachable: append `", no path"`.

Keys (proposal; avoids WASD, arrows, IJKL, Space, LShift, X, Y, Z, Q, E, Enter, Esc, F3):

| Key | Action |
|---|---|
| PgUp / PgDn | previous/next group |
| Ctrl+PgUp / Ctrl+PgDn | previous/next category |
| Alt+PgUp / Alt+PgDn | previous/next instance. Not Shift, which is B/run. |
| Home | read selected (style setting) |
| End | read absolute coordinates |
| Ctrl+Home | travel to selected (press again to cancel) |
| Ctrl+End | toggle target beacon on the selection |
| ` (grave) | toggle sort walking-distance/alphabetical |
| Backspace | cancel travel |

#### 12.7.3 Favorites / markers
- File: `pc_access_marks.txt` in the save or settings dir. One line per slot:
```
# town|player|scene|slot|kind|ux|uz|category|name
Smalltown|0|SCENE_FG|1|obj|0|0|buildings|Nook's Cranny
Smalltown|0|SCENE_FG|2|coord|53|71|markers|my orchard
```
- Key the file by town name (`mLd_GetLandName()`) + player index + scene number, so one file serves several towns.
- Tap grammar exactly as SDA §5.9: Alt+1..0, a 500 ms multi-tap window, and travel delayed 500 ms for a possible 3rd tap. Alt+- / Alt+= change stack. Alt+` toggles coordinate saving (saves the **standing** unit; SDA used the facing tile).
- An object favorite stores (category, group name) and re-resolves the nearest instance at travel time. A coordinate favorite stores the unit.
- Markers appear as tracker objects in **markers**.

#### 12.7.4 Target beacon (new; better than SDA's radar for wayfinding)
When enabled, ping the selected object every `clamp(300 + 40·dist_units, 400, 1500)` ms with `pc_access_beacon(dx_units, dz_units, base_freq_for_cat, wave_for_cat)`. Use the next path waypoint direction instead of the straight line when a path exists ("follow the beep"). Arriving plays `CUE_ARRIVED` and stops the beacon.

### 12.8 Radar for AC
```c
typedef struct { int enabled; u32 interval_ms; int range; u32 next_ms; u32 cat_mask; } AccRadar;  /* defaults: off, 2500 ms, 7 units, villagers|items|doors|creatures */
static void acc_radar_update(GAME_PLAY* play) {
    /* collect up to 8 nearest hits within the square range (skip faced unit, like SDA), sorted by distance */
    /* play them STAGGERED: delay_ms = i * 90 so they don't overlap (SDA fired all at once) */
    for (int i = 0; i < n; i++) {
        PCAccessTone t = acc_beacon_tone(hit[i].dx, hit[i].dz, acc_cat_freq[hit[i].cat], acc_cat_wave[hit[i].cat]);
        t.delay_ms = i * 90;
        pc_access_audio_play(&t);
    }
}
```
- The timbre map follows SDA's split, characters lower and objects higher:
  - villagers/visitors: sine 440 Hz
  - creatures: triangle 560 Hz
  - items: triangle 880 Hz
  - doors/buildings: square 330 Hz
  - rocks/trees: noise
  - water: low swept sine
- `acc_beacon_tone()` is `pc_access_beacon()` refactored to return the tone instead of playing it. Add `pc_access_beacon_ex(dx, dz, freq, wave, delay_ms)` to `pc_access.h`.
- Exclusions and focus as category bits, toggled from an a11y settings menu instead of console commands.

### 12.9 Obstacle, water and edge feedback for AC
1. **Facing a blocked edge or unit** (SDA colliding.wav) happens in `acc_reader_update` (§12.3). It plays a specific cue by cause:
   - water ahead (`mCoBG_CheckWaterAttribute(attr)` on the faced unit) → `PC_ACCESS_CUE_WATER` + "river"/"pond"/"sea" if unnamed
   - height step up → `PC_ACCESS_CUE_WALL` + "cliff"
   - attribute wall on a bank or cliff top (`acc_forbid`) → `PC_ACCESS_CUE_EDGE` + "ledge"
   - FG column → `PC_ACCESS_CUE_WALL` (the name is spoken anyway)
   - map edge or border acre → `PC_ACCESS_CUE_EDGE` + "edge of town"
2. **Pushing into a wall** (SDA footstep mute). Poll every frame:
```c
const mCoBG_CheckResult_c* r = &pl->bg_collision_check.result;
int pushing = acc_stick_magnitude() > 20 && acc_main_index_is_walk_run_dash();
f32 moved = dist_xz(pl->world.position, pl->last_world_position);
if (pushing && (r->hit_wall & mCoBG_HIT_WALL_FRONT) && moved < 0.5f && now - s_last_bump_ms > 450) {
    pc_access_cue(PC_ACCESS_CUE_WALL, acc_pan_of_wall(pl));   /* pan toward the wall side if HIT_WALL_LEFT/RIGHT */
    s_last_bump_ms = now;
}
```
   (`player.md` §3.3 documents the same rule.) Muting the game's footstep SE while pushing would need a hook in the player sound code, which is optional. The WALL cue already gives the signal.
3. **Entering water** (`r->is_in_water` rising edge: wading at the shore, or falling in) → WATER cue + "in water".
4. **Unit step mode blocked** → WALL/EDGE/WATER cue **and** the blocker's name. SDA only played the bump once, on the facing change, and stayed silent afterwards.
5. **Hazards**: AC has pitfall seeds and holes, which are FG columns that block, and bees and wasps. Holes are named by the reader. "Bee swarm" alerts belong to the creature/event report, using `PC_ACCESS_CUE_ALERT`.

### 12.10 Location narration for AC (port of §10)
```c
typedef struct { int scene_no; int bx, bz; int indoors; } AccLocState;
static void acc_location_update(GAME_PLAY* play) {
    int scene = Save_Get(scene_no);
    if (scene != s_loc.scene_no) {                      /* SDA "{name} Entered", interrupt */
        acc_nav_cancel(ACC_CANCEL_SILENT); acc_tracker_reset_focus();
        pc_access_speakf(1, "%s", acc_scene_name(play, scene));   /* "Nook's Cranny", "Tom's house", "Your house, upstairs" */
        s_loc.scene_no = scene; s_loc.bx = s_loc.bz = -1;
    }
    if (!acc_is_indoors()) {                            /* borderless acres: compare block each frame */
        int bx = mFI_POS2UT(pl->world.position.x) >> 4, bz = mFI_POS2UT(pl->world.position.z) >> 4;
        if (bx != s_loc.bx || bz != s_loc.bz) {
            char feat[64]; acc_acre_features(bx, bz, feat, sizeof feat);   /* "river, bridge", "Nook's Cranny", "beach" */
            pc_access_speakf(0, "Acre %c-%c%s%s", "QABCDEF"[bz], '0' + bx, feat[0] ? ", " : "", feat);  /* queued */
            s_loc.bx = bx; s_loc.bz = bz;
        }
    }
}
```
Keys (proposal):
- `C`: position. Gives `"Acre C-3, 5 east, 12 south"` (unit within the acre), or `"Room, 7, 4"` indoors.
- `Ctrl+C`: location name.
- `V`: "where am I" summary: acre, terrain under you, faced thing, nearest door.

### 12.11 Unit step mode (port of grid movement)
- **Toggle**: `M` (say "Step mode on/off"). **Override**: hold Ctrl for free analog movement.
- While on, WASD presses are **removed from the real stick** in the `PADRead` filter and handled like this:
  1. If `dir4` differs from the requested direction: **turn only**. Use a short low-magnitude stick tap or set the angle (`player.md` §11), and play a soft tick (SDA `dwop`). Optionally announce the newly faced thing through the normal reader.
  2. Else if `!acc_can_step(ux, uz, dx, dz)`: play the obstacle cue by cause + say the blocker name ("rock", "river", "cliff"). No movement.
  3. Else: start the follower with a 1-node path to the adjacent unit centre. On arrival, the native footstep plays, plus an optional `PC_ACCESS_CUE_STEP`. If the target is a door unit, walking onto it enters the building. That matches SDA's "press action on door" result in AC's model.
- **Hold repeat**: the next step starts when the current one arrives, after `step_delay_first = 300 ms` on the first repeat (`GridMovementDelayAfterFirstStep`) and 0 ms afterwards. The walk speed is the stick magnitude (setting: walk 40 / run 61). There are no teleports: setting `world.position` directly would desync the collision and FG systems.
- After each step, centre the player in the unit if the drift is over 6 world units. Do this with a tiny corrective stick pulse, not by writing the position.

### 12.12 Settings to expose (mirrors `ModConfig`)
- `reader_auto` (on), `reader_terrain_changes` (on), `reader_8way` (off)
- `cursor_repeat_ms` (200), `cursor_coords` (relative/absolute)
- `tracker_sort` (distance/alpha), `tracker_wrap` (off), `tracker_style` (relative/compass/absolute), `tracker_category_order` (logical/alpha)
- `beacon_target` (off), `radar_enabled` (off), `radar_interval_ms` (2500), `radar_range` (7), `radar_cat_mask`
- `step_mode` (off), `step_first_delay_ms` (300), `step_speed` (walk)
- `autowalk_retries` (3), `autowalk_run` (off)
- `warn_bump_cooldown_ms` (450)

Store them in the existing settings ini (`pc/src/pc_settings.c`) under an `[access]` section.

### 12.13 Hook summary (all polling unless noted)
| Need | How |
|---|---|
| Per-frame tick | One call from the a11y frame hook (after `Game_play_move` in `play_main`, `src/game/m_play.c:~892`; see `world-grid.md` §6.1). |
| Synthetic movement / key suppression | Filter at the end of `PADRead()` in `pc/src/pc_pad.c` (`player.md` §11). PC-only file, so no `#ifdef` in game code. |
| Facing / position / bumps | `GET_PLAYER_ACTOR_NOW()` fields: `world.position`, `shape_info.rotation.y`, `bg_collision_check.result`, `last_world_position`. |
| Map data | `mFI_UtNum2UtFG`, `mFI_UtNum2DepositGet`, `mFI_UtNum2UtCol`, `mFI_UtNum2BaseHeight`, `mFI_BkNum2BlockKind`, `Save_Get(fg/deposit)`. |
| Doors | FG `NAME_TYPE_WARP` units; `play->door_info`. |
| NPCs / creatures | `play->actor_info.list[ACTOR_PART_NPC]` and the relevant parts (`actors.md`). |
| Scene change | `Save_Get(scene_no)` compare. |
| FG change | Snapshot hash of 3×3 acres, or an optional `#ifdef TARGET_PC` hook in `mFI_UtNumtoFGSet_common`/`mFI_SetFG_common` (`world-grid.md` §6.8). |
| Edge verification (optional) | `mCoBG_VirtualBGCheck` / `mCoBG_LineCheck_RemoveFg` (main thread only; they use a static virtual actor). |

---

## 13. Mapping cheat-sheet SDA → AC

| SDA | AC |
|---|---|
| Tile (64 px) | Unit (40 world units) |
| Location (`GameLocation`) | Scene (`Save_Get(scene_no)`); outdoors subdivided into acres |
| `Game1.player.Tile` | `mFI_POS2UT(pos.x), mFI_POS2UT(pos.z)` |
| `FacingDirection` 0..3 (N,E,S,W) | `dir4 = ((u16)(rot+0x2000))>>14` → 0=S,1=E,2=N,3=W (different order!) |
| `IsCollidingAtTile` | `acc_unit_blocked` + `acc_can_step` (edges matter in AC: cliffs and banks are edge walls) |
| `PathFindController` | own A* (`acc_astar`) + stick-injection follower |
| `player.controller = …` | follower state + `PADRead` filter |
| `playTerrainSound` | native AC footsteps (automatic while walking) + optional `PC_ACCESS_CUE_STEP` |
| `colliding.wav` | `PC_ACCESS_CUE_WALL` / `EDGE` / `WATER` |
| `localSound(npc_left…)` | `pc_access_beacon(dx, dz, freq, wave)` |
| `Warp` / doors | FG `NAME_TYPE_WARP` units, `door_info` |
| `tiles.json` static tiles | C table of fixed-scene POIs (shops, museum, post office) + user markers file |
| `favorites.json` | `pc_access_marks.txt` keyed by town / player / scene |
| `Context.IsPlayerFree` | gameplay scene + no submenu/message + free main index (WAIT/WALK/RUN/DASH/TURN_DASH) |
| `"{Location} Entered"` | scene name on scene change, `"Acre C-3"` on acre change |
