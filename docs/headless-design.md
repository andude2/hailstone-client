# Headless client: overview and design

**Status:** this page describes the headless branch as built (`hailstone_headless` and the graphical client's
crew/drive integration). It is the design reference; [the headless client](headless.md) is the operator guide
and [the to-do list](todo.md) tracks what is still open. The two research pages,
[Driving a headless character from the graphical client](research/drive-headless.md) and
[Headless crew: review and the road to full control](research/headless-crew-review.md), record the earlier
milestones and alternatives; where they describe a different control model than this page, this page is the
current one.

## 1. What the headless branch is

`hailstone_headless` is a **second host for Hailstone's game layers**. It runs one EverQuest character through the
same login, `net::GameConnection`, `app::Automation`, movement and MQ/plugin host as `hailstone`, with no window,
Vulkan device, audio device or UI pack. It logs in from the command line or a saved account, enters a zone, loads
the zone only as a `game::CollisionMesh`, runs a fixed-step game loop, and lets compiled plugins, MacroQuest-style
Lua scripts and the native crew mesh drive the character.

Around that host the branch adds three systems:

1. **Crew supervision and box launch** — `hailstone_headless --crew crew.ini` supervises one child process per
   character from the CLI (staggered launches, keyring-backed saved logins, relaunch on link death or crash, no
   console windows on Windows), while the graphical client's `BoxLauncher` can launch and track headless
   `--box-child` workers directly from the login screen or the in-game box picker.
2. **Driving / viewing from the graphical client** — a local authenticated pipe over which a running `hailstone`
   window (either same-window via `/crew` or standalone via `--drive-file`) can *observe*, *interact with*, or
   *control* a headless character, including its plugin ImGui windows, while the headless stays the sole owner of
   the character's live network session.
3. **Crew coordination mesh** — a native actors-mesh publisher (`app::CrewActors`) in both hosts that shares peer
   status/buffs, tasks, inventories and trade requests over `net::actors::Bus` for the `/crew` peer table and crew
   task/inventory/trade windows.

```
Launch topology 1 (CLI supervisor):
  crew.ini ──► hailstone_headless --crew (supervisor)
                   ├─ hailstone_headless --server S --account A [--drive-*]
                   └─ ... one child per member ...

Launch topology 2 (GUI BoxLauncher / login screen):
  hailstone (ClientApp / BoxLauncher)
                   ├─ hailstone_headless --server S --account A --box-child --drive-control --drive-file ...
                   └─ ... one worker per ticked member ...

Each headless worker process:
  LoginClient ─► net::GameConnection (world + zone Sessions, UCS) ◄──► EQEmu server
                     ├─ zone files → assets::Zone → game::CollisionMesh (no scene)
                     ├─ game::mechanics::Character + app::Navigator + app::PlayerMovement
                     ├─ app::Automation (NativePlugins + ScriptHost + hooks + CrewActors)
                     └─ app::DriveObserveServer (local pipe, with --drive-observe or --drive-control)

Graphical viewer / controller (same-window /crew or standalone hailstone --drive-file):
  ClientApp ─► app::DriveClient ─► DriveMirrorSession ─► GameConnection (mirror) ─► renderers / Lua UI
  ImGuiLayer (RemoteState) ◄─► RemoteImGuiFrame / RemoteImGuiTexture / RemoteImGuiInput
```

| Area | Code |
| --- | --- |
| Executable entry | `src/app/headless_main.cpp` |
| Host loop, options, crew supervisor | `src/app/headless_app.cpp`, `src/app/headless_app.h` |
| Drive protocol and headless server | `src/app/drive_observe.cpp`, `src/app/drive_observe.h` |
| Drive client and mirror session | `src/app/drive_client.cpp`, `src/app/drive_client.h` |
| Earlier D3 control lease (dormant; see 4.6) | `src/app/drive_control.cpp`, `src/app/drive_control.h` |
| GUI swap/park/release, resnapshot | `src/app/client_app.cpp`, `src/app/client_app_internal.h`, `src/app/client_app_box.cpp` |
| Parked teleport and motion correction | `src/app/parked_teleport.h` |
| Sky clock sync across crew swaps/resnapshots | `src/app/sky_clock_sync.h` |
| State transfer, action and forward filter types | `src/net/drive_snapshot.h`, `src/net/drive_snapshot.cpp` |
| Connection drive seams | `src/net/game_connection.h`, `src/net/game_connection.cpp` |
| UI-less `/notify` and window actions | `src/app/window_notify_run.cpp`, `src/game/window_notify.h` |
| Local authenticated pipe | `src/platform/local_pipe.h`, `src/platform/local_pipe.cpp` |
| Remote plugin ImGui data model | `src/ui/remote_imgui.h`; GUI side `src/ui/imgui_layer.cpp`; headless side `HeadlessImGui` in `src/app/headless_app.cpp` |
| Native crew mesh | `src/app/crew_actors.cpp`, `src/app/crew_actors.h`, `src/app/lua_ui_crew.cpp` |
| Box-set / login-screen headless launch | `src/app/box_launcher.cpp`, `src/app/client_app_box.cpp`, `src/app/client_app_login.cpp` |
| Tests | `tests/headless_app_test.cpp`, `tests/drive_*.cpp`, `tests/local_pipe_test.cpp`, `tests/mock_drive_*_test.cpp`, `tests/actors_test.cpp`, `tests/zone_change_request_test.cpp` |

`hailstone_headless` links `hailstone_engine`, the same static engine the graphical client uses
(`CMakeLists.txt` target `hailstone_headless`). Nothing in `net/`, `game/`, `assets/`, `plugin/` or `mq/` is a
headless fork; the headless branch adds seams and host code.

## 2. Goals, invariants and non-goals

The branch is built around these rules, and most of the detailed decisions below follow from them.

1. **The process that owns the character owns the session.** The headless host keeps the real SOE UDP `Session`s
   (handshake, crypto, sequence numbers, acks, retries, keepalives) and the UCS chat connection. No socket, key or
   sequence counter moves to another process. Viewers see application packets, never transport state.
2. **Exactly one authority model runs per character.** The headless is always the one `GameConnection` that
   receives server packets and sends authoritative updates. A viewer is a mirror: read-only in observe, typed
   actions in interact, semantic commands plus filtered requests in control. A viewer attaching, crashing or
   closing can never put a second model or a second position update on the wire.
3. **The same rules code runs as in the graphical client.** Movement, collision, zone lines, teleports, spells,
   stats, packet decoding, movement body, navigation and the `Character` sheet are the engine's, not a simplified
   headless variant.
4. **No GPU, window or UI is needed to run.** Zones load only as collision; plugin/script UI never draws unless a
   viewer asks for it; UI-bound plugin and script hooks degrade to honest "unavailable" stubs or emulated state.
5. **Policy and consent are the same as the graphical client.** Server rules, plugin consent, capability checks,
   script folders/config folders and autoload rules go through `Automation`'s policy sync. Headless never answers
   a consent question itself.
6. **The player's game folder is read-only, and nothing is shipped.** The game folder is required for spell/string
   tables, checksums and zone geometry, exactly as for the graphical client.
7. **Everything over a pipe is bounded and validated.** Framing, snapshots, state, actions, input and draw lists
   all go through length-prefixed messages parsed with `core/byte_io.h`; every queue and collection has a bound.
8. **Causal ordering holds across zone boundaries.** Live zone packet taps, `DriveMove`, `DriveAction`, and
   `DriveLocalState` are gated by `zone_generation` (and `inventory_revision` in interact mode), and
   `DriveClient::Impl::pump()` stops at `State`, `Snapshot`, or `SnapshotChunk` boundaries so packets that arrived
   before a state message are always consumed before that state is applied.

Out of scope for the branch: rendering or audio headless; moving live sessions between processes; multiple
simultaneous viewers of one character; running two models of one character; loading MacroQuest's own binary
plugins; seamless same-window switching without the `CharacterView` refactor (section 6).

## 3. Host structure

### 3.1 Startup

```
parse_headless_args
  └─ if --crew: run_crew  (supervisor; see 4.5)
  └─ else: run_headless   (one character)
        ├─ use --data-dir (shared plugins/configs/profiles) and check data_dir_problem
        ├─ if --server/--account: resolve saved profile/account, load keyring password, character/world defaults
        ├─ require host/user/password/character and --game-dir (or EQ_GAME_DIR)
        ├─ open per-character log  logs/headless-<character>.log
        ├─ optional --box-child status reporter (box lock, state, 500 ms quit polling)
        ├─ GameDir (+ saved server's assets overlay)
        ├─ net::LoginClient → server list → --world pick → play ticket
        ├─ read hailstone.ini (scripts.autoload, actors.network != "off")
        ├─ build AutomationEnv (server name, profile, ability helpers, spell icons, LOS, nav, teleport, ...)
        ├─ always create CPU-only HeadlessImGui context (ini seeded/used only with --drive-observe/--drive-control)
        ├─ Automation (plugins + MQ scripts + hooks + crew mesh + policy) and client slash-command hooks
        ├─ optional DriveObserveServer (only with --drive-observe/--drive-control; --drive-file written at first in-zone)
        ├─ GameConnection (hooks, chat logging, server files, bank snapshot, snapshot journal + zone tap if drive)
        └─ enter fixed-step loop
```

`--exec` and `--exec-zone` lines are queued to run as the player's own commands at the first / every zone-in
(`headless_zone_commands`), with a missing leading `/` restored so a shell cannot turn the line into a say.

### 3.2 The frame loop

The loop is single-threaded for game state (`DriveObserveServer` has its own accept/serve thread; `LocalPipeConnection`
uses a reader thread; the network `Session`s run in the connection's own threads). Its order is deliberate:

1. **Step clock**: `core::StepClock` fixed steps (`step_clock.set_fixed(true)`) from monotonic time; step
   timestamps are handed to `GameConnection::set_game_steps`. A hitch past 250 ms logs a dropped-step warning
   (rate-limited to once per 10 s) because movement then lags wall time.
2. **Connection update**: `conn->update()` decodes packets into world/inventory/spells/loot/merchant/etc. If not
   `in_zone()`, movement placement, human drive hold and `zone_line` state reset, active navigation stops with
   `"Zoning"`, and `observe->clear_pending_input()` discards stale viewer input.
3. **Zone entry**: `take_zone_to_load()` loads `assets::Zone` and builds `CollisionMesh` once per zone short name,
   regrounds the connection, tells `Navigator` (`threads = 2`, `prebuild = true`) and loads/caches the nav mesh
   under `cache/navmesh/<profile>/`. Same-zone instance hops keep geometry and only reset placement.
4. **Place movement body and zone generation**: when in `InZone` and not placed, set running on, place the player
   inside the world regions (falling back to the zone safe point if the server's spawn is outside the world), and
   initialise `PlayerMovement`. When `zone_generation()` advances: set `conn->set_xtarget_auto_haters(true)` (since
   headless has no `ExtendedTargetWindow`, matching RoF2's default), run `headless_zone_commands(options, first_zone)`,
   and on subsequent zones with a viewer attached clear pending input and push a fresh zone snapshot via
   `observe->publish_snapshot()`.
5. **Consume viewer input** (only with a viewer attached): handle attach/detach transitions (flush/reset remote
   ImGui state and trigger full font-atlas send on attach); then apply the latest human steering pose (`DriveMove`,
   control only), then the queued semantic `DriveAction`s (interact/control), then forwarded server-authoritative
   packets (`DriveForwardedPacket`, control only). Movement goes first so reach/range checks in actions see the
   pose the player just took. Every item is checked against the current zone generation and dropped if stale.
6. **Publish to viewer**: when in zone, placed, and matching `zone_gen_seen`, take the `.lock` file and write
   `--drive-file` once; satisfy `observe->needs_snapshot()` with `conn->capture_snapshot()`; at 100 ms (observe)
   or 50 ms (control), and immediately on `inventory().revision()` change or after `apply_drive_action`, send
   `DriveLocalState` (position, heading, velocity, moving, target, inventory when changed, optional UI state, and
   the control status tail: vitals, stand/owner/dead state, auto-attack/fire, running, and `xtarget_slots` when
   their FNV-1a hash changes).
7. **Character sheet**: rebuild `game::mechanics::Character` from profile/inventory/spells/buffs/AA each frame
   (the same `build_sheet_into` the graphical client uses) and call `conn->set_own_hp_items(...)` so movement speed,
   weight and item HP bonuses match.
8. **Automation**: `automation.frame()` pulses compiled plugins, runs MQ script ticks, event dispatch and the
   crew mesh (`CrewActors::tick`). Logs a stall warning if a frame takes ≥ 1 s.
9. **Remote ImGui** (when `observe->viewer_connected()`): up to ~30 Hz (33 ms) or whenever `RemoteImGuiInput`
   arrives, run `HeadlessImGui::render_frame`, which pumps `automation.imgui(false)` and publishes draw lists and
   atlas updates. Logs a stall warning if rendering takes ≥ 1 s.
10. **Heartbeat** every 10 s: frame count, connection state, player presence, zone, loaded plugins, pulse count,
    filled extended targets.
11. **Chat mirror**: `poll_chat()` lines are mirrored to an attached viewer as `DriveChatLine` messages.
12. **State transitions and movement**: character select → `enter_world(character)`; in zone → `conn->smooth(...)`,
    then (when `Clock::now() >= human_drive_until`) for each clock step `Navigator::frame` + `PlayerMovement::update`
    + `ZoneMoveWorld` rules + zone line check (`region_teleport`), logging a 1 Hz `headless nav:` speed comparison
    while walking. A GUI steering pose (`DriveMove{active=true}`) stops `Navigator` and pauses autonomous stepping
    for 450 ms from the last active move.
13. **Status file** once a second (`state= zone= character=`), `--box-child` state updates, 5 ms sleep.

## 4. Decisions and why they work

### 4.1 A separate executable that links the engine, not a flag in `ClientApp`

**Decision.** `hailstone_headless` is its own target linking `hailstone_engine`; `run_headless` constructs
`LoginClient`, `GameConnection`, `Automation`, `Navigator` and `PlayerMovement` directly instead of reusing
`ClientApp`.

**Why.** `ClientApp` is a graphical shell around one character: window, `VkContext`, renderers, UI panels,
input, audio, `GameDir` and the Lua UI layout. A headless mode inside it would have to skip most of it and still
carry its lifetime rules (device loss, window, UI init). A second executable has none of those dependencies,
starts in a few milliseconds of overhead, one process per character, and can be launched, killed or updated
independently. It also forces the boundary to be explicit: whatever the headless needs from the app layer is a
named seam (`AutomationEnv` callbacks, `GameConnection` hooks, `game/window_notify.h`), not a reach into a
graphical member.

**Trade-off.** App-layer glue must be factored so it works without the UI. The branch did this incrementally:
movement, character sheet, ability helpers, `/notify` and single-connection window answers were lifted or
mirrored into UI-independent code (`app/ability_bulk.h`, `app/actions_ui.*`, `app/window_notify_run.cpp`,
`game/window_notify.*`, `UiApi::window_child`), with headless stubs that log once and answer "unavailable" where
no UI exists (`/keypress`, `/face`, opening arbitrary windows).

### 4.2 Collision-only zones

**Decision.** `--game-dir` is required and zones still load from it, but only into `assets::Zone` →
`game::CollisionMesh`: floor height, line of sight, zone-line regions and a nav mesh (`Navigator` with
`threads = 2`, `prebuild = true`, cached under `cache/navmesh/<profile>/`). No zone renderer, actor models,
textures, sky, flora, particles or audio are loaded. `--no-collision` skips geometry entirely (line of sight then
reports unknown).

**Why.** Everything gameplay-facing that reads the zone — line-of-sight spell checks, grounding, `Spawn.LineOfSight`,
floor-based movement, doors/zone lines, `/nav` and `/moveto` — needs collision, not a scene. Loading only
collision makes startup and zoning cheap and lets a machine run many characters without GPU memory or a driver.

**Consequence.** Doors have no models headless (`WorldObjects` is not loaded), so walks pass a closed doorway and
`Navigator`'s door-in-the-way clicks do not fire; a direct door click still goes out when `Navigator` asks. The
headless documents this as a known limit rather than faking door collision.

### 4.3 The movement stack is the graphical client's own

**Decision.** `Navigator`, `PlayerMovement`, `game::mechanics::Character`, `game::zone_lines`,
`game::do_teleport_b`, `game::do_teleport` and `ZoneMoveWorld` are the same implementations the GUI uses, driven
once per fixed game step. The `Character` sheet is rebuilt every frame from profile, inventory, buffs and AA so
sprint/levitate/speed and other stats match the GUI. Server-initiated movement (`OP_RequestClientZoneChange`, a
summon or `#goto`) goes through the same `do_teleport_b` as zone lines, so it moves the body in-zone instead of
sending an unrequested zone change.

In **Control** mode, manual WASD/mouse steering uses a **two-sided hand-off** so camera/movement feel is local
while authority stays headless:

- **Viewer side (`src/app/client_app_player.cpp`, `src/app/client_app.cpp`)**: when manual movement keys,
  autorun, or mouse steering are active, the GUI sets `drive_human_until_ = now + 350 ms`, runs `PlayerMovement`
  locally per fixed step, suppresses its own `zone_line_.update()` (so only the headless crosses zone lines),
  ignores incoming motion updates from `DriveLocalState` (`apply_local_state(..., skip_motion=true)`), and streams
  `DriveMove{active=true, zone_generation}` at ~30 Hz (33 ms). When input stops for 350 ms — or immediately
  before switching/releasing — it sends `DriveMove{active=false}`.
- **Headless side (`src/app/headless_app.cpp`)**: receiving `DriveMove{active=true}` matching `zone_generation`
  stops `Navigator` (`"Player took movement control"`), pauses autonomous `Navigator`+`PlayerMovement` stepping for
  `450 ms` (`human_drive_until` — 100 ms slack over the GUI's 350 ms window to absorb pipe/frame jitter without
  snapping back), places `movement` and `conn` at the viewer pose, and re-checks `zone_line.update()`. Receiving
  `DriveMove{active=false}` clears `human_drive_until` immediately so scripts/navigation can resume.

**Why.** Movement is where a "background bot" would silently diverge from what a player sees in the GUI: run
speed, size/race radius, collision sweep, swimming, lifts, teleport heading and step timing. By driving the same
body per step — not a kinematic follower over the collision mesh — `/nav`, `/moveto`, `/stick`, `/follow`, zone
lines and server teleports behave identically, and fixes to one host benefit both. The step clock's fixed
timestamps keep the connection's timers accurate even if the loop sleeps unevenly.

### 4.4 One automation host, with headless-only seams

**Decision.** The headless constructs the same `app::Automation` with `AutomationEnv`: compiled plugins
(`NativePlugins`), the Lua script host (`ScriptHost`, MQ-style Lua), the hook bus, server policy sync and the
native crew mesh. `env.server_name` returns `ticket.server_name` (`${EverQuest.Server}`), `env.server_profile`
returns the saved profile id or `profile_id_for_world(server_label)` (essential because crew automations scope
broker heartbeats and per-character config folders by server name), `env.script_autoload` and `env.actors_network`
are read from `hailstone.ini`, `env.headless` is `true`, and `env.viewer_connected` tracks the drive server, giving
`${Hailstone.Headless}` and `${Hailstone.ViewerConnected}`. UI-dependent environment callbacks are either
implemented from game state or replaced by log-once stubs.

**Why.** The purpose of the host is to run the same plugins and scripts that run in the GUI. Sharing one
automation layer means permission checks, config/folder layout, event matching, command dispatch and consent
semantics do not fork. Where the GUI's implementation of a callback was entangled with a window, the branch
moved the logic to shared code and made the window optional:

- **UI-less `/notify` and `${Window[...]}`**: `game/window_notify.h` and `app/window_notify_run.cpp` pass the
  window/child/notification action to the connection's state machine for the subset of windows whose handler is a
  connection call (trade accept/cancel including guarded requester/empty-side checks, loot all/done, confirmation
  answers, large dialog, task accept/decline, bank auto/done, tribute/guild tribute toggle, respawn select, raid
  lock/unlock, merchant buy/sell/done/select, quantity accept/slider, alt currency reclaim/create/select, money
  buttons); `${Window[name].Open}` answers from connection state. Others answer "needs the UI" instead of
  pretending.
- **Ability helpers without a UI host**: `env.ability`, `ability_bulk` and `use_ability` use
  `app/ability_bulk.h` + `ActionsUi` with a minimal `UiHost` holding only the connection and `Character`, so
  skills, disciplines and AAs can be queried and activated.
- **Spell icons without a GPU**: `env.spell_icon` reads `uifiles/default/spellsNN.tga` dimensions from the game
  folder and returns UVs with a sentinel texture id (`0x80000000 | sheet`, sheets 1..7) that the attached GUI
  resolves locally against its own `UiTextures`; no sheet pixels cross the pipe.
- **Plugin ImGui context always exists**: a CPU-only Dear ImGui context (`HeadlessImGui`) is always created before
  `Automation` regardless of a viewer, so plugins that cache the context at init stay valid; `env.with_imgui_frame`
  wraps a plugin's one-shot `OnUpdateImGui` in a minimal frame before its first pulse when no viewer is attached.
- **Commands with no window behind them**: `/notify`, `/combine`, `/nomodkey`, `/shiftkey`, `/ctrlkey`,
  `/itemnotify` and `/click` are registered as client commands on the automation hook bus and executed against
  the connection/ability host; `/rez` and the UI-less `/notify` fallbacks live in the shared game/connection
  code, and `/crew` is wired on the hook bus when drive is active to forward commands to the viewer.

**Trade-off.** A few GUI-only capabilities are deliberately absent headless and say so: automatic skill rules
from the Ability Book (the book itself is a UI), `/keypress` and `/face`, arbitrary window opens, door models.
The headless never silently reports success for them.

### 4.5 One process per character, crew supervisor, and GUI box launch

**Decision.** Each character is one `hailstone_headless` process. There are two ways to launch and supervise a crew:

1. **Standalone CLI supervisor (`hailstone_headless --crew crew.ini [--only NAME]...`)**:
   Spawns one child per member with `--server <profile-id> --account <name> ... --quiet`. Members name a saved
   server and account; the password is loaded from the OS keyring by the child, never placed on a command line or
   in `crew.ini`. Before any child starts, the supervisor proves every selected member's keyring password exists; if
   any is missing it starts none. Launches are staggered (default 10 s). A child exit of 3 (link died) or a
   negative exit (crash on Windows) schedules a relaunch after 30 s; a clean camp (0) or failure (1) stays down.
   `--only <name>` narrows the crew to named members (label or character, any case) so a single member can be
   restarted without spawning duplicates of the rest. Stopping the supervisor asks children to stop, waits 5 s,
   then forces them. With `observe=1` or `control=1`, each child gets `--drive-observe` or `--drive-control` and
   its own `drive-<label>.txt` under `drive_dir` (`<data dir>/run` by default); the file is removed before a
   relaunch and on exit, and a companion `.lock` file decides liveness.
2. **GUI Box / Crew launch (`ClientApp` + `BoxLauncher`, `src/app/client_app_login.cpp`, `src/app/client_app_box.cpp`)**:
   The graphical client's **Play box set headless**, **Log in + crew.ini**, **Crew only**, and the in-game **Box
   Picker** (`StartHeadless`, which exposes `crew.ini` alongside box sets as `Crew (crew.ini)`) do **not** spawn
   an intermediate `--crew` supervisor. Instead, `BoxLauncher` spawns and tracks each `hailstone_headless` worker
   directly with `--box-child --drive-control --drive-file <drive_dir>/drive-<label>.txt --quiet`, clearing stale
   `drive-*.txt` files before launch. `--box-child` workers hold the box lock, publish `BoxWindowState` updates,
   and poll for `quit` commands every 500 ms so the GUI's box panel tracks and stops them like graphical windows.
   For **Play box set headless**, `ClientApp` also writes `run/box-crew.ini` (`observe=1`, `interact=1`,
   `control=1`, `headless.stagger` defaulting to 3 s, optional `headless.exec`) so `/crew launch <name>` has a crew
   file on disk; `/crew launch <name>` first calls `box_launcher_.relaunch()` if the member belongs to this window's
   `BoxLauncher`, or spawns a one-member `hailstone_headless --quiet --crew <file> --only <label>` supervisor
   otherwise. The Box Picker detects online characters across box status files, live drive files, `CrewActors` mesh
   peers, and active `BoxLauncher` rows so already-running characters cannot be double-launched.

**Why.** Threads in one process would share a crash domain and a single bad plugin would take the whole crew
down; separate processes give independent lifetimes, per-character logs (`logs/headless-<character>.log`), real
OS isolation, and a relaunch policy that matches what the server sees (the character is simply gone until the
relaunch). Proving all passwords upfront avoids 23 half-logged-in characters and locked accounts. `--quiet` keeps
the supervisor console clean while each child still logs to its own file, and launching headless children directly
from `BoxLauncher` integrates them with the GUI's box status, staggered start, relaunch and quit controls.

### 4.6 Authority stays in the headless: observe, interact and control

This is the most important design decision in the branch, and it changed during the work.

**Decision.** A viewer (`hailstone` in the same window via `/crew`, or a separate `hailstone --drive-file F`)
connects to the headless over the local pipe and builds a **mirror `GameConnection`** behind a
`DriveMirrorSession`. The headless keeps running its own `GameConnection`, plugins, scripts and movement without
freezing or rebuilding anything. The viewer operates in one of three modes:

- **Observe**: receives a snapshot once on attach, then the live zone packet stream, `DriveLocalState` at 10 Hz,
  and chat; its mirror `GameConnection` runs the normal packet handlers and renders the scene/UI. Every outgoing
  packet from the mirror is dropped. Plugin ImGui frames are shown read-only over the scene, with input stripped
  to neutral before rendering.
- **Interact** (`--drive-interact`, or `interact=1` with `observe=1`): as observe plus typed `DriveAction`s for
  possession/bag clicks, `AutoInventory`/`DropOnDoll`, stack `Quantity`/`CancelQuantity` splits, augment socket
  actions, and confirmation `Answer`s. `GameConnection::apply_drive_action` (`full_control=false`) verifies that
  both `zone_generation` and `inventory_revision` (and `dialog` id for `Answer`) still match the mirror state the
  viewer acted from, stopping the queued batch on the first mismatch so a shifted slot is never clicked; fresh
  state is pushed immediately after every action.
- **Control** (`--drive-control`, or `control=1`): full interaction over two complementary paths:
  1. **Semantic actions (`DriveActionKind`, 56 kinds 0..55)**: `relay_drive_action` / `relay_control_action` turn
     client-authoritative operations taken on the mirror (inventory/bag/cursor/coin/parcel/dye, cast gem,
     auto-attack/fire, target, stand/sit, doors, ground objects, corpse loot, merchant, point and adventure
     merchants, bank, trade, AA train/activate/percent, task abandon, dialogs, and slash commands) into
     `DriveAction` messages executed on the headless's live `GameConnection`. With `full_control=true`,
     `apply_drive_action` checks `zone_generation` (when non-zero) rather than `inventory_revision` so rapid
     multi-step UI sequences succeed alongside background inventory updates.
  2. **Filtered packet forwarding (`net::drive_forward_allowed(packet, world)`)**: server-authoritative UI requests
     (AA, tasks, bazaar, guild, mail, merc, rewards, tradeskills, etc.) cross verbatim via `ForwardZone` /
     `ForwardWorld`. The filter is explicit and default-safe: unknown/server-extension opcodes pass; on the world
     session 5 lifecycle opcodes (`SendLoginInfo`, `EnterWorld`, `PostEnterWorld`, `WorldClientReady`,
     `WorldLogout`) are denied; on the zone session 40 opcodes covering zone/session lifecycle (`ZoneEntry`,
     `ReqClientSpawn`, `ClientReady`, `ZoneChange`, `Camp`, `Logout`, `DeleteSpawn`), position history
     (`ClientUpdate`, `FloatListThing`), and client-authoritative inventory/combat/interaction state (`MoveItem`,
     `MoveCoin`, `DeleteItem`, `AugmentItem`, `ItemVerifyRequest`, `TargetMouse`, `TargetCommand`, `AutoAttack`,
     `AutoAttack2`, `AutoFire`, `CastSpell`, `ChannelMessage`, `SpawnAppearance`, `LootRequest`, `LootItem`,
     `EndLootRequest`, `TradeRequest`, `TradeRequestAck`, `TradeBusy`, `TradeAcceptClick`, `CancelTrade`,
     `ShopRequest`, `ShopPlayerBuy`, `ShopPlayerSell`, `ShopEnd`, `AltCurrencyMerchantRequest`,
     `AltCurrencyPurchase`, `AltCurrencySellSelection`, `AltCurrencySell`, `AdventureMerchantRequest`,
     `AdventureMerchantPurchase`, `AdventureMerchantSell`, `Dye`) are denied and must go semantically. Both
     viewer (`DriveClient::Impl::send_forward`) and headless (`DriveObserveServer::Impl::handle_input` and the
     main loop) enforce the filter.
  3. **Steering, chat and zoning**: human WASD/mouse steering runs locally and streams `DriveMove` (4.3). Incoming
     chat lines (zone chat, UCS tells/channels, plugin echoes) are polled on the headless and mirrored as
     `DriveChatLine`; outgoing chat and slash commands (including `/1`..`/10` and `/join`) travel as
     `DriveActionKind::Command` to the headless, which owns and pumps the real UCS connection. On a zone change,
     the headless pushes a new snapshot on arrival in the new zone; the viewer never answers a zoning request
     itself.

To preserve causal ordering, `DriveClient::Impl::pump()` stops draining messages whenever it consumes a `State`,
`Snapshot`, or completed `SnapshotChunk` so `GameConnection::update()` drains all packets that preceded that state
before applying the state itself.

**Why the headless stays authoritative.** The earlier D3 lease design froze the headless, lent its two `Session`s
to the viewer's connection, let the viewer drive everything, then returned a snapshot. That works on paper and has
a mock-server test, but in practice it stops plugins and scripts while driving, tears down and rebuilds
`GameConnection` on return, risks stale state on unclean release, and creates a gap in server updates. With the
headless always authoritative, the real connection never stops: plugins keep pulsing (keeping broker and actor
sockets alive), UCS never logs out or transfers, position history and counters remain unbroken, and a crashing or
closed viewer only drops a local pipe.

**Why a mirror `GameConnection` rather than a custom viewer.** All game UI (windows, map, inventory, Lua `hs.*`
views, renderers) already reads a `GameConnection`. Building the viewer as an ordinary `GameConnection` backed by
`DriveMirrorSession` lets every existing window and renderer work unchanged, while `relay_drive_action` /
`relay_control_action` and `drive_forward_allowed` route user intent back to the headless.

**What happened to the earlier D3 lease.** `src/app/drive_control.*` (`DriveRelay` / `DriveControlClient`) and
`tests/drive_control_test.cpp` implement the freeze/lend-and-snapshot design and remain built and tested, while
`docs/research/drive-headless.md` still describes that plan as the control design. The shipped GUI `/crew`
**Control**, `BoxLauncher`, standalone `--drive-file`, and `--drive-control` all use `DriveObserveServer` (control
mode) and `DriveClient` — the always-authority model above. `ClientApp::control_client_` is never assigned; the
lease is dormant (section 6).

### 4.7 State moves as a snapshot of state, not of history

**Decision.** `GameConnection` journals the current zone's incoming packet stream when `snapshot_journal` is
enabled (only drive endpoints enable it). `capture_snapshot()` produces a versioned (`HDS1` v2) `DriveSnapshot`
from:

- the **compacted journal** (`compact_journal_packets`): classifies opcodes as `KeepAll`, `Latest`, or `Drop`.
  Zone/entity construction packets stay in full (`KeepAll`); chat, combat, animations, casts, sounds, consider,
  loot/shop/trade/rezz/translocate/task-invite/zoning packets and transient `OP_ItemPacket`s (view-link, merchant,
  trade-view, loot, parcel) are dropped (`Drop`); state updates collapse to their latest occurrence (`Latest`)
  keyed by entity/slot (`ClientUpdate`, `NPCMoveUpdate`, `HPUpdate`, `Death` by spawn id; `SpawnAppearance` by
  spawn + appearance type; `Buff` by entity + slot; single-slot `XTargetResponse` by slot while multi-slot responses
  are kept in full; connection-wide updates by global key). `BuffCreate`/`TargetBuffs`/`PetBuffWindow` receive
  special handling: the latest full list (`all_buffs == true`) per `(opcode, entity_id)` is kept along with the
  latest single-slot deltas after it, and any packet that fails to decode is kept intact so state is never lost.
- **synthesized live global state**: `capture_snapshot()` strips journal `TimeOfDay` and AA packets (`SendAATable`,
  `RespondAA`, `AAExpUpdate`, `ClearAA`, `AAAction`) and emits fresh live `TimeOfDay`, `SendAATable`, `RespondAA`,
  `AAExpUpdate`, and `AATimer` (with live elapsed/ahead offsets), because `OP_SendAATable` is only sent once per
  login and would be missing after any zone change;
- **local client state** the server never echoes (`capture_local_state()`): character name, current possessions as
  `OP_CharInventory`, position/heading/velocity/moving, target, stand/death/owner-state/vitals, auto-attack/fire/
  running, `position_tracker_` sequence/entry counters, extended-target slots and `auto_haters` flag;
- optional interactive **UI state** (`DriveUiState`: confirmation question, inventory quantity dialog, loot corpse
  id, open trade state with partner/ready/coins).

The journal is reset at each zone connection and compacted once it passes 8 MiB (`kDriveSnapshotCompactBytes`), so
a character logged in for hours in one zone yields a snapshot bounded by the zone's entities. Bounds: 64 MiB
(`kDriveSnapshotMaxBytes`) and 1,000,000 packets (`kDriveSnapshotMaxPackets`); if exceeded, `truncated` is set and
the viewer refuses the snapshot (`crew: ... has an incomplete zone snapshot`). Encoding uses `ByteWriter`/
`ByteReader` with every field and string bounded. It is sent as a single `Snapshot` message when ≤ 1 MiB or as
1 MiB `SnapshotChunk` messages up to the bound.

`apply_snapshot` suppresses outgoing sends (`applying_snapshot_`), replays the packets into a fresh `GameConnection`,
clears phantom casts, loot/trade/merchant/quantity/confirmation/cue state, restores `position_tracker_` counters,
vitals, stand state, and extended targets, sets `InZone`/`zone_ready_`, and deliberately does **not** re-raise a
fresh login: `hook_game_state_` stays `InGame` and `hook_spawns_` is cleared so plugins rebuild their spawn view.
`start_observe` puts the mirror connection into `InZone` behind `DriveMirrorSession` without a real socket.

**Why.** A viewer attaching mid-session cannot rebuild the world from live packets alone: the zone-in burst is
long gone, and client-authoritative state is never echoed by the server. Replaying the raw session would grow
without bound and re-run old events; compacting to the latest state per entity/slot plus live AA/time/local state
gives a fresh `GameConnection` everything it needs via its ordinary packet decoders — no second decoder and no
struct dump.

**Known limits.** Replayed buff/cooldown timers can start at full duration rather than remaining time. Bank/shared
bank and open merchant/trade/loot sessions are not fully transferred by the packet section (some UI state is carried
for drive mirrors; transient sessions are expected to close/reopen on attach). Chat backlog and plugin state are
not in the snapshot; the headless preserves its own automation state across attaches.

### 4.8 The local pipe: framing, authentication and threading

**Decision.** `platform::LocalPipe` is a local authenticated message stream implemented across all platforms over
loopback TCP (`127.0.0.1` via `platform/tcp_socket.h`) with a per-session 256-bit token (64 lowercase hex chars).
On connect, the client sends the 32 raw token bytes within a 5 s deadline; the server checks them in constant time
(`token_equal`) and replies `0x01` before any message flows. Frames are a 4-byte little-endian length + body,
capped at 8 MiB per message (`kLocalPipeMaxMessage`). `LocalPipeConnection` runs a reader thread feeding a 128 MiB
(`kQueueLimit = kLocalPipeMaxMessage * 16`, sized for a 64 MiB chunked snapshot burst) receive queue so send and
receive never block each other, and provides `shutdown_write()` to flush a FIN cleanly before close.

The headless writes the bound endpoint and token to `--drive-file` (owner-only via `platform::write_private_file`,
with a companion `.lock` held for the process lifetime) and never puts either on a command line or in a log. The
lock file lets `list_live_drive_files` and `clear_stale_drive_files` prune files left by dead processes.

**Server threading and bounds.** `DriveObserveServer` owns an accept/serve thread (one peer at a time). On connect
it sets `snapshot_requested`, waits up to 15 s for the game thread to supply the snapshot, transmits it (chunked at
1 MiB), increments `viewer_generation` and marks `viewer_active`. It then pumps outbound messages from a 32 MiB
bounded queue (`kObserveQueueLimit`; overflow closes the viewer rather than skipping a packet) and inbound viewer
messages into bounded queues: `actions` (64 control / 16 interact), `forwarded` (64), `latest_move` (single slot,
newest wins), and `pending_imgui_input` (coalesced with 64 mouse / 128 key / 128 char caps and `dt` clamped to
0.25 s). `ImGuiFrame` messages coalesce in the outbound queue (replacing the previous queued frame) so a slow
viewer cannot build UI latency. `DriveClient` similarly bounds queued `chat` (256), `imgui_textures` (64), and
`crew_commands` (16).

**Security posture and hardening.** The trust boundary is the local token plus loopback; the relay accepts a
viewer only through an operator-created private file. Hardening still open (section 6): an OS-protected transport
(named pipe with current-user DACL on Windows, Unix domain socket in a 0700 directory with peer credentials)
behind the same `LocalPipe` API, a cryptographic RNG for the token (`std::random_device` is used today), and OS
peer checks in addition to the token.

### 4.9 Remote plugin ImGui: draw without a GPU

**Decision.** `HeadlessImGui` creates a CPU-only Dear ImGui context before `Automation` on every headless run so
plugin code that caches `ImGui::GetCurrentContext()` at init always sees a valid context; `env.with_imgui_frame`
wraps one-shot `OnUpdateImGui` setup calls in a minimal frame when no viewer is attached. When `--drive-observe`
or `--drive-control` is active, a per-character ini (`imgui-headless-<character>.ini` under character files,
migrated from any legacy data-dir file or seeded once from the GUI's `imgui.ini`) is deferred until the first
viewer reports its real viewport size (`display_w >= 64 && display_h >= 64`), preventing a 1280×720 placeholder
from clamping and overwriting saved high-resolution placements.

While a viewer is attached, the game thread runs `automation.imgui(false)` at up to ~30 Hz (or immediately on
input) and streams `RemoteImGuiFrame` draw lists (bounded: 64 lists, 262,144 vertices, 524,288 indices, 8,192
commands) and `RemoteImGuiTexture` RGBA32 updates (max 4096×4096 dim, 6 MiB wire cap, split into ≤ 4 MiB
horizontal bands via `remote_texture_band_rows`; `full` allocates/replaces, scale changes trigger a full atlas
resend, and `destroy` retires textures). Four details make remote ImGui feel local:

1. **Raw SDL input capture (`ImGuiLayer::on_sdl_event`)**: the viewer captures mouse buttons, keys (keyed by
   `SDL_Scancode` in `held_keys` so focus loss synthesizes exact key-ups), wheel, text, and focus directly from
   SDL before local ImGui filters/trickles events, latches drag focus via `captured_mouse_mask`, and sends an
   authoritative `mouse_down_mask` so missed mouse-up edges are reconciled on the headless. Plain Observe strips
   input to neutral in `DriveObserveServer::Impl::handle_input`.
2. **4-pass trickle pump (`HeadlessImGui::render_frame`)**: Dear ImGui trickles coalesced same-button down+up
   edges across frames, so `render_frame` runs up to 4 `NewFrame`/`Render` passes (`dt = 1e-3f` on follow-up
   passes) until `GImGui->InputEventsQueue` drains, completing fast clicks on the same tick.
3. **GPU resource lifecycle (`ImGuiLayer::RemoteState`)**: uploads run through per-frame-in-flight VMA staging
   buffers, old images retire after `kFramesInFlight + 1` frames, `RemoteState` tears down and recreates cleanly on
   Vulkan device loss, and sentinel spell-icon ids (`0x80000000 | sheet` from `spell_icon`) resolve before any
   render pass against local `UiTextures` so zero TGA sheets cross the pipe.
4. **Animations and crew switching**: `ImAnim` (`iam_update_begin_frame` / `iam_clip_update`) advances with the
   frame delta so animated plugin windows work remotely, and `/crew` commands issued by plugins on the headless
   travel back as `CrewCommand` messages to the viewer.

### 4.10 Same-window view, parking, standalone window, and what remains

**Decision.** In the graphical client, `/crew` opens the Crew window; choosing **View**, **Interact**, or
**Control** calls `ClientApp::switch_to_crew(file, interact, control)`. It connects a `DriveClient`, pulls the
snapshot, creates a fresh mirror `GameConnection` (`start_observe`, plus a world mirror session in control),
adopts server rules from the active/parked connection when the profile matches (`adopt_server_rules_from`), and
runs `apply_snapshot`. Selecting the already-viewed character with a different `interact` flag toggles
`set_drive_input` in place without reconnecting or reloading.

When switching from A to a headless character, A is parked: `conn_` moves to `parked_conn_` (pumped every frame
by `pump_parked_connection()`), A's view/UI paths and stats are saved (`parked_stats_` and `parked_ability_host_`
keep A's `Character` sheet and ability helpers live), and `automation_->set_parked_character` keeps A's plugins
and scripts pulsing while suppressing scene-bound callbacks. `parked_teleport.h` (`apply_parked_teleport` and
`apply_parked_motion_correction`) lets `parked_conn_` continue honoring server summons, ports, zone changes, and
rubberbands in the background (using loaded collision when `parked_uses_loaded_collision()` is true). A's zone is
unloaded unless `can_reuse_observe_scene` sees the same game folder, profile, zone and instance, in which case
only `rebind_observe_scene` runs. **Release** (`release_observe`) hands human movement back cleanly, unloads or
rebinds, restores A, and `SkyClockSync` (`src/app/sky_clock_sync.h`) keeps the sky clock aligned across every
connection swap and resnapshot.

For a separate window (**New window** in `/crew` or `hailstone --drive-file F`), `ClientApp::start_drive()`
connects directly into `drive_mode_`, honoring `interactive=1` and `control=1` from the drive file (not read-only
only), skipping login/updater/add-ons/box-launcher, and closing the window cleanly without camping the headless on
`/crew release`, `/camp`, `/quit`, window close, or pipe close.

**Why.** A player wants to inspect or play a crew member without a second login or extra GPU overhead, while
keeping A live in world. Reusing the scene for same-zone switches makes cycling a crew parked together nearly
instant. The remaining cost on cross-zone switches — tearing down and rebuilding A's scene and re-pointing the
single `Automation` — is the open D6 `CharacterView` refactor (section 6).

### 4.11 The crew coordination mesh is separate from the drive pipe

**Decision.** `app::CrewActors` (`src/app/crew_actors.*`) runs inside `Automation` in both graphical and headless
clients whenever `actors.network` is not `"off"`. It communicates on the `"hs:crew"` mailbox over
`net::actors::Bus` (a ZeroMQ local mesh with presence files and no central hub; on Windows, libzmq builds with IPC
off and uses the `select` poller). Its wire v1 protocol (`ByteReader`/`ByteWriter` bounded) defines 8 message
kinds (`Digest`, `Request`, `TasksSnapshot`, `InventorySnapshot`, `TradeRequest`, `TradeResult`, `StatusSnapshot`,
`BuffsSnapshot`) and uses a pull-on-change design:

- `CrewActors::tick` rebuilds local status/buffs every 500 ms (`kHudSnapshotInterval`), tracks task/inventory
  revisions, bumps per-section revisions only when content changes, and broadcasts compact `Digest` messages every
  2 s (`kDigestInterval`).
- Peers compare announced revisions against what they hold and send a `Request` with a 4-bit want-mask (rate-limited
  to `1500 ms` per peer via `kRequestCooldown`), pulling only stale sections.
- Cross-character **Trade to** (`request_trade`) routes a `TradeRequest` to the owning peer, which walks within
  `15.0` units via `Navigator` (120 s timeout, 250 ms tick), runs `GameConnection::crew_trade`, and posts a
  `TradeResult` back to the requester's chat.
- While viewing a headless character in `/crew`, `CrewActors::tick` still reads the host's real (parked)
  `GameConnection`, while `tasks_for` / `inventory_for` / `status_for` / `buffs_for` filter out the currently viewed
  character (`self_character`), so the parked character stays visible in the Crew peer table alongside remote
  peers.

Lua bindings `hs.CrewSupported`, `hs.CrewTasks`, `hs.CrewInventory`, `hs.CrewStatus`, `hs.CrewBuffs`, and
`hs.CrewTradeRequest` (`src/app/lua_ui_crew.cpp`) feed the Crew peer table, tasks, inventory, and trade UI.

**Why.** Crew coordination must cover every connected character — including members with no drive file or no viewer
attached — without disturbing or competing with a high-rate per-viewer drive stream.

### 4.12 Zone changes through the drive stream

**Decision.** The headless installs a `zone_packet_tap` only when `observe` exists. The tap forwards a live zone
`AppPacket` only while `conn->in_zone() && conn->zone_generation() == tap_zone_gen`. This lets an `OP_ZoneChange`
or `OP_ZoneServerInfo` arriving in the old generation move the viewer onto its loading screen, while the next
zone's raw `ZoneEntering` burst is held back until `publish_snapshot()` frames it. `publish_snapshot` flushes
stale pre-zone packets and clears pre-zone pending input while preserving queued `ImGuiTexture` and `CrewCommand`
messages. On the viewer side, `DriveClient` returns the resnapshot and `ClientApp::apply_drive_resnapshot` builds
a fresh mirror connection, applies the snapshot, adopts the prior server rules, resets local input/camera state,
reloads the zone, and `SkyClockSync` re-syncs time of day. The viewer's `start_observe` sets `observing_` so it
never answers `OP_RequestClientZoneChange` itself (tested: "a drive viewer does not answer a zoning request the
headless owns"). Pending viewer input is cleared at zone boundaries on both sides so old-zone coordinates can never
mix into the new zone.

**Why.** A mirror connection cannot reconstruct a new zone from a partial live burst, and a second client
answering a zoning request would send an unsolicited zone change to the server. Generation-tagged forwarding plus
a re-snapshot gives the viewer exactly one complete transition per zone change, driven by the only client the
server knows.

### 4.13 Observability and lifecycle

- **Per-character log** `logs/headless-<character>.log`; `--quiet` keeps it off the console for crew/box children.
- **10-second heartbeat**: frame count, connection state, player presence, zone, loaded plugin count, hook pulse
  count and extended-target fill. Stall warnings fire if `automation.frame()` or remote ImGui rendering takes ≥ 1 s,
  and a rate-limited (10 s) dropped-step warning fires if the step clock skips past 250 ms.
- **1 Hz navigation speed diagnostic**: while `Navigator` is active, logs `headless nav:` comparing the body's
  actual speed against the target spawn's velocity and run/walk record multipliers.
- **`--status-file`** rewritten once a second with `state= zone= character=`; the drive file is separate and
  carries only `endpoint`/`token`/`character`/`profile`/`game_dir`/`interactive`/`control`.
- **Exit codes and relaunch**: 0 camp or requested stop, 3 link died (in world), other/1 failure (supervisor
  treats negative exit codes on Windows as crashes). In CLI `--crew` mode, only exit 3 and crashes are relaunched
  (after 30 s); GUI-launched `--box-child` workers follow `BoxLauncher`'s relaunch policy.
- **Signals and box quit**: SIGINT/SIGTERM (or `quit` via `--box-child` command polling) request a clean stop,
  flush the remote ImGui ini, shut down `Automation`, and disconnect. The CLI supervisor stops children gracefully,
  then forcibly after 5 s.
- **Consent visibility**: a server plugin waiting for consent is logged once; headless never answers it.

### 4.14 Plugin and script compatibility surface added for headless

The headless host forced a set of host-facing additions that also serve the GUI. They are part of the branch and
documented where users see them (`docs/plugins.md`, `docs/scripting-reference.md`):

- **Compiled plugin host (SDK)**: headless-usable loot/inventory/task rows, spell icons (`spell_icon`), ability
  state and activation (`ability_state`, `use_ability`, `get_ability_data_bulk`, `get_raid_data_bulk`),
  same-zone/cross-zone warp and zone lookup calls (`teleport`, `zone_change`, `zone_safe_point`,
  `zone_id_by_short_name`), `with_imgui_frame` for headless ImGui init, `${Hailstone.Headless}` /
  `${Hailstone.ViewerConnected}` TLOs, and ABI offset assertions. ABI 11 is the current merged table (upstream
  ABI 4 including the UCS calls, plus the headless loot/inventory/task, spell-icon, and warp calls).
- **MQ Lua / client**: `/notify` with the UI-less subset, `${Window[...].Open}` from connection state,
  `${Me.RezPending}` and `/rez`, item click reads (equipment effect then first clickable augment), `/crew` command
  family (`/crew`, `/crew <name>`, `/crew release`, `/crew launch <name>`, `/crew relay <text>`),
  `${Hailstone.Headless}` / `${Hailstone.ViewerConnected}`, `scripts.autoload` in headless, and `hs.Crew*` mesh
  bindings.

### 4.15 Tests: what is pinned down and what is not

The branch prefers pure functions and mock-server integration over live tests:

- `tests/headless_app_test.cpp` (14 cases): CLI parsing and errors, `--world`/`--server` selection, exec schedule,
  crew file parsing and `--only` narrowing, `--drive-control` arguments and exclusivity, `format_crew_file`
  round trip, stale drive-file cleanup, ImGui ini seeding/migration, chat logging.
- `tests/drive_snapshot_test.cpp` (12): snapshot capture/apply/encode/decode round trip, journal compaction
  rules, bounds/truncation, hook-state behaviour on apply, extended targets/buffs/stand state/vitals, AA table,
  and typed control actions on the mirror (drop/auto-inventory, destroy held/abandon task, NPC give/trade/
  merchant, time of day).
- `tests/drive_observe_test.cpp` (12): message codec round trips and bounds, snapshot + live state following,
  control action/move/forward filter/chat/extended state, remote ImGui input/frame/texture/crew-command round
  trip, viewer that closes before snapshot does not wedge later viewers, pipe concurrency, texture band math,
  spell-sheet id encoding, input coalescing, and that a viewer never answers a zoning request.
- `tests/drive_client_test.cpp` (1): production `DriveClient` + mirror `GameConnection` follows the observe server.
- `tests/drive_control_test.cpp` (6): the dormant D3 lease (session lend/take-back, large snapshots, extended
  targets, inventory clicks, dropped pipe).
- `tests/local_pipe_test.cpp` (3), `tests/mock_drive_pipe_test.cpp` (2), `tests/mock_drive_spike_test.cpp` (1):
  D0 transport proofs, including gameplay through a two-process pipe.
- `tests/actors_test.cpp` (13, including 2 `Crew actors` tests): binary codecs, bounded decode rejection, and
  multi-client sync of tasks, inventory, status, buffs, late-joiner recovery, and cross-client trade routing.
- `tests/zone_change_request_test.cpp` (8, including 3 parked-connection tests): same-zone and cross-zone parked
  `OP_RequestClientZoneChange` handling and `apply_parked_motion_correction`.
- Existing MQ/plugin tests cover the Lua/TLO and host-API additions.

**Not yet covered by an automated test or a live run** (from `docs/todo.md` "Headless client"): a full
23-member live crew; live `/crew` View/Control on a real display (click-to-frame timing, item moves, augment
confirmation, switching back to the original character); the live bot-plugin aura cast / server update /
retention check; long soak against keepalives, zoning and reconnects; and the exact `--drive-observe`/GUI
compositing experience on a real GPU display. The earlier first live login did confirm a headless character
zoning into a real zone, loading collision, loading plugins with capabilities and running crew automation; it also
exposed and fixed a real host bug (`${EverQuest.Server}` answering empty, which silently broke broker heartbeats
and config folders). Everything labelled "unit test" in the todo should be read as "compiled and mock-tested,
not yet accepted live".

## 5. Quick reference

### Command line

```
hailstone_headless --host HOST[:PORT] [--port PORT] --user U --password P --character NAME
    [--world NAME|ID] [--game-dir DIR] [--data-dir DIR] [--exec LINE]... [--exec-zone LINE]...
    [--seconds N] [--status-file FILE] [--no-collision] [--autoload LIST] [--no-chat-log] [--quiet]
hailstone_headless --host HOST[:PORT] [--port PORT] --user U --password P --list-servers
hailstone_headless --server NAME|ID --account USER [--character NAME] [--world NAME|ID]
hailstone_headless --crew crew.ini [--only NAME]...
    [--drive-observe [--drive-interact] | --drive-control] --drive-file FILE [--box-child]
```

`--drive-interact` requires `--drive-observe`; `--drive-control` implies interactive and is mutually exclusive with
`--drive-observe`.

### `crew.ini`

`[crew]` shared keys: `data_dir`, `game_dir`, `stagger` (default 10 s), `autoload` (default `*`), `chat_log`
(default 0 for crews), `interact`, `observe`, `control`, `drive_dir` (default `<data dir>/run`). One section per
member (label = section name): required `server=` and `account=`; optional `character`, `world`, `exec`,
`exec_zone`, `game_dir`, `autoload`, `chat_log`, `seconds`, `stagger`, `interact`, `observe`, `control`.
`control=1` wins over `observe=1` with a warning.

### Drive wire messages (`DriveObserveMessage`)

`Snapshot` (1), `Packet` (2), `State` (3), `Bye` (4), `Action` (5), `SnapshotChunk` (6), `Move` (7),
`ForwardZone` (8), `ForwardWorld` (9), `Chat` (10), `ImGuiInput` (11), `ImGuiFrame` (12), `ImGuiTexture` (13),
`CrewCommand` (14). All bodies are length-prefixed, little-endian and parsed with `ByteReader` bounds.

### Drive file (`drive-<label>.txt`)

`endpoint=`, `token=`, `character=`, `profile=`, `game_dir=`, `interactive=0|1`, `control=0|1`. Owner-only
private file; companion `.lock` held while the headless lives.

### Bounds and rates

| Parameter | Value |
| --- | --- |
| Pipe max message (`kLocalPipeMaxMessage`) | 8 MiB |
| Pipe client receive queue (`kQueueLimit`) | 128 MiB |
| Drive server outbound queue (`kObserveQueueLimit`) | 32 MiB (overflow disconnects) |
| Drive snapshot limits | 64 MiB / 1,000,000 packets / compact at 8 MiB / 1 MiB chunks |
| `DriveLocalState` push rate | 10 Hz (100 ms observe) / 20 Hz (50 ms control) + immediate on inv/action |
| Human steering (`DriveMove`) | ~30 Hz GUI send; 350 ms GUI hold; 450 ms headless hold |
| Remote ImGui frame rate and texture bands | ~30 Hz (or on input); ≤ 4 MiB horizontal RGBA32 bands (max 4096×4096 / 6 MiB) |
| Remote ImGui draw / input caps | 64 lists, 262,144 verts, 524,288 indices, 8,192 cmds; 64 mouse / 128 key / 128 chars |
| `CrewActors` mesh cadence | 500 ms status/buffs rebuild; 2 s digest broadcast; 1500 ms request cooldown |

## 6. Open work and housekeeping notes

1. **D6 `CharacterView`** (`docs/research/headless-crew-review.md`): split `ClientApp` into a shell plus
   per-character views so a same-window View/Control does not unload the parked character's scene or re-point a
   single shared `Automation`; Release becomes a pointer swap. Same-zone switches already reuse the scene; the
   loss is the cross-zone/cross-instance path and plugin world bindings.
2. **Headless `UiHost` completeness** (`docs/todo.md` "A headless client's UiHost"): create `UiApi` without a
   Lua UI/renderer and skip `begin_frame`'s mouse reads so window state/`/notify` coverage can grow beyond the
   current UI-less subset. `/keypress`, `/face` and Ability Book autoskill rules are still stubs that log
   "unavailable" / "not wired yet".
3. **Live acceptance**: the todo's live checklist (full crew launch, heal/zone/camp, `/crew` on a display, aura
   check, pipe stress, long soak).
4. **Documentation and code-comment debt**:
   - `docs/research/drive-headless.md` still presents the frozen D3 lease as the control design.
   - `src/app/drive_control.*` (`DriveRelay` / `DriveControlClient`) is dormant alongside `ClientApp::control_client_`.
   - `docs/headless.md` still points at `drive_control.*` and carries D3 lent-session/UCS-transfer paragraphs next
     to the always-headless Control section, still says standalone `hailstone --drive-file F` is read-only (it
     honours `control=1`/`interactive=1`), and still says login-screen launches spawn `--crew` whereas they now
     run via `BoxLauncher`.
   - `src/app/headless_app.h` still has header comments claiming Ability Book accessors are unwired and
     `--drive-control` freezes/lends via `DriveRelay`.
   - `src/platform/local_pipe.h` still says `"Windows only for now"` (the loopback TCP backend is cross-platform).
   - `src/app/headless_main.cpp` usage omits `--drive-control`, `--box-child`, and `--port` even though
     `parse_headless_args` accepts them.
   Update these together with any removal of the lease code.
5. **Pipe hardening**: OS-protected peer-authenticated transport (named pipe / Unix socket), cryptographic token
   source, peer credentials behind the existing `LocalPipe` API.
6. **Snapshot limits**: remaining-time shortening for buff/cooldown timers; bank/merchant/trade/loot session state
   completeness; chat/plugin state deliberately excluded. Truncated snapshots are refused rather than partially
   applied.
7. **Crew failure policy**: a member that camps or fails stays down; only a link death/crash is relaunched. This
   is intentional today and documented in `docs/headless.md` "Not wired yet (scaffold)".
