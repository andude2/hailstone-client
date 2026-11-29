-- Login: the client's login screen in this UI's look (hs.LoginScreen, app/lua_ui_pregame.cpp; a Hailstone screen, not
-- the original's). Built so a player does one thing at a time:
--   the top bar     Hailstone, the server played on (a list of the saved ones, Add a server, Manage servers), then
--                   Box set, Add-ons (with what waits there), Settings, this build (the updater's word on it, What's
--                   new) and Quit
--   the card        one card in the middle of the screen, and only one:
--                     Setup         the first start (view.firstStart: no login has gone through yet): the game
--                                   files, the server (the one eqhost.txt named, when it did) and the account, a
--                                   step each
--                     Characters    the characters seen on the server's accounts, the one played last picked; Play
--                                   logs in, picks its world and enters it (a password typed under the list when its
--                                   account has none saved)
--                     Account       username and password, the saved accounts as buttons above them, Remember me
--                                   (then Save my password), Log in
--                     Servers       the saved servers, each one's name, address, interface and files; Save, Delete
--                     Settings      the music, the interface, the game files, the texture pack
--                     Box set       the accounts that log in together, each in a window of its own, and what each
--                                   plays
--                     Add-ons       the store and the add-ons installed (docs/addons.md)
-- An error says what to do about it beside it: a server that does not answer offers its settings, a refused password
-- the field again (status.kind). Everything the client's own screen (ui/dev_screens.cpp login_screen) offers is here.
local API = hs.UI
local P = dofile("lib/pregame.lua")
local T = P.T
local C = T.color

local ENTER = ui.InputTextFlags.EnterReturnsTrue

local st = {
  frame = -10,        -- the frame the screen was last drawn (a gap: it appears again)
  mode = nil,         -- the sign-in card: "characters" or "account" (nil: picked as the screen appears)
  panel = nil,        -- nil (the sign-in card), "servers", "settings" or "boxset"
  setup = nil,        -- the first start's steps: { step = 1..3 }, nil when not setting up
  focusPass = false,  -- the password field takes the keyboard next frame
  focusUser = false,  -- the username field does
  notes = false,      -- What's new to open at the bar's level next frame
  tested = nil,       -- test.login as last applied
  notesTested = false,-- test.whatsnew applied
  packAtStart = nil,  -- the texture pack as the screen first showed it (a change is read at the next start)
}
local port = { active = false, text = "" } -- the Port field's own text while it is typed in (it may be empty then)
local forgetName = nil  -- the account the Forget question is about
local removeName = nil  -- the add-on the Remove question is about
local removeAsk = false -- a row's Remove was pressed: the question opens at the window's level
local addonTab = nil    -- the add-ons card's tab to select next frame ("store" or "mine"), nil: as it is
local testedTab = nil   -- test.addontab as last applied
local held = nil        -- the view drawn last frame: hs.LoginScreen gives true while it still holds (its revision)

-- (built once: tables and long texts made each frame are garbage the collector works through)
local CLOSE, DONE, LOOK, FORGET = { "Close" }, { "Done" }, { "Look" }, { "Forget" }
local NO_KEYRING_NOTE = "No system keyring was found (libsecret, the Credential Manager or the Keychain), so "
  .. "passwords are not saved."
local KEYRING_TIP = "Kept in your system's keyring once the server accepts it, never in Hailstone's folder. "
  .. "The box set needs it."
local PLUGIN_WARNING = "A plugin is a program: these permissions limit what it does through Hailstone, not what it "
  .. "can do on your computer. Install only plugins you trust."
local TOOL_WARNING = "A tool is a program of its own: it runs on your computer with your rights, outside Hailstone, "
  .. "which starts it when you ask. Install only tools you trust."
local UPSCALER_WARNING = "An upscaler runs inside Hailstone with your rights: it sees only the frames it upscales "
  .. "through Hailstone, but it is a program and can do anything on your computer. Install only upscalers you trust. "
  .. "Pick it under Options, Graphics, Upscaler; it starts the next time the game does."
local UI_TIP = "The look and layout of the game's windows on this server, kept with it. The screen changes to it now."
local DELETE_NOTE = "Its folder (the server's files, maps and the characters' files) moves to servers/.deleted/, from "
  .. "where it can be brought back by hand."
local ADDRESS_HINT = "login.example.com:5999"

local function packName(view, id)
  for _, p in ipairs(view.uiPacks) do
    if p.id == id then return p.name end
  end
  return id
end

local function serverName(view)
  if view.transient then return "Test login" end
  local sv = view.servers[view.selected]
  return sv and sv.name or "New server"
end

-- servers/<id>/assets of the server's files folder (the whole path is the tooltip).
local function shortPath(path)
  return path:match("([^/\\]+[/\\][^/\\]+[/\\][^/\\]+)[/\\]?$") or path
end

local function wrapped(text, col)
  ui.PushTextWrapPos(0)
  if col then ui.TextColored(col[1], col[2], col[3], 1, text) else ui.TextWrapped(text) end
  ui.PopTextWrapPos()
end

-- A text field showing the view's `key`; an edit goes to the client at once. Returns whether Enter was pressed.
local function field(view, id, key, hint, flags)
  local text, enter = ui.InputTextWithHint(id, hint, view[key], 256, (flags or 0) | ENTER)
  if text ~= view[key] then
    API.pregame.LoginSet(key, text)
    view[key] = text
    held = nil -- (written here: the next frame reads the client's view whole again)
  end
  return enter
end

-- The Port field: its own text while typed in, so it can be cleared to type another number.
local function portField(view)
  local shown = port.active and port.text or tostring(view.port)
  local text, enter = ui.InputTextWithHint("##port", "Port", shown, 5, ui.InputTextFlags.CharsDecimal | ENTER)
  port.active, port.text = ui.IsItemActive(), text
  local n = tonumber(text)
  if n and n ~= view.port then API.pregame.LoginSet("port", math.floor(n)) end
  return enter
end

-- The address and the port on one line ("host:port" typed in the address fills both: hs.LoginSet "host"). A name
-- that is only the address follows it (emptied: the address shows and is saved in its place).
local function addressFields(view, s)
  local follow, before = view.name ~= "" and view.name == view.host, view.host
  ui.SetNextItemWidth(ui.GetContentRegionAvail() - 78 * s)
  local enter = field(view, "##host", "host", ADDRESS_HINT)
  if follow and view.host ~= before then
    API.pregame.LoginSet("name", "")
    view.name = ""
  end
  P.Tip("The login server's address, as the server's website gives it. A port after a colon goes in Port.")
  ui.SameLine()
  ui.SetNextItemWidth(70 * s)
  return portField(view) or enter
end

-- A muted label level with the text of the field beside it (ImGui's AlignTextToFramePadding is not bound: the
-- card's frame padding is 5 * s).
local function label(text, s)
  local x, y = ui.GetCursorPos()
  ui.SetCursorPos(x, y + 5 * s)
  P.Muted(text)
end

-- A two-column row: a muted label, then the control (the rest of the width).
local function detail(text, s, draw)
  ui.TableNextRow()
  ui.TableNextColumn()
  label(text, s)
  ui.TableNextColumn()
  ui.SetNextItemWidth(-1)
  return draw()
end

local function beginDetails(id, s, labelW)
  if not ui.BeginTable(id, 2, ui.TableFlags.SizingFixedFit) then return false end
  ui.TableSetupColumn("label", ui.TableColumnFlags.WidthFixed, (labelW or 84) * s)
  ui.TableSetupColumn("value", ui.TableColumnFlags.WidthStretch, 0)
  return true
end

-- Whether the box set can show: a saved server with saved accounts.
local function canBox(view)
  return not view.transient and view.selected > 0 and #view.accounts > 0
end

local function openServers()
  st.panel = "servers"
  API.pregame.LoginSet("addonsOpen", false)
end

-- ---------------------------------------------------------------- the status line
-- The status, and the fix for an error beside it (status.kind): the server's settings when no server answered, the
-- password field again when the server refused it.
local function statusLine(view, s)
  P.Status(view.status, view.busy, s)
  local status = view.status
  if not status.error or view.busy then return end
  if status.kind == "connect" and not view.transient then
    if ui.Button(st.setup and "Check the address" or "Check the server's address") then
      if st.setup then st.setup.step = 2 else openServers() end
    end
    P.Tip("No login server answered at " .. view.host .. ":" .. view.port)
  elseif status.kind == "account" then
    if ui.Button("Type the password again") then
      if not st.setup then st.mode = "account" end
      API.pregame.LoginSet("password", "")
      st.focusPass = true
    end
  end
end

local function sessionButton(view, bh)
  if view.sessionTicketAvailable and not view.busy then
    if ui.Button("Sign in with session", -1, bh) then API.pregame.LoginDo("resume_token") end
    P.Tip("Use the session your launcher started, without a password")
  end
end

-- ---------------------------------------------------------------- the account form
-- The saved accounts as a row of buttons (the picked one in the accent colour); many of them: a list.
local function savedAccounts(view, s)
  if view.transient or #view.accounts == 0 then return end
  P.Muted("Saved accounts")
  if #view.accounts > 6 then
    ui.SetNextItemWidth(-1)
    if ui.BeginCombo("##accounts", view.username ~= "" and view.username or "Pick an account") then
      for _, a in ipairs(view.accounts) do
        ui.PushID(a.username)
        if ui.Selectable(a.username, a.username == view.username) then API.pregame.LoginDo("account", a.username) end
        P.Tip(a.passwordSaved and "Password saved" or "No password saved")
        ui.PopID()
      end
      ui.EndCombo()
    end
    return
  end
  local avail = ui.GetContentRegionAvail()
  local used = 0
  for i, a in ipairs(view.accounts) do
    local w = ui.CalcTextSize(a.username) + 16 * s
    if i > 1 and used + 8 * s + w <= avail then
      ui.SameLine(0, 8 * s)
      used = used + 8 * s + w
    else
      used = w
    end
    ui.PushID(a.username)
    local clicked
    if a.username == view.username then clicked = P.Primary(a.username, 0, 0, true)
    else clicked = ui.Button(a.username) end
    if clicked then
      API.pregame.LoginDo("account", a.username)
      st.focusPass = not a.passwordSaved
    end
    P.Tip(a.passwordSaved and "Password saved: one click and Log in" or "No password saved")
    ui.PopID()
  end
  ui.Dummy(0, 2 * s)
end

-- Remember me (the username in the server's accounts), then Save my password once it is ticked and there is a
-- keyring: ticking Remember me ticks both.
local function rememberRow(view, s)
  if view.transient then return end
  local v, changed = ui.Checkbox("Remember me", view.remember)
  if changed then
    if v then
      API.pregame.LoginSet("remember", true)
      if view.canSavePasswords then API.pregame.LoginSet("savePassword", true) end
    else
      API.pregame.LoginSet("savePassword", false)
      API.pregame.LoginSet("remember", false)
    end
  end
  P.Tip("Keep this account in the server's list, one click away next time.")
  if not view.canSavePasswords then
    wrapped(NO_KEYRING_NOTE, C.faint)
  elseif view.remember then
    ui.SameLine(0, 16 * s)
    local sv, ch = ui.Checkbox("Save my password", view.savePassword)
    if ch then API.pregame.LoginSet("savePassword", sv) end
    P.Tip(KEYRING_TIP)
  end
end

-- Username and password. Returns whether Enter was pressed in one of them.
local function credentials(view, appearing)
  local submit = false
  if (appearing and view.username == "") or st.focusUser then
    ui.SetKeyboardFocusHere()
    st.focusUser = false
  end
  ui.SetNextItemWidth(-1)
  submit = field(view, "##user", "username", "Username") or submit
  -- a saved account typed in full counts as picked (its saved password comes with it)
  if ui.IsItemDeactivatedAfterEdit() and view.password == "" and view.username ~= "" then
    API.pregame.LoginDo("account", view.username)
  end
  if (appearing and view.username ~= "" and view.password == "") or st.focusPass then
    ui.SetKeyboardFocusHere()
    st.focusPass = false
  end
  ui.SetNextItemWidth(-1)
  submit = field(view, "##pass", "password", "Password", ui.InputTextFlags.Password) or submit
  return submit
end

-- ---------------------------------------------------------------- the characters
-- "Level 50 CLR  ·  World"
local function characterLine(c)
  local who = c.level > 0 and string.format("Level %d %s", c.level, c.classes) or c.classes
  if c.world ~= "" then who = who .. "  \194\183  " .. c.world end
  return who
end

local function characterList(view, s)
  local _, lh = ui.CalcTextSize("Ag")
  local rowH = lh * 2 + 14 * s
  local shown = math.min(#view.characters, 6)
  ui.PushStyleVar(ui.StyleVar.ItemSpacing, 8 * s, 4 * s)
  ui.BeginChild("##quick", 0, shown * (rowH + 4 * s), false)
  for i, c in ipairs(view.characters) do
    ui.PushID(i)
    local clicked, double, x0, y0, x1 = P.Row("##row", view.quick == i, rowH, s)
    if clicked and view.quick ~= i then
      API.pregame.LoginSet("quick", i)
      -- its account in the fields: the password typed under the list is for it
      if c.account ~= view.username then API.pregame.LoginDo("account", c.account) end
      st.focusPass = not c.passwordSaved
    end
    if double and c.passwordSaved then API.pregame.LoginDo("play", i) end
    if ui.IsItemHovered() then
      ui.SetTooltip(string.format("%s on %s\nAccount %s%s", c.name, c.world, c.account,
        c.passwordSaved and "\nDouble-click to play" or "\nNo saved password: type it below, then Play."))
    end
    local tx = x0 + 14 * s
    T.Text(tx, y0 + 6 * s, c.name, C.text)
    T.Text(tx, y0 + 7 * s + lh, characterLine(c), C.muted, T.font.small)
    local right = x1 - 10 * s
    local pill = not c.passwordSaved and "needs password" or c.last and "last played" or nil
    if pill then
      ui.PushFont(T.font.tiny)
      local pw = ui.CalcTextSize(pill) + 12 * s
      ui.PopFont()
      P.Pill(right - pw, y0 + 7 * s, pill, c.passwordSaved and C.accent or C.gold, s)
    end
    T.Text(right, y0 + 7 * s + lh, c.account, C.faint, T.font.small, "right")
    ui.PopID()
  end
  ui.EndChild()
  ui.PopStyleVar()
end

local function crewButtons(view, s, bh, canLogin, playing)
  if not view.hasCrewIni then return end
  ui.Dummy(0, 2 * s)
  local onlyW = ui.CalcTextSize("Crew only") + 18 * s
  local gap = 6 * s
  local loginW = math.max(80 * s, ui.GetContentRegionAvail() - onlyW - gap)
  ui.BeginDisabled(not canLogin)
  if ui.Button((playing and "Play" or "Log in") .. " + crew.ini", loginW, bh) then
    API.pregame.LoginDo("loginWithCrew")
  end
  ui.EndDisabled()
  ui.SameLine(0, gap)
  if ui.Button("Crew only", onlyW, bh) then API.pregame.LoginDo("launchCrew") end
  P.Tip("Launch the headless crew from:\n" .. (view.crewIni or "crew.ini"))
end

local function charactersCard(view, s, bh)
  P.Title("Welcome back", serverName(view), s)
  ui.BeginDisabled(view.busy)
  characterList(view, s)
  local q = view.characters[view.quick]
  local submit = false
  if q and not q.passwordSaved then
    ui.Dummy(0, 2 * s)
    P.Muted("Password for " .. q.account)
    if st.focusPass then
      ui.SetKeyboardFocusHere()
      st.focusPass = false
    end
    ui.SetNextItemWidth(-1)
    submit = field(view, "##pass", "password", "Password", ui.InputTextFlags.Password)
  end
  ui.Dummy(0, 4 * s)
  local canPlay = q ~= nil and not view.busy and (q.passwordSaved or view.password ~= "")
  if P.Primary(q and ("Play " .. q.name) or "Pick a character", -1, bh * 1.2, canPlay) then submit = true end
  -- Enter plays the picked character (the arrows pick another) while nothing is typed in
  local io = ui.GetIO()
  if not io.typing and ui.IsWindowFocused() then
    if ui.IsKeyPressed(ui.Key.Enter) then submit = true end
    local n = #view.characters
    if n > 0 and ui.IsKeyPressed(ui.Key.DownArrow) then API.pregame.LoginSet("quick", view.quick % n + 1) end
    if n > 0 and ui.IsKeyPressed(ui.Key.UpArrow) then API.pregame.LoginSet("quick", (view.quick - 2) % n + 1) end
  end
  if submit and canPlay then API.pregame.LoginDo("play") end
  crewButtons(view, s, bh, canPlay, true)
  ui.EndDisabled()
  statusLine(view, s)
  sessionButton(view, bh)
  ui.Dummy(0, 2 * s)
  ui.BeginDisabled(view.busy)
  if P.Link("Log in with another account") then
    st.mode = "account"
    st.focusUser = true
  end
  P.Tip("Type a username and password, then pick the world and the character")
  ui.EndDisabled()
end

local function accountCard(view, s, bh, appearing)
  P.Title("Log in", serverName(view), s)
  local submit = false
  ui.BeginDisabled(view.busy)
  if view.transient then
    P.Muted("Server")
    submit = addressFields(view, s) or submit
    ui.Dummy(0, 2 * s)
  end
  savedAccounts(view, s)
  submit = credentials(view, appearing) or submit
  rememberRow(view, s)
  ui.Dummy(0, 4 * s)
  if P.Primary("Log in", -1, bh * 1.2, view.ready) then submit = true end
  if submit and view.ready then API.pregame.LoginDo("login") end
  crewButtons(view, s, bh, view.ready, false)
  ui.EndDisabled()
  statusLine(view, s)
  sessionButton(view, bh)
  if #view.characters > 0 then
    ui.Dummy(0, 2 * s)
    ui.BeginDisabled(view.busy)
    if P.Link("Back to your characters") then st.mode = "characters" end
    ui.EndDisabled()
  end
end

-- ---------------------------------------------------------------- the first start
local STEPS = { "Game files", "Server", "Account" }

-- "1 Game files   2 Server   3 Account": the steps done in green, this one in the accent colour.
local function stepper(step, s)
  for i, name in ipairs(STEPS) do
    if i > 1 then ui.SameLine(0, 18 * s) end
    local col = i < step and C.good or i == step and C.accent or C.faint
    ui.TextColored(col[1], col[2], col[3], 1, string.format("%d  %s", i, name))
  end
  ui.Dummy(0, 4 * s)
end

local function gameFolderPicker(view)
  local current = view.gameFolders[1]
  if not current then
    wrapped("No game files are picked yet.", C.danger)
  else
    ui.TextColored(C.text[1], C.text[2], C.text[3], 1, current.label)
    ui.PushTextWrapPos(0)
    P.Faint(current.path)
    ui.PopTextWrapPos()
  end
  if view.gameFolderFixed then
    P.Faint("Set by --game-dir or EQ_GAME_DIR.")
    return
  end
  if #view.gameFolders > 1 then
    ui.SetNextItemWidth(-1)
    if ui.BeginCombo("##recentgame", "Use one used before") then
      for i, f in ipairs(view.gameFolders) do
        if i > 1 then
          ui.PushID(i)
          ui.BeginDisabled(not f.usable)
          if ui.Selectable(f.label .. "  \194\183  " .. f.path, false) then API.pregame.LoginDo("gameFolder", i) end
          ui.EndDisabled()
          if not f.usable then P.Tip("Not usable now: it is gone or changed since") end
          ui.PopID()
        end
      end
      ui.EndCombo()
    end
  end
  if ui.Button("Use another folder...") then API.pregame.LoginDo("browse") end
end

local function setupCard(view, s, bh, appearing)
  local step = st.setup.step
  P.Title("Welcome to Hailstone", "Three steps and you are in", s)
  stepper(step, s)
  ui.BeginDisabled(view.busy)
  if step == 1 then
    P.Heading("Your game files")
    wrapped("Hailstone plays with your own EverQuest files, RoF2 or live. It never changes anything in that folder.")
    ui.Dummy(0, 2 * s)
    gameFolderPicker(view)
    ui.Dummy(0, 6 * s)
    if P.Primary("Next", -1, bh, view.gameFolders[1] ~= nil) then st.setup.step = 2 end
  elseif step == 2 then
    P.Heading("Your server")
    wrapped(view.host ~= "" and ("This server is filled in already. Keep it, or type the login address your server "
      .. "gives on its website, such as " .. ADDRESS_HINT .. ".")
      or ("Type the login address your server gives on its website, such as " .. ADDRESS_HINT .. "."))
    ui.Dummy(0, 2 * s)
    local next = false
    if beginDetails("##setupserver", s, 70) then
      detail("Address", s, function() next = addressFields(view, s) or next end)
      detail("Name", s, function()
        field(view, "##name", "name", view.host ~= "" and view.host or "Optional: how the list shows it")
      end)
      ui.EndTable()
    end
    ui.Dummy(0, 6 * s)
    if ui.Button("Back", 90 * s, bh) then st.setup.step = 1 end
    ui.SameLine()
    if P.Primary("Next", -1, bh, view.host ~= "") then next = true end
    if next and view.host ~= "" then
      API.pregame.LoginDo("save") -- (a folder for its own files is made with it)
      st.setup.step = 3
      st.focusUser = true
    end
  else
    P.Heading("Your account")
    wrapped("The username and password you made for " .. serverName(view) .. ".")
    ui.Dummy(0, 2 * s)
    local submit = credentials(view, appearing)
    rememberRow(view, s)
    ui.Dummy(0, 6 * s)
    if ui.Button("Back", 90 * s, bh * 1.2) then st.setup.step = 2 end
    ui.SameLine()
    if P.Primary("Log in", -1, bh * 1.2, view.ready) then submit = true end
    if submit and view.ready then API.pregame.LoginDo("login") end
  end
  ui.EndDisabled()
  statusLine(view, s)
  ui.Dummy(0, 2 * s)
  ui.BeginDisabled(view.busy)
  if P.Link("Skip setup") then
    st.setup = nil
    st.mode = "account"
  end
  P.Tip("Go to the usual login screen; Settings and the server list have everything set up here")
  ui.EndDisabled()
end

-- ---------------------------------------------------------------- servers
-- The UI pack the server is played with (hs.LoginSet "ui"): the screen changes to it at once, and a saved server
-- keeps it at once.
local function interfaceCombo(view)
  if ui.BeginCombo("##ui", packName(view, view.ui)) then
    for _, p in ipairs(view.uiPacks) do
      ui.PushID(p.id)
      local available = p.available ~= false
      ui.BeginDisabled(not available)
      if ui.Selectable(p.name, p.id == view.ui) and available and p.id ~= view.ui then API.pregame.LoginSet("ui", p.id) end
      ui.EndDisabled()
      P.Tip((p.description or "") .. "\nMade for: " .. p.input
        .. (available and "" or "\nUnavailable: " .. (p.reason or "")))
      ui.PopID()
    end
    ui.EndCombo()
  end
  P.Tip(UI_TIP)
end

local function serverDetails(view, s)
  local picked = view.selected > 0
  local sv = view.servers[view.selected]
  local changed = not picked or sv.name ~= view.name or sv.host ~= view.host or sv.port ~= view.port
  P.Heading(picked and view.name ~= "" and view.name or picked and view.host or "New server")
  if beginDetails("##server", s, 74) then
    detail("Name", s, function() field(view, "##name", "name", view.host ~= "" and view.host or "Server name") end)
    detail("Address", s, function() addressFields(view, s) end)
    detail("Interface", s, function() interfaceCombo(view) end)
    detail("Files", s, function()
      local x, y = ui.GetCursorPos()
      ui.SetCursorPos(x, y + 5 * s) -- (level with the label)
      if picked then
        ui.PushTextWrapPos(0)
        P.Faint(shortPath(view.assetsDir))
        ui.PopTextWrapPos()
        P.Tip(view.assetsDir .. "\nThe server's own client files, found before the game files.")
        if ui.SmallButton("Open folder") then API.pregame.LoginDo("openAssets") end
      else
        wrapped("A folder for the server's own files is made when it is saved.", C.faint)
      end
    end)
    ui.EndTable()
  end
  ui.Dummy(0, 2 * s)
  local label = picked and "Save changes" or "Save server"
  if P.Primary(label, 0, 0, view.host ~= "" and changed) then API.pregame.LoginDo("save") end
  if picked then
    ui.SameLine()
    if P.Danger("Delete server", 0, 0, true) then ui.OpenPopup("##deleteserver") end
    if changed then
      ui.SameLine()
      local x, y = ui.GetCursorPos()
      ui.SetCursorPos(x, y + 5 * s)
      P.Faint("Not saved yet")
    end
  end
  if P.Confirm("##deleteserver", string.format("Delete \"%s\"?", serverName(view)), DELETE_NOTE, "Delete", s) then
    API.pregame.LoginDo("delete")
  end
end

local function serversCard(view, s, bh)
  P.Title("Servers", "The servers you play on", s)
  ui.BeginDisabled(view.busy)
  if ui.BeginTable("##serverslayout", 2, ui.TableFlags.SizingFixedFit) then
    ui.TableSetupColumn("list", ui.TableColumnFlags.WidthFixed, 170 * s)
    ui.TableSetupColumn("details", ui.TableColumnFlags.WidthStretch, 0)
    ui.TableNextRow()
    ui.TableNextColumn()
    for i, sv in ipairs(view.servers) do
      ui.PushID(i)
      if ui.Selectable(sv.name, i == view.selected) and i ~= view.selected then API.pregame.LoginDo("select", i) end
      P.Tip(sv.host .. ":" .. sv.port)
      ui.PopID()
    end
    if #view.servers > 0 then ui.Separator() end
    if ui.Selectable("+ Add a server", view.selected <= 0) and view.selected > 0 then API.pregame.LoginDo("new") end
    ui.TableNextColumn()
    serverDetails(view, s)
    ui.EndTable()
  end
  ui.EndDisabled()
  P.Status(view.status, view.busy, s)
  P.AlignRight(P.ButtonsWidth(DONE, s))
  if ui.Button("Done") then st.panel = nil end
end

-- ---------------------------------------------------------------- settings
-- The texture pack (hs.Option "texture_pack", display.texture_folder; the Options window's Textures row too): Off,
-- then each folder of Hailstone's textures/, such as a pack Hailstone Texture Studio built. Read at the next start:
-- textures already loaded stay as they are.
local function texturePack(s)
  local pack = API.settings.Option("texture_pack")
  if pack == nil then return end
  st.packAtStart = st.packAtStart or pack
  detail("Textures", s, function()
    local choices = API.settings.OptionChoices("texture_pack")
    if ui.BeginCombo("##texture_pack", choices[pack + 1] or "A folder of its own") then
      for i, name in ipairs(choices) do
        if ui.Selectable(name, i == pack + 1) and i ~= pack + 1 then API.settings.SetOption("texture_pack", i - 1) end
      end
      ui.EndCombo()
    end
    P.Tip("Replacement textures from a folder of Hailstone's textures folder, such as a pack Texture Studio built. "
      .. "Off: the game's own.")
    if pack ~= st.packAtStart then P.Faint("Used from the next start") end
  end)
end

local function settingsCard(view, s, bh)
  P.Title("Settings", "This computer's, for every server", s)
  ui.BeginDisabled(view.busy)
  if beginDetails("##settings", s, 84) then
    detail("Music", s, function()
      local v, changed = ui.Checkbox("##music", view.music)
      if changed then API.pregame.LoginSet("music", v) end
      ui.SameLine()
      P.Faint("On the login, server and character screens")
    end)
    if not view.transient then
      detail("Interface", s, function()
        interfaceCombo(view)
        P.Faint("Kept with " .. serverName(view))
      end)
    end
    if view.gameFolders[1] then
      detail("Game files", s, function()
        local current = view.gameFolders[1]
        if view.gameFolderFixed then
          label(current.label, s)
          P.Tip(current.path .. "\nSet by --game-dir or EQ_GAME_DIR.")
          return
        end
        if ui.BeginCombo("##gamefiles", current.label) then
          for i, f in ipairs(view.gameFolders) do
            ui.PushID(i)
            ui.BeginDisabled(not f.usable)
            if ui.Selectable(f.label, i == 1) and i ~= 1 then API.pregame.LoginDo("gameFolder", i) end
            ui.EndDisabled()
            P.Tip(f.path .. (f.usable and "" or "\nNot usable now: see Browse."))
            ui.PopID()
          end
          ui.Separator()
          if ui.Selectable("Browse...") then API.pregame.LoginDo("browse") end
          ui.EndCombo()
        end
        P.Tip("The EverQuest files to play with, RoF2 or live: " .. current.path .. "\nA server's own files go over them.")
      end)
    end
    texturePack(s)
    ui.EndTable()
  end
  ui.EndDisabled()
  P.Status(view.status, view.busy, s)
  P.AlignRight(P.ButtonsWidth(DONE, s))
  if ui.Button("Done") then st.panel = nil end
end

-- ---------------------------------------------------------------- the box set
-- What an account plays in a box login: its character (and that one's world), else character select on a world.
local function characterLabel(c)
  local who = c.level > 0 and string.format("  \194\183  %d %s", c.level, c.classes) or ""
  return c.name .. who .. "  \194\183  " .. c.world
end

local function boxPlays(a)
  if a.character ~= "" then
    for _, c in ipairs(a.characters) do
      if c.name == a.character and (a.world == "" or c.world == a.world) then return characterLabel(c) end
    end
    return a.character
  end
  return a.world ~= "" and ("Character select on " .. a.world) or "Character select, the world played last"
end

local function boxPlaysPicker(view, a, width)
  ui.SetNextItemWidth(width)
  if ui.BeginCombo("##plays", boxPlays(a), ui.ComboFlags.HeightLarge) then
    for j, c in ipairs(a.characters) do
      ui.PushID(j)
      if ui.Selectable(characterLabel(c), c.name == a.character and c.world == a.world) then
        API.pregame.LoginDo("character", a.username, c.name)
      end
      ui.PopID()
    end
    if #a.characters > 0 then ui.Separator() end
    ui.TextDisabled("Pick at character select:")
    if ui.Selectable("  on the world played last", a.character == "" and a.world == "") then
      API.pregame.LoginDo("world", a.username, "")
      API.pregame.LoginDo("character", a.username, "")
    end
    for _, w in ipairs(view.worlds) do
      ui.PushID(w)
      if ui.Selectable("  on " .. w, a.character == "" and a.world == w) then
        API.pregame.LoginDo("world", a.username, w)
        API.pregame.LoginDo("character", a.username, "") -- (the world alone picks its character: none here)
      end
      ui.PopID()
    end
    if #view.worlds == 0 then ui.TextDisabled("  (the worlds show once this server has listed them)") end
    ui.EndCombo()
  end
end

local function boxSetCard(view, s, bh)
  P.Title("Box set", "Several accounts at once, each in its own window", s)
  wrapped("Tick the accounts to play. The first plays in this window; each other opens a Hailstone window of its own "
    .. "and enters its character.", C.muted)
  ui.Dummy(0, 4 * s)
  ui.BeginDisabled(view.busy)
  local first = nil -- the first ticked account: it plays in this window
  for _, a in ipairs(view.accounts) do if a.box and not first then first = a.username end end
  local forget = nil
  for _, a in ipairs(view.accounts) do
    ui.PushID(a.username)
    local x0, y0 = ui.GetCursorScreenPos()
    local w = ui.GetContentRegionAvail()
    ui.Indent(10 * s)
    ui.Dummy(0, 2 * s)
    ui.BeginDisabled(not a.canBox)
    local v, changed = ui.Checkbox("##box", a.box)
    if changed then API.pregame.LoginDo("box", a.username, v) end
    ui.EndDisabled()
    ui.SameLine()
    local x, y = ui.GetCursorPos()
    ui.SetCursorPos(x, y + 2 * s)
    ui.PushFont(T.font.large)
    ui.TextColored(C.text[1], C.text[2], C.text[3], 1, a.username)
    ui.PopFont()
    -- what the tick does now, at the row's right
    local _, py = ui.GetItemRect()
    local pill, col
    if not a.canBox then pill, col = "needs a saved password", C.gold
    elseif a.box then pill, col = a.username == first and "this window" or "new window", C.accent end
    if pill then
      ui.PushFont(T.font.tiny)
      local pw = ui.CalcTextSize(pill) + 12 * s
      ui.PopFont()
      P.Pill(x0 + w - pw - 10 * s, py + 3 * s, pill, col, s)
    end
    if a.canBox then
      P.Muted("Plays")
      ui.SameLine()
      boxPlaysPicker(view, a, ui.GetContentRegionAvail() - P.ButtonsWidth(FORGET, s) - 18 * s)
      P.Tip("The character this account enters; or pick it yourself at character select")
    else
      ui.PushTextWrapPos(x0 + w - 10 * s - ui.GetWindowPos())
      P.Faint("Log in with it once with Remember me and Save my password ticked.")
      ui.PopTextWrapPos()
    end
    ui.SameLine()
    if ui.SmallButton("Forget") then forget = a.username end
    P.Tip("Forget this account and its saved password")
    ui.Unindent(10 * s)
    ui.Dummy(0, 2 * s)
    local _, y1 = ui.GetCursorScreenPos()
    local B = a.box and C.accent or C.frameBorder
    ui.DrawRect(x0, y0, x0 + w, y1 - 2 * s, B[1], B[2], B[3], a.box and 0.6 or 1, 6 * s, 1)
    ui.Dummy(0, 4 * s)
    ui.PopID()
  end
  ui.EndDisabled()
  if forget then
    forgetName = forget
    ui.OpenPopup("##forgetaccount")
  end
  ui.Dummy(0, 2 * s)
  local n = view.boxCount
  local playLabel = n == 0 and "Tick the accounts to play" or n == 1 and "Play 1 account" or string.format("Play %d accounts", n)
  if P.Primary(playLabel .. "###loginbox", -1, bh * 1.2, view.boxReady and not view.busy) then
    API.pregame.LoginDo("loginBox")
    st.panel = nil
  end
  if view.headlessAvailable then
    ui.BeginDisabled(view.busy or not view.boxReady)
    if ui.Button("Play box set headless", -1, bh) then
      API.pregame.LoginDo("loginBoxHeadless")
      st.panel = nil
    end
    ui.EndDisabled()
  end
  P.Status(view.status, view.busy, s)
  P.AlignRight(P.ButtonsWidth(CLOSE, s))
  if ui.Button("Close") then st.panel = nil end

  -- (in this card: the question opens from its Forget buttons)
  if P.Confirm("##forgetaccount", string.format("Forget %s on this server?", forgetName or ""),
      "Its saved password leaves the system keyring.", "Forget", s) and forgetName then
    API.pregame.LoginDo("forget", forgetName)
  end
end

-- ---------------------------------------------------------------- add-ons
-- The add-on manager (view.addons, docs/addons.md): a GitHub link, the install card of the add-on it names with
-- what it asks to do, and every script and plugin. The server's own are listed with nothing that removes or stops
-- them: the server sends them at each login and they always run there.
local function bullets(list, s)
  for _, line in ipairs(list) do ui.BulletText(line) end
end

local function offerCard(o, s, bh)
  ui.Dummy(0, 4 * s)
  P.Heading(string.format("%s %s", o.name, o.version))
  P.Muted(string.format("A %s%s, from %s", o.autoload and "managed add-on" or o.kind, o.author ~= "" and (" by " .. o.author) or "", o.source))
  ui.PushTextWrapPos(0)
  if o.description ~= "" then ui.TextWrapped(o.description) end
  if o.autoload then ui.TextWrapped("Starts automatically when enabled. Manage it from My add-ons.") end
  if o.installedVersion ~= "" then P.Faint("Installed now: " .. o.installedVersion) end
  if (o.neededBy or "") ~= "" then P.Faint(o.neededBy .. " names it: install it only if you want it too.") end
  if o.kind ~= "tool" and o.kind ~= "upscaler" and o.kind ~= "ui" then
    ui.Text("It asks to:")
    bullets(o.caps, s)
  end
  if o.needs and #o.needs > 0 then
    ui.Text("Other add-ons:")
    bullets(o.needs, s)
  end
  P.Faint(o.key ~= "" and ("Signed with key " .. o.key .. ": later versions must carry the same key.")
    or "Not signed: later versions come from whoever controls the repository.")
  if o.kind == "ui" then
    ui.TextColored(C.gold[1], C.gold[2], C.gold[3], 1, "Full client interface access")
    ui.TextWrapped("A UI pack can call host interface, account and game actions. Install only interfaces you trust.")
  elseif o.kind == "plugin" or o.kind == "tool" or o.kind == "upscaler" then
    ui.TextColored(C.gold[1], C.gold[2], C.gold[3], 1, o.kind == "tool" and TOOL_WARNING
      or o.kind == "upscaler" and UPSCALER_WARNING or PLUGIN_WARNING)
  end
  if o.older then
    ui.TextColored(C.gold[1], C.gold[2], C.gold[3], 1, string.format(
      "This is an older version than the one installed (%s): installing it goes back to %s.",
      o.installedVersion, o.version))
  end
  if o.blocked ~= "" then ui.TextColored(C.danger[1], C.danger[2], C.danger[3], 1, o.blocked) end
  ui.PopTextWrapPos()
  ui.Dummy(0, 2 * s)
  local label = o.older and "Install the older version" or (o.installedVersion == "" and "Install" or "Install this version")
  if P.Primary(label, 0, bh, o.blocked == "") then
    API.pregame.LoginDo("addonInstall", o.older and "older" or nil)
    addonTab = "mine" -- (where it shows up, with its progress)
  end
  ui.SameLine()
  if ui.Button("Cancel") then API.pregame.LoginDo("addonCancel") end
  ui.SameLine()
  if ui.Button("Repository") then API.pregame.LoginDo("addonPage") end
  P.Tip(o.page)
end

local function addonRow(a, r, s, busy)
  ui.PushID(r.group .. ":" .. r.name)
  local label = r.name .. (r.version ~= "" and (" " .. r.version) or "") .. "  \194\183  " .. (r.managed and "add-on" or r.kind)
  if r.state ~= "" and r.state ~= "uptodate" and r.state ~= "idle" then label = label .. "  \194\183  " .. r.state end
  if ui.TreeNode(label .. "##row") then
    ui.PushTextWrapPos(0)
    if r.description ~= "" then ui.TextWrapped(r.description) end
    if r.source ~= "" then P.Faint("from " .. r.source .. (r.signed and ", signed" or "")) end
    if r.stateText ~= "" then
      local col = (r.state == "failed" or r.state == "blocked") and C.danger or C.accent
      ui.TextColored(col[1], col[2], col[3], 1, r.stateText)
    end
    if #r.caps > 0 then
      P.Muted("May:")
      bullets(r.caps, s)
    end
    if #r.newCaps > 0 then
      P.Muted("The new version also asks to:")
      bullets(r.newCaps, s)
    end
    if #r.modified > 0 then P.Faint(string.format("You changed %d of its files.", #r.modified)) end
    if r.note ~= "" then P.Faint(r.note) end
    ui.PopTextWrapPos()
    if r.canStart then
      if P.Primary("Start", 0, 0, true) then API.pregame.LoginDo("addonStart", r.name) end
      P.Tip("Start " .. r.name .. " (it opens a window of its own)")
      ui.SameLine()
    end
    if r.group == "installed" then
      if r.managed then
        ui.BeginDisabled(busy == true)
        local enabled, changedEnabled = ui.Checkbox("Enabled", r.enabled)
        if changedEnabled then API.pregame.LoginDo("addonEnabled", r.name, enabled) end
        ui.EndDisabled()
        ui.TextDisabled("Starts automatically when this server allows it.")
      end
      local v, changed = ui.Checkbox("Update by itself", r.autoUpdate)
      if changed then API.pregame.LoginDo("addonAuto", r.name, v) end
      P.Tip("Install newer versions at start when they ask for nothing more")
      if r.canUpdate then
        ui.SameLine()
        local what = r.state == "approval" and "Approve and update" or r.state == "modified" and "Update anyway"
          or r.state == "failed" and "Try again" or "Update"
        if ui.Button(what) then API.pregame.LoginDo("addonUpdate", r.name) end
      end
      if r.page ~= "" then
        ui.SameLine()
        if ui.Button("Repository") then API.pregame.LoginDo("addonPage", r.name) end
        P.Tip(r.page)
      end
      ui.SameLine()
      ui.BeginDisabled(not r.canRemove)
      if ui.Button("Remove") then
        removeName = r.name
        removeAsk = true -- (opened beside its BeginPopup: this row's ID scope would give the popup another ID)
      end
      ui.EndDisabled()
    end
    -- the server's compiled plugin: the player's word on it (docs/plugins.md "The server's compiled plugins ask first")
    if r.consent == "allowed" then
      if ui.Button("Don't allow it any more") then API.pregame.LoginDo("addonRevoke", r.name) end
      P.Tip("It stops running on this server; the server's features that need it go too")
      ui.SameLine()
    elseif r.consent == "denied" then
      if ui.Button("Ask me again") then API.pregame.LoginDo("addonAskAgain", r.name) end
      P.Tip("Your next visit asks again whether it may run")
      ui.SameLine()
    end
    if r.folder ~= "" then
      if r.group == "installed" then ui.SameLine() end
      if ui.Button("Open folder") then API.pregame.LoginDo("addonFolder", r.name) end
    end
    ui.TreePop()
  end
  ui.PopID()
end

local ADDON_GROUPS = { { "installed", "Installed" }, { "manual", "In your folders" }, { "server", "" } }

-- The link field: an add-on found somewhere else than the store.
local function linkField(a, s)
  ui.SetNextItemWidth(-(P.ButtonsWidth(LOOK, s) + 8 * s))
  local text, enter = ui.InputTextWithHint("##addonlink", "https://github.com/owner/repo", a.link, 400, ENTER)
  if text ~= a.link then
    API.pregame.LoginSet("addonLink", text)
    a.link = text
    held = nil
  end
  P.Tip("Paste a link to an add-on's GitHub repository, a release of it or a branch")
  ui.SameLine()
  if (P.Primary("Look", 0, 0, not a.inspecting and a.link ~= "") or enter) and not a.inspecting then
    API.pregame.LoginDo("addonInspect")
  end
end

-- An add-on of the store (view.addons.store, docs/addons.md "Finding add-ons"): its name and kind, the servers it is
-- made for, what it does, and Install (its install card: nothing is installed until the player says yes there).
local STORE_LOOK_TIP = "What it is and what it asks to do: nothing is installed yet"
local function storeItem(a, it, s, lh)
  ui.PushID("store:" .. it.source)
  local x0, y0 = ui.GetCursorScreenPos()
  local w = ui.GetContentRegionAvail()
  ui.Indent(10 * s)
  ui.Dummy(0, 2 * s)
  ui.PushFont(T.font.large)
  ui.TextColored(C.text[1], C.text[2], C.text[3], 1, it.name)
  ui.PopFont()
  local kind = (it.kind == "plugin" or it.kind == "script" or it.kind == "tool" or it.kind == "upscaler"
    or it.kind == "ui") and it.kind or nil
  if kind or it.worlds ~= "" then
    ui.SameLine()
    local px, py = ui.GetCursorScreenPos()
    local pw = 0
    if kind then pw = P.Pill(px, py + 3 * s, kind, C.accent, s) + 6 * s end
    if it.worlds ~= "" then P.Pill(px + pw, py + 3 * s, "for " .. it.worlds, C.gold, s) end
    ui.NewLine()
  end
  ui.PushTextWrapPos(x0 + w - 10 * s - ui.GetWindowPos())
  if it.description ~= "" then ui.TextWrapped(it.description) end
  local by = {}
  if it.version ~= "" then by[#by + 1] = "version " .. it.version end
  if it.author ~= "" then by[#by + 1] = "by " .. it.author end
  if #by > 0 then P.Faint(table.concat(by, "  \194\183  ")) end
  if it.state == "unavailable" then
    ui.TextColored(C.danger[1], C.danger[2], C.danger[3], 1, it.problem)
  end
  ui.PopTextWrapPos()
  local busy = a.inspecting or not a.available
  if it.state == "install" then
    if P.Primary("Install", 0, 0, not busy) then API.pregame.LoginDo("addonStoreLook", it.source) end
    P.Tip(STORE_LOOK_TIP)
  elseif it.state == "update" then
    if P.Primary("Update to " .. it.version, 0, 0, not busy) then API.pregame.LoginDo("addonStoreLook", it.source) end
    P.Tip("You have " .. it.installedVersion .. ". " .. STORE_LOOK_TIP)
  elseif it.state == "installed" then
    ui.TextColored(C.good[1], C.good[2], C.good[3], 1, "Installed: version " .. it.installedVersion)
  elseif it.state == "manual" then
    P.Faint("One of this name is in your folders already.")
  end
  ui.Unindent(10 * s)
  ui.Dummy(0, 2 * s)
  local _, y1 = ui.GetCursorScreenPos()
  ui.DrawRect(x0, y0, x0 + w, y1 - 4 * s, C.frameBorder[1], C.frameBorder[2], C.frameBorder[3], 1, 6 * s, 1)
  ui.Dummy(0, 2 * s)
  ui.PopID()
end

local function storeTab(a, s, lh)
  if a.available and not a.browsed and not a.browsing then API.pregame.LoginDo("addonBrowse") end
  ui.BeginChild("##addonstore", 0, 19 * lh, false)
  if a.browsing then
    P.Spinner(lh / 2, s)
    ui.SameLine()
    P.Muted("Finding add-ons...")
  elseif not a.available then
    ui.PushTextWrapPos(0)
    P.Faint(a.whyOff)
    ui.PopTextWrapPos()
  elseif #a.store == 0 then
    ui.PushTextWrapPos(0)
    P.Faint(a.storeError ~= "" and a.storeError or "No add-ons are listed yet.")
    ui.PopTextWrapPos()
  else
    for _, it in ipairs(a.store) do storeItem(a, it, s, lh) end
  end
  ui.EndChild()
  if a.available then
    P.Muted("Have a link to an add-on from somewhere else?")
    linkField(a, s)
  end
end

local function mineTab(a, s, lh, busy)
  local groups = ADDON_GROUPS
  groups[3][2] = a.server ~= "" and ("From " .. a.server) or "From this server"
  ui.BeginChild("##addonlist", 0, 19 * lh, false)
  local any = false
  for _, g in ipairs(groups) do
    local first = true
    for _, r in ipairs(a.rows) do
      if r.group == g[1] then
        if first then
          P.Heading(g[2])
          first = false
        end
        any = true
        addonRow(a, r, s, busy)
      end
    end
  end
  if not any then P.Faint("No scripts or plugins yet. Find some in the Find add-ons tab.") end
  ui.EndChild()
  if a.available then
    if ui.Button("Check for updates") then API.pregame.LoginDo("addonCheck") end
    P.Tip("Look for newer versions of your add-ons now")
  end
end

local function addonsCard(view, s, bh, standalone)
  local a = view.addons
  P.Title("Add-ons", "Extra windows and features for Hailstone", s)
  if standalone then
    P.AlignRight(P.ButtonsWidth(CLOSE, s))
    if ui.Button("Close") then API.pregame.LoginSet("addonsOpen", false) end
  end
  P.Status(a.status, a.inspecting, s)
  if a.offer then
    offerCard(a.offer, s, bh)
    ui.Dummy(0, 4 * s)
  end
  local _, lh = ui.CalcTextSize("Ag")
  -- testing: test.addontab = store or mine in ui/settings/modern.txt picks that tab, for screenshots and the tests
  local test = T.Setting("test.addontab")
  if test and test ~= "" and test ~= testedTab then addonTab = test end
  testedTab = test
  if ui.BeginTabBar("##addontabs") then
    if ui.BeginTabItem("Find add-ons", addonTab == "store" and ui.TabItemFlags.SetSelected or 0) then
      storeTab(a, s, lh)
      ui.EndTabItem()
    end
    local mine = 0
    for _, r in ipairs(a.rows) do if r.group == "installed" then mine = mine + 1 end end
    local label = mine > 0 and string.format("My add-ons (%d)###mine", mine) or "My add-ons###mine"
    if ui.BeginTabItem(label, addonTab == "mine" and ui.TabItemFlags.SetSelected or 0) then
      mineTab(a, s, lh, view.busy)
      ui.EndTabItem()
    end
    ui.EndTabBar()
  end
  addonTab = nil
  if a.available and a.browsed then
    if ui.Button("Refresh the list") then API.pregame.LoginDo("addonBrowse", true) end
    P.Tip("Fetch the list of add-ons again")
    if not standalone then ui.SameLine() end
  end
  if not standalone then
    P.AlignRight(P.ButtonsWidth(CLOSE, s))
    if ui.Button("Close") then API.pregame.LoginSet("addonsOpen", false) end
  end

  if removeAsk then
    removeAsk = false
    ui.OpenPopup("##removeaddon")
  end
  if P.Confirm("##removeaddon", string.format("Remove %s?", removeName or ""),
      "Its own files go; files of yours in its folder (its settings) stay.", "Remove", s) and removeName then
    API.pregame.LoginDo("addonRemove", removeName)
  end
end

-- ---------------------------------------------------------------- notices
-- The updater's news (view.update, docs/updater.md): its sentence and its buttons, in the build's popup.
local function updateNotice(view, s)
  local u = view.update
  if not u then return end
  local col = u.state == "failed" and C.danger or C.accent
  ui.PushStyleColor(ui.Col.Text, col[1], col[2], col[3], col[4] or 1)
  ui.TextWrapped(u.text)
  ui.PopStyleColor()
  if u.state == "downloading" and u.progress >= 0 then ui.ProgressBar(u.progress, -1, 4 * s, "") end
  local first = true
  local function button(label, action, primary, tip)
    if not first then ui.SameLine() end
    first = false
    local clicked
    if primary then clicked = P.Primary(label, 0, 0, true) else clicked = ui.Button(label) end
    if clicked then API.pregame.LoginDo(action) end
    P.Tip(tip)
  end
  if u.canRestart then button("Restart now", "updateRestart", true, "Install " .. u.version .. " and start it") end
  if u.canDownload then
    button(u.state == "failed" and "Try again" or "Download", "updateDownload", true, "Download " .. u.version)
  end
  if u.hasNotes then button("Release notes", "updateNotes", false, u.notes) end
  if u.canSkip then button("Skip", "updateSkip", false, "Not offered again until a newer release comes") end
  ui.Dummy(0, 2 * s)
end

-- The picked server's suggested add-ons (view.addons.suggestions, docs/addons.md "Suggested add-ons"): its sentence,
-- then Look at it (the install card: nothing is installed yet), Not now and Don't ask again.
local function suggestionNotice(view, s)
  for _, sg in ipairs(view.addons.suggestions or {}) do
    ui.PushID("suggest:" .. sg.source)
    ui.PushStyleColor(ui.Col.Text, C.accent[1], C.accent[2], C.accent[3], C.accent[4] or 1)
    ui.TextWrapped(sg.text)
    ui.PopStyleColor()
    if P.Primary(sg.required and "Review required add-on" or "Look at it", 0, 0, not view.busy) then
      API.pregame.LoginDo("addonSuggestLook", sg.source)
    end
    P.Tip("What it is and what it asks to do: nothing is installed yet")
    if not sg.required then
      ui.SameLine()
      if ui.Button("Not now") then API.pregame.LoginDo("addonSuggestLater", sg.source) end
      P.Tip("Not suggested again until Hailstone starts again")
      ui.SameLine()
      if ui.Button("Don't ask again") then API.pregame.LoginDo("addonSuggestNever", sg.source) end
      P.Tip("Not suggested again for this server")
    end
    ui.Dummy(0, 2 * s)
    ui.PopID()
  end
end

-- ---------------------------------------------------------------- this build
-- The build's popup (view.about, docs/updater.md "What the player sees"): whether it is up to date, or the updater's
-- news with its buttons, What's new (this release's part of CHANGELOG.md) and Hailstone's GitHub page.
local ABOUT_COLORS = { uptodate = "good", checking = "muted", newer = "gold", unknown = "faint", off = "faint",
  behind = "bad" }

local function aboutPopup(view, s)
  local a = view.about
  ui.PushStyleVar(ui.StyleVar.WindowPadding, 14 * s, 12 * s)
  local open = ui.BeginPopup("##about")
  ui.PopStyleVar()
  if not open then return end
  ui.PushTextWrapPos(ui.GetCursorPos() + 320 * s)
  ui.PushFont(T.font.large)
  ui.TextColored(C.text[1], C.text[2], C.text[3], 1, "Hailstone " .. a.version)
  ui.PopFont()
  if a.build ~= "" then P.Faint("This build: " .. a.build) end
  if view.update then
    updateNotice(view, s)
  else
    local col = C[ABOUT_COLORS[a.status] or "faint"]
    ui.TextColored(col[1], col[2], col[3], 1, a.text)
  end
  ui.PopTextWrapPos()
  ui.Dummy(0, 2 * s)
  ui.BeginDisabled(#a.notes == 0)
  if ui.Button("What's new") then
    st.notes = true
    ui.CloseCurrentPopup()
  end
  ui.EndDisabled()
  P.Tip(#a.notes == 0 and "The release notes are not in this Hailstone folder (CHANGELOG.md)."
    or "What changed in this version")
  if a.page ~= "" then
    ui.SameLine()
    if ui.Button("GitHub") then API.pregame.LoginDo("openProject") end
    P.Tip("Hailstone's page, in your web browser:\n" .. a.page)
  end
  ui.EndPopup()
end

local function notesPopup(view, s)
  local a = view.about
  local io = ui.GetIO()
  local w = math.min(640 * s, io.width - 40 * s)
  ui.SetNextWindowSize(w, 0, ui.Cond.Always)
  ui.PushStyleVar(ui.StyleVar.WindowPadding, 16 * s, 14 * s)
  local open = ui.BeginPopup("##whatsnew")
  ui.PopStyleVar()
  if not open then return end
  P.Heading("What's new in Hailstone " .. a.version)
  ui.BeginChild("##notes", 0, math.min(460 * s, io.height * 0.6), false)
  ui.PushTextWrapPos(0)
  for _, line in ipairs(a.notes) do
    ui.TextColored(C.accent[1], C.accent[2], C.accent[3], 1, "\194\183")
    ui.SameLine()
    ui.Indent(14 * s)
    ui.TextWrapped(line)
    ui.Unindent(14 * s)
    ui.Dummy(0, 1 * s)
  end
  ui.PopTextWrapPos()
  ui.EndChild()
  ui.Dummy(0, 2 * s)
  if a.page ~= "" then
    if ui.Button("Open GitHub") then API.pregame.LoginDo("openProject") end
    ui.SameLine()
  end
  P.AlignRight(P.ButtonsWidth(CLOSE, s))
  if ui.Button("Close") or ui.IsKeyPressed(ui.Key.Escape) then ui.CloseCurrentPopup() end
  ui.EndPopup()
end

-- ---------------------------------------------------------------- the top bar
-- What waits in the add-ons: the picked server's suggestions and the updates to approve or install.
local function addonsWaiting(view)
  local n = #(view.addons.suggestions or {})
  for _, r in ipairs(view.addons.rows) do
    if r.group == "installed" and r.canUpdate then n = n + 1 end
  end
  return n
end

-- The server played on: the saved ones, then Add a server and Manage servers.
local function serverSwitcher(view, s)
  if view.transient then
    label("Test login  \194\183  " .. view.host .. ":" .. view.port, s)
    return
  end
  if st.setup then return end
  ui.SetNextItemWidth(math.max(80 * s, math.min(230 * s, (ui.GetContentRegionAvail()))))
  if ui.BeginCombo("##servers", serverName(view), ui.ComboFlags.HeightLarge) then
    for i, sv in ipairs(view.servers) do
      ui.PushID(i)
      if ui.Selectable(sv.name, i == view.selected) and i ~= view.selected then
        API.pregame.LoginDo("select", i)
        st.mode = nil -- (that server's characters, or its account form)
      end
      P.Tip(sv.host .. ":" .. sv.port)
      ui.PopID()
    end
    if #view.servers > 0 then ui.Separator() end
    if ui.Selectable("+ Add a server") then
      API.pregame.LoginDo("new")
      openServers()
    end
    if ui.Selectable("Manage servers...") then openServers() end
    ui.EndCombo()
  end
  P.Tip(view.host ~= "" and ("The server you play on: " .. view.host .. ":" .. view.port) or "The server you play on")
end

local barButtons = {} -- (the right-hand buttons' labels, kept from frame to frame for their width)

-- The next of the bar's buttons on this line, else on the next one (a narrow window).
local function flow(text, s)
  ui.SameLine()
  if ui.GetContentRegionAvail() < P.ButtonsWidth({ text }, s) then ui.NewLine() end
end

local function topBar(view, s)
  ui.BeginDisabled(view.busy)
  ui.PushFont(T.font.large)
  local x, y = ui.GetCursorPos()
  ui.SetCursorPos(x, y + 3 * s)
  ui.TextColored(C.text[1], C.text[2], C.text[3], 1, "Hailstone")
  ui.PopFont()
  ui.SameLine(0, 18 * s)
  serverSwitcher(view, s)
  ui.EndDisabled()

  -- the right-hand buttons
  local box = canBox(view) and not st.setup
  local waiting = addonsWaiting(view)
  local about = view.about
  for i = #barButtons, 1, -1 do barButtons[i] = nil end
  local boxLabel = view.boxCount > 0 and string.format("Box set (%d)", view.boxCount) or "Box set"
  local addonsLabel = waiting > 0 and string.format("Add-ons (%d)", waiting) or "Add-ons"
  local aboutLabel = view.update and "Update available" or about.version
  if box then barButtons[#barButtons + 1] = boxLabel end
  barButtons[#barButtons + 1] = addonsLabel
  barButtons[#barButtons + 1] = "Settings"
  barButtons[#barButtons + 1] = aboutLabel
  barButtons[#barButtons + 1] = "Quit"
  local width = P.ButtonsWidth(barButtons, s)
  ui.SameLine()
  if ui.GetContentRegionAvail() < width then ui.NewLine() end
  P.AlignRight(width)
  ui.BeginDisabled(view.busy)
  if box then
    if ui.Button(boxLabel .. "###box") then st.panel = st.panel ~= "boxset" and "boxset" or nil end
    P.Tip("Log in several accounts at once, each in its own window")
    flow(addonsLabel, s)
  end
  local waitingCol = waiting > 0 and C.accent or C.text
  ui.PushStyleColor(ui.Col.Text, waitingCol[1], waitingCol[2], waitingCol[3], 1)
  if ui.Button(addonsLabel .. "###addons") then
    API.pregame.LoginSet("addonsOpen", not view.addons.open)
    st.panel = nil
  end
  ui.PopStyleColor()
  P.Tip(waiting > 0 and "Add-ons waiting for you: this server's suggestions and updates"
    or "Find and install extra windows and features, and keep them up to date")
  flow("Settings", s)
  if ui.Button("Settings") then
    st.panel = st.panel ~= "settings" and "settings" or nil
    API.pregame.LoginSet("addonsOpen", false)
  end
  P.Tip("The music, the interface, the game files and the texture pack")
  flow(aboutLabel, s)
  ui.EndDisabled()
  local clicked
  if view.update then
    clicked = P.Primary(aboutLabel .. "###about", 0, 0, true)
  else
    local col = C[ABOUT_COLORS[about.status] or "faint"]
    ui.PushStyleColor(ui.Col.Text, col[1], col[2], col[3], 1)
    clicked = ui.Button(aboutLabel .. "###about")
    ui.PopStyleColor()
  end
  if clicked then ui.OpenPopup("##about") end
  P.Tip(view.update and view.update.text or ("Hailstone " .. about.version .. ": " .. about.text))
  flow("Quit", s)
  if ui.Button("Quit") then API.pregame.LoginDo("quit") end
  aboutPopup(view, s)
  -- testing: test.whatsnew = 1 in ui/settings/modern.txt opens What's new once, for screenshots and the tests
  if not st.notesTested and #about.notes > 0 and T.Setting("test.whatsnew") == "1" then
    st.notesTested = true
    st.notes = true
  end
  if st.notes then
    st.notes = false
    ui.OpenPopup("##whatsnew")
  end
  notesPopup(view, s)
end

-- ---------------------------------------------------------------- the screen
local function signInCard(view, s, bh)
  local appearing = ui.IsWindowAppearing()
  suggestionNotice(view, s)
  if st.setup then
    setupCard(view, s, bh, appearing)
  elseif st.mode == "characters" and #view.characters > 0 then
    charactersCard(view, s, bh)
  else
    accountCard(view, s, bh, appearing)
  end
end

local BAR = { key = "login.bar", draw = topBar }
local SIGN_IN = { key = "login", draw = signInCard, w = 440 }
local CARDS = {
  servers = { key = "login.servers", draw = serversCard, w = 620 },
  settings = { key = "login.settings", draw = settingsCard, w = 480 },
  boxset = { key = "login.boxset", draw = boxSetCard, w = 560 },
  addons = { key = "login.addons", draw = addonsCard, w = 520 },
}
local BAR_OPTS = { padX = 12, padY = 8, alpha = 0.82 }

local function drawCard(c, view, s, bh, x, y, w, maxHeight, opts)
  local ok, err = true
  if P.Begin(c.key, x, y, w, s, maxHeight, opts) then
    ok, err = pcall(c.draw, view, s, bh, true)
  end
  P.End()
  if not ok then error(err, 0) end
end

-- As the screen appears: the setup on a first start, else the characters when there are any, else the account form.
local function appear(view)
  st.panel = nil
  st.setup = view.firstStart and { step = 1 } or nil
  st.mode = #view.characters > 0 and "characters" or "account"
  -- testing: test.login = addons, boxset, servers, settings, account or setup (and setup2, setup3) in
  -- ui/settings/modern.txt opens that card as the screen first appears, and again when the screen appears after the
  -- setting changed, for screenshots and the tests
  local test = ui.GetSetting("test.login") or ""
  if test ~= st.tested then
    st.tested = test
    if test == "addons" then API.pregame.LoginSet("addonsOpen", true)
    elseif test == "boxset" or test == "servers" or test == "settings" then st.panel = test
    elseif test == "more" then st.panel = "settings" -- (the old More options' name, for older screenshot scripts)
    elseif test == "account" then st.mode = "account"
    elseif test:match("^setup") then st.setup = { step = tonumber(test:sub(6)) or 1 } end
  end
end

ui.window("Login", function()
  local view = API.pregame.LoginScreen(held and held.revision)
  if view == true then view = held else held = view end
  local frame = ui.GetFrameCount()
  if not view then
    st.frame = -10
    return
  end
  if frame - st.frame > 1 then appear(view) end
  st.frame = frame
  if st.mode == nil then st.mode = #view.characters > 0 and "characters" or "account" end
  if st.panel == "boxset" and not canBox(view) then st.panel = nil end
  if (st.panel == "servers") and view.transient then st.panel = nil end
  -- Escape closes the card on top (not while a field has the keyboard)
  local io = ui.GetIO()
  if st.panel and not io.typing and ui.IsKeyPressed(ui.Key.Escape) then st.panel = nil end

  local s = P.Scale()
  local _, lh = ui.CalcTextSize("Ag")
  local bh = lh + 14 * s
  local margin, gap = 16 * s, 18 * s
  drawCard(BAR, view, s, bh, margin, margin, io.width - 2 * margin, nil, BAR_OPTS)
  local _, barH = P.Size(BAR.key, 0, 48 * s)
  local top = margin + barH + gap

  -- one card: the add-ons, a panel, or the sign-in card
  local c = view.addons.open and CARDS.addons or CARDS[st.panel] or SIGN_IN
  local w = math.max(1, math.min(c.w * s, io.width - 2 * margin))
  local _, h = P.Size(c.key, w, 420 * s)
  local x = (io.width - w) / 2
  local y = math.max(top, (io.height - h) / 2)
  drawCard(c, view, s, bh, x, y, w, math.max(1, io.height - margin - y))
end)
