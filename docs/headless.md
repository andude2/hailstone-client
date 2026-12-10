# The headless client

`hailstone_headless` runs one character with its plugins and MacroQuest Lua
scripts and no window, Vulkan device, audio device or UI pack. It is a second
host for the same layers the graphical client uses (`src/app/headless_app.cpp`):
`net::LoginClient` and `net::GameConnection` for the world, `app::Automation`
for the compiled plugins (`src/plugin/`), the MQ script host (`src/mq/`) and
their shared hook bus. Nothing about the protocol or the automation differs;
only the frame's rendering half is missing, and `Automation::imgui()` is never
called, so plugin and script windows simply never draw.

```sh
hailstone_headless --host HOST[:PORT] --user U --password P --character NAME \
    [--world NAME|ID] [--game-dir DIR] [--data-dir DIR] [--exec LINE]... [--exec-zone LINE]... \
    [--seconds N] [--status-file FILE] [--no-collision]
hailstone_headless --host HOST[:PORT] --user U --password P --list-servers
hailstone_headless --server NAME|ID --account USER [--character NAME] [--world NAME|ID]
hailstone_headless --crew crew.ini
```

- `--game-dir` (or `EQ_GAME_DIR`) is still required: the connection reads the
  spell and string tables from the game folder and answers the checksums the
  world asks for. The folder is read-only, as everywhere in Hailstone.
- `--world NAME|ID` picks the server to play, as the graphical client's
  `--world` does: its id, its exact name, or a part of the name only one
  server carries (a part of two names is refused, with the list printed).
  Without it the first server on the list is played — on a public login
  server, name yours. `--list-servers` prints the list (id and name) and
  exits, for finding the name. It then enters `--character` and runs until
  SIGINT/SIGTERM, a camp, or the link's end. `--seconds N` camps after
  N seconds in the first zone.
- `--exec` lines run once after the first zone-in, `--exec-zone` lines at
  every zone-in, both through the same command path a typed line takes. The
  leading `/` of an --exec line is optional (a shell may eat it, and the line
  must not turn into a say). For a plugin with its own load line (see that plugin's own docs for the exact
line): such a host restarts its automation itself at later zone-ins; its
windows do not draw headless and it says so in the log, while its pulses,
commands and broker traffic run as usual.
- `--status-file` is rewritten once a second (`state=`, `zone=`,
  `character=`) for a supervisor to watch; each character's log is
  `logs/headless-<character>.log` in the data folder, so a crew's logs
  do not overwrite each other.
- `--data-dir DIR` (or the `HAILSTONE_DATA_DIR` environment variable) shares
  another Hailstone folder — normally the graphical client's — as the data
  folder: its `plugins/`, per-character plugin configs and `servers/`
  profiles. A crew automation's own settings live there (its own config
  file, which starts its broker comms, and the character configs alongside
  it), so a headless run meant to join a crew should point at
  the same folder its graphical clients use; on its own worktree folder it
  finds none of them and the automation runs on shipped defaults.
- One process runs one character. Run several for a crew, as with the
  graphical client's box sets.

## Building and releasing

Build and release the headless worktree in `Release` configuration (not
`RelWithDebInfo`):

```powershell
cmake --build build-headless --config Release --target hailstone hailstone_headless hailstone_tests --parallel
ctest --test-dir build-headless -C Release -j 8 --output-on-failure --no-tests=error
```

For single-config generators (Ninja/Makefiles), configure with
`-DCMAKE_BUILD_TYPE=Release`.

## Assets

A zone's files are loaded only as a collision mesh (`game::CollisionMesh`:
floor, line of sight and zone-line regions), so `Spawn.LineOfSight` and the
spawns' grounding work without a scene. No zone renderer, actor models,
textures, sky, flora or particles are loaded. `--no-collision` loads no zone
geometry at all: line of sight then reports "unknown", as it does in a zone
whose files cannot be read (the run continues, with a warning in the log).

## Movement

The player's own movement is the graphical client's: the full mechanics
Character (sheet from profile, inventory, buffs and owned AA, as the GUI's
StatsUi builds it) is built each frame, so its TotalEffect SPA totals —
AA and worn-item effects included — drive the movement. `Navigator`
(`src/app/navigator.h`) steers the movement body
(`src/app/player_movement.h`) once per game step over the zone's collision
mesh, exactly as a drawn frame drives it there, so `/nav`, `/moveto`,
`/stick`, `/follow` and zone lines all walk and zone. The nav mesh is built
from the collision mesh at the zone-in and cached under
`cache/navmesh/<profile>/`, as in the graphical client. Doors have no models
headless (no `WorldObjects`), so a walk passes through a closed door's
doorway on the mesh and Navigator's clicks for a door in the way do not
trigger; a direct door click still goes out when Navigator asks for one.
Swimming pitch and vehicle/boat handling follow the movement body's own
rules with no camera behind them. The server asking the client to move
(`OP_RequestClientZoneChange`: a summon, `#goto`, a gate) goes through the
same DoTeleportB the zone lines use, so a summon inside the zone moves the
character there instead of zoning.

## Crew mode

One process per character does not scale to a crew by hand, so
`hailstone_headless --crew crew.ini` supervises them: one child per
member, staggered launches, and a child whose link died (exit 3) is
relaunched after 30 s. A clean camp (exit 0) or a failure (exit 1) stays
down. Stopping the supervisor stops the children (gently, then forcibly
after 5 s on Windows they end outright). Passwords are never in the file
or on a command line: every member logs in by a saved account
(`--server`/`--account` below), and before any child starts the
supervisor proves every member's saved password is in the keyring —
a crew that cannot all log in starts none.

To (re)start one member without touching the rest — in the graphical
window that is `/crew launch <name>` ("Viewing and interacting"
below) — name it with
`--only`: `hailstone_headless --crew crew.ini --only Tankguy` supervises
just that member — same stagger, drive file, `exec` and 30 s relaunch
on a dead link as the full crew, with everything else (account, game
and data folders, plugins) read from the crew file, so no
single-character command line is needed. `--only` is repeatable, and
the name is the member's label or its `character`, any case; a name
that is not a member is an error listing the members there are. Only
the named members' saved passwords are proven before they start.
Camp a same character already in game first (for example one recovered
in a graphical window), or the two logins boot each other. Do not
re-run the whole `--crew` for this: it would start second copies of
every member already running.

```ini
[crew]
data_dir=C:/Hailstone
game_dir=C:/EQ/EZ Server
stagger=10
autoload=<automation-plugin>
chat_log=0

[Okhealz]
server=ez-server
account=crew1
exec=/<automation-load-line>

[Tankguy]
server=EZ Server
account=crew2
character=Tankguy
seconds=0
```

Each child also runs `--quiet`: its whole log goes to its per-character
log file and nothing to the supervisor's console, which shows only the
supervisor's own started/ended/relaunch lines.

### Launching from the login screen

When `hailstone_headless` sits beside `hailstone`, the graphical login screen
can launch headless crews directly without a separate script:

- **Box set headless:** the Box set card offers **Play box set headless**,
  under its **Play** button. It logs the selected (or first) ticked account into the graphical window
  and starts `hailstone_headless --quiet --crew <data_dir>/run/box-crew.ini`
  for the remaining ticked accounts (inheriting `plugins.autoload` with
  `observe=1`, `interact=1`, `control=1`, `stagger=3`; `headless.stagger` and
  `headless.exec` in `hailstone.ini` override the stagger and optional zone-in
  command).
- **`crew.ini` one-click launch:** when `crew.ini` exists in the data or
  install folder, the Login card shows **Log in + crew.ini** (logs this window
  in and launches the headless supervisor) and **Crew only** (launches the
  headless supervisor alone). On Windows, the supervisor and its workers
  launch without console windows. Stale `drive-*.txt` files in the crew's drive
  folder are cleared before launch.

A member names a saved `server` (its id or name) and `account`; its
`character` and the account's saved `world` are the defaults from the
profile, so most members need only those three lines plus their `exec`.
Member keys: `character`, `world`, `exec`, `exec_zone`, `game_dir`,
`seconds` (camp after this long; 0 is until stopped), `stagger`
(seconds before this member launches, over the shared one) and `observe`
(1/0, over the shared one). Shared
keys in `[crew]`: `data_dir`, `game_dir`, `stagger` (default 10 s
between launches, so 23 logins do not land at once), `autoload`
(the plugins each member loads — a crew run by a single automation host
loads only that host, e.g. `autoload=<automation-plugin>`, so no member
also opens a second command bridge or broker client of its own) and `chat_log` (0, the
crew default: chat lines are omitted from each worker's diagnostic log.
Set `chat_log=1` to write each chat event once. For a standalone worker,
`--no-chat-log` suppresses diagnostic chat. In both cases plugins still
receive chat, and the in-game `/log` setting controls its own file).
`observe=1` in `[crew]` gives every member `--drive-observe` and a
`drive-<label>.txt` file, so the graphical client's `/crew` window can
show any of them; `drive_dir` chooses where those files go (empty:
`<data dir>/run`). A member's file is removed when its child exits and
before a relaunch, so a dead endpoint is not left in `/crew`.

Single characters get the same saved login without a crew file:
`hailstone_headless --server ez-server --account crew1` reads the
login host from the profile, the password from the system keyring,
the server's own `assets/` as the overlay and the character's files
under its profile, exactly as the graphical client's `--account`.
Log in once in the graphical client with **Save password** ticked for
each account first; a missing saved password is reported, never asked
for on the command line.

## Viewing and interacting with a headless character

Character A, already running in the graphical client, can show a headless
character's UI in the same window. Give the single-character headless run
`--drive-observe` and a new private file in the client's `run` folder:

```sh
hailstone_headless --server ez-server --account crew1 --drive-observe \
    --drive-file C:/Hailstone/run/drive-L.txt
```

The file holds the local endpoint and a token, the character, the profile and
the game folder; it is created owner-only and must not exist yet. The headless
keeps playing, and the token admits one viewer at a time.

In A's window, type `/crew`. The Crew window is a peer table: one row for
every connected graphical and headless character on this server (the native
crew mesh, `actors.network`, publishes each character's zone, vitals,
position, casting/target/nav status and buffs; a row whose client has sent
no snapshot yet shows `--`), with **HP**, **Mana**, **End**, **Dist** (this
window's distance to it, same zone and instance only; another zone reads
grey), **Zone** and **Buffs** columns. An invisible character's name is in
parentheses. Clicking a headless row's name focuses it — the same
`/crew <name>` the buttons run — and clicking the parked character's row
releases back. The **Buffs** cell's count (red: so many detrimental) has the
buff list in its tooltip and expands on a click into that character's buff
and song rows under the table (time left, caster, counters; detrimentals
red, under five minutes yellow), with its pet's buffs after them. Members
with a `drive-*.txt` file in `<data dir>/run` also keep their **View** /
**Control** / **New window** buttons. The buttons are commands too: `/crew <name>` takes that
character (**Control**, or **View** when it serves no control lease) and
`/crew release` hands the window back, which is what the automation's roster
queues when a name there is clicked (its own row releases). A member
whose headless is down (no drive file, so no button) comes back with
`/crew launch <name>`: the window starts a one-member supervisor
(`--crew <crew file> --only <label>`) from the crew file it launched
this session (or the login screen's `crew.ini`), refusing a member
that is already up; it appears in this window's list at zone-in.
Feedback ("launching …", an unknown name with the member list) lands
in the current character's chat as `[Crew]` lines. Plugins on a
headless member can queue it the same way through the drive pipe. A is parked with its connection alive in the background.
The window loads L's snapshot and UI layout. **View** on another member swaps
the observed character while A stays parked. **Release** restores A. A switch
within the same server profile, zone, and instance can keep the loaded scene
and model cache. A different zone or instance takes the full load path. The
window uses a shared game folder and server asset files.

**View** is read-only. Add `--drive-interact` alongside `--drive-observe`
for a standalone worker, or use `interact=1` with `observe=1` in the crew
file. A member can override the crew's interaction setting. The Crew window
then offers **Interact** for that worker. You can click possessions and bag
slots, split stacks, use item augment sockets, and answer the worker's
confirmation dialogs. The worker checks the zone, inventory revision, or
prompt identity before applying an action. The viewer refreshes from the
worker's inventory and dialog state.

The worker keeps its own plugins and scripts running. The graphical character's
plugins and scripts also keep receiving pulses and reading its original
connection while parked, and its connection still honours summons, zone-change
requests, and server position corrections in the background. Their windows and
overlays return with **Release**.
Controls tied to the graphical scene, such as navigation and keypresses,
are unavailable to the parked character. The viewer follows
live server packets and the worker's position and state about ten times a
second. Movement, chat, casting, bank and trade actions, and full character
control are outside this mode. The standalone `hailstone --drive-file F`
diagnostic viewer stays read-only.

### Control mode (always-headless authority)

`--drive-control` (or `control=1` in a crew) serves the same authenticated pipe for **full interactive control** over
the headless character's live `GameConnection`:

- **Headless stays the single authority:** the headless never freezes, never stops its plugins or scripts
  (its plugins keep pulsing continuously), never lends or closes its UDP/UCS sessions, and never tears down or
  rebuilds `GameConnection`.
- **One-way view stream + live actions:** on attach, the headless sends a compacted state snapshot (chunked in 1 MiB
  pieces when over 1 MiB) and streams live zone packets, chat lines (including UCS tells and plugin output), and local
  state (position, heading, stand state, vitals, auto-attack/fire, extended targets, inventory revisions, dialogs) to
  the graphical client's mirror `GameConnection`.
- **Full interactive control:** inventory/bank/trade/loot/merchant/augment clicks, targeting, combat toggles, casting,
  doors, ground objects, and slash commands execute semantically on the headless's live `GameConnection`, while other
  server-authoritative UI requests (AA, tasks, bazaar, guild, mail, merc, rewards, tradeskills, etc.) cross via a
  filtered packet forwarder. Manual WASD/mouse steering runs locally in the GUI for zero-latency feel and streams
  poses to the headless (temporarily pausing `Navigator` until manual input stops); otherwise the GUI smoothly follows
  the headless's own movement.
- **Remote plugin ImGui:** when `--drive-observe` or `--drive-control` is active, the headless creates a lightweight
  CPU-only Dear ImGui context (layout stored per character in `imgui-headless-<character>.ini`) and runs
  `automation.imgui(false)` only while a graphical viewer is attached. The GUI hides the parked character's plugin
  windows, forwards mouse/keyboard/text input to the headless (read-only in plain Observe), uploads on-demand RGBA32
  font atlas updates, resolves `PluginHostApi::spell_icon` draw commands locally against the GUI's `UiTextures` spell
  sheets without streaming sheet pixels, and composites the headless character's live plugin windows (such as a plugin's
  mini-UI, buff/song icons, and peer table) directly over the scene. `/crew` commands triggered by plugins on the headless (including clicking another
  member or the parked character in the automation's peer table) are forwarded back to the GUI.
- **Fearless switching and zone changes:** switching away, releasing, closing, or even crashing the GUI window simply
  closes the local pipe — the headless keeps playing without dropping a single tick or losing state. If the headless
  character zones while controlled, it pushes a fresh zone snapshot over the same pipe so the GUI loads the new zone
  automatically. The viewer's connection does not answer a server zone-change request itself (the headless owns
  zoning, and a second answer would reach the server as an unsolicited zone change); a same-zone move is still
  shown locally.

The snapshot is a **state**, not the whole session. The journal is reset at each zone connection, repeated updates
collapse to the latest per entity/slot (position and HP per spawn, appearance per spawn and type, buffs per entity and
slot, single-slot extended target updates by slot, the connection-wide profile/inventory/weather/target values), and
chat, pure visual packets, and transient interaction packets (casts, loot/trade/merchant dialogs, zone-change requests)
are not replayed. Authoritative client-side state (stand state, vitals, extended targets and `AutoAddHaters`, and the
`OP_ClientUpdate` / position-history sequence counters) travels alongside the journal so repeated takeovers and
releases keep movement, inventory, and automation in sync. A character logged in for hours in one zone therefore
attaches with a bounded snapshot.

The UCS (chat-server) connection is not one of the leased world/zone sessions. While a viewer drives, the headless
keeps pumping it (`pump_chat_server`), so channel chat, tells and mail still arrive, and on release it is moved to the
successor connection (`transfer_chat_server`) rather than logged out and back in. Outgoing `/1`../`/10` and `/join`
from the viewer go through the lent zone (`OP_ChannelMessage` channel 20), so the viewer needs no UCS session. A relay
add-on can forward other characters' chat into the window with `/crew relay <text>`, which appends a system line to
the current character's chat.

The relay and its mock-server test are in (`src/app/drive_control.*`, `tests/drive_control_test.cpp`). The
graphical client's `/crew` window offers two ways to drive a `control=1` file:

- **Control** shows the lease in this window. **Release** (or switching away) sends the state back. This window's
  character is parked, as with View: its scene is unloaded until the `CharacterView` refactor.
- **New window** starts `hailstone --drive-file <that file>` as a window of its own (through the box set's
  `ChildProcesses`). This window's character is untouched and keeps playing; the drive window is a normal
  `ClientApp` on the lease and hands it back on `/quit`, a dropped link or close, so the headless resumes.

Plugins and scripts can inspect `${Hailstone.Headless}` (`TRUE` under `hailstone_headless`, `FALSE` in the graphical
client) and `${Hailstone.ViewerConnected}` (`TRUE` while a graphical viewer is attached to the headless client).

## Resurrection and item clicks

A bot plugin can use `${Me.RezPending}` to find an actionable resurrection
offer after respawning at bind or while hovering. `/rez` accepts the offer
or selects the available resurrection destination.

`/notify <window> <child> <notification> [value]` is MacroQuest's window
notification command, added by this client (`game/window_notify.h`). With
a UI the stock window takes it as the player's click would — any child:
`leftmouseup`/`rightmouseup`, `listselect <row>`, `tabselect <page>`
(rows and pages 1-based). Without one, the buttons whose handler is a
single connection call still work while their window shows: trade accept
and cancel, loot all and done, a confirmation's Yes (only another
player's invite or translocate, from the expected requester when one is
named after the click, and with the outgoing trade side empty) and No,
the large dialog's OK/Yes/No, task decline (accept needs the list's
selection), bank auto and done, and the tribute activates. Those same
windows answer `${Window[<name>].Open}` from the connection's state, so
a script can check before it notifies. Everything else is refused as
needing the UI; a window joins the list with a row in
`game/window_notify.h`'s table and a case in the connection's fallback.

Item click reads use the equipment's own click effect first, followed by
the first clickable augment in socket order. Use the equipment's name or
slot to activate a socketed effect.

## Rules and consent

Server rules (`hailstone.cfg`, docs/plugins.md) apply exactly as in the
graphical client, through `Automation`'s policy sync. A compiled plugin in
the server's own folder needs the player's recorded yes for its bytes: there
is no window to ask with, so headless never answers the question itself. It
logs the pending consent once and the plugin stays unloaded; allow it from
the graphical client on that server first. A player's own plugins (such as
a C# host in `plugins/`) need no consent and load by the usual
`plugins.autoload` rules — headless loads every allowed one (`"*"`).
Player Lua scripts named in `hailstone.ini`'s `scripts.autoload` are also
started by headless when the server's rules allow them, matching the
graphical client. The setting is shared by all characters in this Hailstone
folder.

## Not wired yet (scaffold)

These report "unavailable" in the log instead of silently pretending:

- Door models in movement: no `WorldObjects` headless, so a closed door
  does not stop a walk and Navigator's door-in-the-way clicks do not
  trigger (see "Movement").
- Automatic skill rules from the graphical Ability Book, `/keypress` and `/face`.
  Headless plugins can look up and activate skills, disciplines and AAs through
  the same ability helpers as the graphical client.
- A crew member ends for good when it camps or fails: only a link
  death relaunches, and only in crew mode.

The open items are tracked in docs/todo.md ("Headless client") and
docs/unknowns.md.
