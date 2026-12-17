-- Betriebsregeln: Tempolimits, Signale, Zwangsbremse, Haltepunkte, Fahrplan, Wertung. Szenario-Skripte (optional) koennen
-- ueber Hooks eingreifen. C++ ruft start/stop/update auf und liest den Zustand (state()).
local cfg = require("s_config").ops
local trains = require("s_trains")   -- Zugprofil: Bremswerte und eigene Hooks
local M = {}

local S, D, hooks = nil, nil, nil
local hookErr = {}

local function add_msg(text, level)
  S.msgs[#S.msgs + 1] = { text = text, ttl = (level == 0) and 6.0 or 9.0, level = level }
  if #S.msgs > 4 then table.remove(S.msgs, 1) end
end

local function trigger_emergency(why, penalty)
  if S.emergency then return end
  S.emergency, S.emergHold = true, 0.0
  S.penalty = S.penalty + penalty
  add_msg(why, 2)
end

local function score()
  local avg = 100.0
  if #S.results > 0 then
    avg = 0.0
    for _, r in ipairs(S.results) do avg = avg + 0.5 * (r.punctPts + r.posPts) end
    avg = avg / #S.results
  end
  return math.max(0.0, math.min(100.0, avg - S.penalty))
end

-- Szenario-Hooks: jede Funktion im pcall, Fehler werden einmal gemeldet (das Spiel laeuft weiter)
local api = {
  message   = function(text, level) add_msg(tostring(text), level or 0) end,
  penalty   = function(p) S.penalty = S.penalty + (tonumber(p) or 0) end,
  emergency = function(why) trigger_emergency(tostring(why or "Zwangsbremsung"), 0) end,
  clock     = function() return S.clock end,
}
local function run_hook(tbl, label, name, ...)
  local f = tbl and tbl[name]
  if type(f) ~= "function" then return end
  local ok, err = pcall(f, api, ...)
  if not ok and not hookErr[label .. name] then hookErr[label .. name] = true; sys.log(label .. " " .. name .. ": " .. tostring(err)) end
end
-- erst die Hooks des Zugprofils, dann die des Szenarios (<map>/scenario.lua)
local function call_hook(name, ...)
  run_hook(trains.current().hooks, "Zugprofil", name, ...)
  run_hook(hooks, "Szenario", name, ...)
end

local function load_hooks(src)
  if type(src) ~= "string" or src == "" then return nil end
  local fn, err = loadstring(src, "=scenario")
  if not fn then sys.log("Szenario: " .. tostring(err)); return nil end
  local env = { math = math, string = string, table = table, ipairs = ipairs, pairs = pairs, tostring = tostring, tonumber = tonumber, type = type,
                print = function(...) local t = {}; for i = 1, select("#", ...) do t[i] = tostring((select(i, ...))) end; sys.log(table.concat(t, " ")) end }
  setfenv(fn, env)
  local ok, res = pcall(fn)
  if not ok then sys.log("Szenario: " .. tostring(res)); return nil end
  return type(res) == "table" and res or nil
end

-- opts.scenario: Quelltext von <map>/scenario.lua (oder nil)
function M.start(opts)
  D = { limits = {}, signals = {}, stations = {}, mission = {}, default = data.defaultLimit() }
  for _, kind in ipairs({ "limits", "signals", "stations", "mission" }) do
    for i = 1, data.count(kind) do local o = data.get(kind, i); o.last = -1.0; D[kind][i] = o end
  end
  S = { active = true, finished = false, emergency = false, emergHold = 0.0, clock = 0.0, penalty = 0.0, overSevere = 0.0,
        limit = D.default, idx = 1, dwelling = false, dwellEnd = 0.0, passedStop = false, overrun = 0.0, lastStop = -1.0,
        msgs = {}, results = {}, hud = { limitKmh = D.default }, score = 100.0 }
  hookErr = {}
  hooks = load_hooks(opts and opts.scenario)
  if #D.mission > 0 and #D.stations > 0 then
    local st = D.stations[math.max(1, math.min(D.mission[1].station, #D.stations))]
    add_msg("Fahrt beginnt. Naechster Halt: " .. st.name, 0)
  else
    add_msg("Freie Fahrt", 0)
  end
  call_hook("onStart")
end

function M.stop() call_hook("onStop"); S, D, hooks = nil, nil, nil end
function M.state() return S end

local function finish()
  if S.finished then return end
  S.finished = true
  add_msg("Fahrt beendet", 0)
  call_hook("onFinish", S.score)
end

local function next_stop()
  S.idx = S.idx + 1
  S.dwelling, S.passedStop, S.overrun, S.lastStop = false, false, 0.0, -1.0
  if S.idx > #D.mission then finish(); return end
  local st = D.stations[math.max(1, math.min(D.mission[S.idx].station, #D.stations))]
  add_msg("Naechster Halt: " .. st.name, 0)
end

local function update_mission(speed, v, dt)
  local hud = S.hud
  if S.idx > #D.mission then finish(); return end
  local ms = D.mission[S.idx]
  local st = D.stations[math.max(1, math.min(ms.station, #D.stations))]

  if S.dwelling then   -- Fahrgastwechsel: bis zur Abfahrtszeit stehen
    local left = S.dwellEnd - S.clock
    hud.dwelling, hud.dwellLeft = left > 0.0, math.max(left, 0.0)
    hud.hasStop, hud.stopName = true, st.name
    if v > 1.0 and left > 0.0 then
      S.penalty = S.penalty + cfg.penaltyEarly
      add_msg("Zu frueh abgefahren!", 1)
      next_stop(); return
    end
    if left <= 0.0 then add_msg("Abfahrt frei", 0); next_stop() end
    return
  end

  local dS = path.dist(st.track, st.s, st.dir)
  local on = dS ~= nil
  local passWin = math.max(3.0, v * math.max(dt, 0.02) * 4.0 + 1.0)
  if (not on) and S.lastStop >= 0.0 and S.lastStop <= passWin and not S.passedStop then S.passedStop, S.overrun = true, 0.0 end   -- Haltepunkt ueberfahren
  S.lastStop = on and dS or -1.0
  if on then S.passedStop = false elseif S.passedStop then S.overrun = S.overrun + speed * dt end   -- rueckwaerts zaehlt ab
  local err = on and dS or -S.overrun   -- + = noch davor, - = dahinter

  hud.hasStop, hud.stopName, hud.stopDist, hud.stopPlanned, hud.stopOnPath = true, st.name, err, ms.arrive, (on or S.passedStop)

  if v < 0.1 and err >= -cfg.stopOver and err <= cfg.stopBefore and S.clock > 1.0 then   -- am Bahnsteig zum Stehen gekommen
    local delay = math.max(0.0, S.clock - ms.arrive)   -- zu frueh ist kein Abzug (man wartet)
    local late = math.max(0.0, math.min((delay - cfg.lateFree) / (cfg.lateZero - cfg.lateFree), 1.0))
    local pos = math.max(0.0, math.min((math.abs(err) - cfg.perfectError) / (cfg.zeroError - cfg.perfectError), 1.0))
    local r = { station = st.name, planned = ms.arrive, arrived = S.clock, posError = err,
                punctPts = math.floor(100.0 - late * 100.0 + 0.5), posPts = math.floor(100.0 - pos * 100.0 + 0.5), missed = false }
    S.results[#S.results + 1] = r
    local minDwell = math.min(ms.dwell, cfg.minDwellCap)
    S.dwellEnd = math.max(S.clock + minDwell, ms.arrive + ms.dwell)
    S.dwelling = true
    add_msg(("%s: %+.1f m, %d s %s"):format(st.name, -err, math.floor(math.abs(delay) + 0.5), delay > 1.0 and "Verspaetung" or "puenktlich"), 0)
    call_hook("onStationArrived", r)
    return
  end
  if err < -cfg.stopOver and v > 1.0 then   -- zu weit gefahren, nicht gehalten
    S.results[#S.results + 1] = { station = st.name, planned = ms.arrive, arrived = S.clock, posError = err, punctPts = 0, posPts = 0, missed = true }
    S.penalty = S.penalty + cfg.penaltyMissed
    add_msg("Halt in " .. st.name .. " verpasst!", 2)
    next_stop()
  end
end

-- speed: Geschwindigkeit in m/s (vorwaerts +), dt in s (0 in der Pause)
function M.update(speed, dt)
  if not S or not S.active then return end
  local hud = S.hud
  S.clock = S.clock + dt
  for i = #S.msgs, 1, -1 do
    S.msgs[i].ttl = S.msgs[i].ttl - dt
    if S.msgs[i].ttl <= 0 then table.remove(S.msgs, i) end
  end
  local v = math.abs(speed)
  local kmh = v * 3.6
  local passWin = math.max(3.0, v * math.max(dt, 0.02) * 4.0 + 1.0)   -- so nah muss ein Objekt zuletzt gewesen sein, um als "passiert" zu gelten

  -- Tempolimits
  hud.hasNextLimit = false
  local nextD = math.huge
  for _, L in ipairs(D.limits) do
    local dd = path.dist(L.track, L.s, L.dir)
    local on = dd ~= nil
    if (not on) and L.last >= 0.0 and L.last <= passWin then
      S.limit = L.kmh
      add_msg(("Hoechstgeschwindigkeit %d km/h"):format(math.floor(L.kmh)), 0)
    end
    L.last = on and dd or -1.0
    if on and dd > 0.0 and dd < nextD then nextD = dd; hud.hasNextLimit, hud.nextLimitKmh, hud.nextLimitDist = true, L.kmh, dd end
  end
  hud.limitKmh = S.limit
  local over = kmh - S.limit
  hud.overspeed = over > cfg.overTolerance
  if hud.overspeed then S.penalty = S.penalty + dt * cfg.overPenaltyPerSec end
  if over > cfg.overSevere then S.overSevere = S.overSevere + dt else S.overSevere = math.max(0.0, S.overSevere - dt) end
  if S.overSevere > cfg.overSevereSecs then trigger_emergency("Zwangsbremsung: Geschwindigkeit", cfg.penaltyEmerg) end
  hud.brakeAdvice = false
  if hud.hasNextLimit and hud.nextLimitKmh < kmh then
    local vn = hud.nextLimitKmh / 3.6
    if v > math.sqrt(vn * vn + 2.0 * trains.ops("svcDecel") * math.max(hud.nextLimitDist - 20.0, 0.0)) * 1.1 then hud.brakeAdvice = true end
  end

  -- Signale
  hud.hasSignal = false
  local haltD = math.huge
  for i, G in ipairs(D.signals) do
    local dd = path.dist(G.track, G.s, G.dir)
    local on = dd ~= nil
    if (not on) and G.last >= 0.0 and G.last <= passWin and data.halt(i, S.clock) then
      trigger_emergency(G.name .. " bei Halt passiert!", cfg.penaltySpad)
      call_hook("onSignalViolation", G.name)
    end
    G.last = on and dd or -1.0
    if on and dd >= 0.0 then
      local halt = data.halt(i, S.clock)
      if (not hud.hasSignal) or dd < hud.signalDist then hud.hasSignal, hud.signalDist, hud.signalHalt, hud.signalName = true, dd, halt, G.name end
      if halt and dd < haltD then haltD = dd end
    end
  end
  if haltD < math.huge then
    local vSvc = math.sqrt(2.0 * trains.ops("svcDecel") * math.max(haltD - 15.0, 0.0))
    if v > vSvc * 1.15 and haltD < 1500.0 then hud.brakeAdvice = true end
    local vEb = math.sqrt(2.0 * trains.ops("emergDecel") * math.max(haltD - 2.0, 0.0)) + 1.5   -- so schnell nur noch mit Notbremse vor dem Signal zu stoppen
    if v > vEb and haltD < 1500.0 then trigger_emergency("Zwangsbremsung: Signal Halt", cfg.penaltyEmerg) end
  end

  -- Zwangsbremse halten, bis Stillstand + emergHold
  if S.emergency then
    if v < 0.2 then
      S.emergHold = S.emergHold + dt
      if S.emergHold >= cfg.emergHold then S.emergency, S.emergHold = false, 0.0; add_msg("Zwangsbremse geloest", 0) end
    else
      S.emergHold = 0.0
    end
  end

  -- Fahrplan
  hud.hasStop, hud.dwelling = false, false
  if #D.mission > 0 and #D.stations > 0 and not S.finished then update_mission(speed, v, dt) end

  S.score = score()
  call_hook("onTick", dt)
end

return M
