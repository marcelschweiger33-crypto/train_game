-- Kartenpruefung: Gleise (Radius, Steigung, Gelaende), Betriebsobjekte, Fahrplan, Bewuchs-Modelle.
-- Liefert eine Liste { sev = 0 Info | 1 Warnung | 2 Fehler, text, x, y, z (optional) }, schlimmste zuerst.
local M = {}

local function newRun() return { on = false } end
local function feed(r, bad, value, higherIsWorse, x, y, z)
  if not bad then return end
  if not r.on then r.on, r.worst, r.x, r.y, r.z = true, value, x, y, z; return end
  if (higherIsWorse and value > r.worst) or ((not higherIsWorse) and value < r.worst) then r.worst, r.x, r.y, r.z = value, x, y, z end
end

function M.run(minRadius, maxGradePct)
  local out = {}
  local function add(sev, text, x, y, z) out[#out + 1] = { sev = sev, text = text, x = x, y = y, z = z } end

  local valid = 0
  for i = 1, rail.count() do if rail.valid(i) then valid = valid + 1 end end
  if valid == 0 then add(2, "Keine Gleise vorhanden.") end
  if terrain.chunks() == 0 and terrain.farChunks() == 0 then add(1, "Kein Gelaende geladen (Hoehenkarte importieren oder Gelaende anlegen).") end

  -- Gleise
  for ti = 1, rail.count() do
    if not rail.valid(ti) then
      add(1, ("Gleis %d ist ungueltig (zu wenige Punkte)."):format(ti - 1))
    else
      local len = rail.length(ti)
      local rad, grd, gnd = newRun(), newRun(), newRun()
      local function flush(r, sev, fmt)
        if r.on then add(sev, fmt:format(ti - 1, r.worst), r.x, r.y, r.z); r.on = false end
      end
      local s = 0.0
      while s <= len + 0.001 do
        local x, y, z, fx, fy, fz, R = rail.sample(ti, math.min(s, len))
        local badR = R < 1e6 and R < minRadius
        if not badR then flush(rad, 1, "Gleis %d: Radius nur %.0f m") end
        feed(rad, badR, R, false, x, y, z)
        local grade = math.abs(fy) * 100.0
        local badG = grade > maxGradePct
        if not badG then flush(grd, 1, "Gleis %d: Steigung %.1f %%") end
        feed(grd, badG, grade, true, x, y, z)
        local noGround = not terrain.covers(x, z)
        if not noGround then flush(gnd, 2, "Gleis %d: Kein Gelaende darunter (%.0f m)") end
        feed(gnd, noGround, s, true, x, y, z)
        s = s + 5.0
      end
      flush(rad, 1, "Gleis %d: Radius nur %.0f m")
      flush(grd, 1, "Gleis %d: Steigung %.1f %%")
      flush(gnd, 2, "Gleis %d: Kein Gelaende darunter (%.0f m)")
    end
  end

  -- Betriebsobjekte
  local function checkObj(kind, name, o)
    local tr = o.track
    if tr < 1 or tr > rail.count() or not rail.valid(tr) then
      add(2, ('%s "%s": Gleis %d existiert nicht.'):format(kind, name, tr - 1)); return
    end
    local x, y, z = rail.sample(tr, o.s)
    if o.stamped then
      local d = math.sqrt((x - o.px) ^ 2 + (z - o.pz) ^ 2)
      if d > 5.0 then add(1, ('%s "%s": liegt %.0f m von der gemerkten Stelle (Gleis geaendert?).'):format(kind, name, d), x, y, z) end
    end
  end
  for i = 1, data.count("limits") do local o = data.get("limits", i); checkObj("Tempotafel", tostring(math.floor(o.kmh)), o) end
  local sigs = {}
  for i = 1, data.count("signals") do local o = data.get("signals", i); sigs[i] = o; checkObj("Signal", o.name, o) end
  local nst = data.count("stations")
  local sts = {}
  for i = 1, nst do local o = data.get("stations", i); sts[i] = o; checkObj("Bahnhof", o.name, o) end
  for i = 1, #sigs do
    for j = i + 1, #sigs do
      local a, b = sigs[i], sigs[j]
      if a.track == b.track and a.dir == b.dir and math.abs(a.s - b.s) < 40.0 then
        add(0, ('Signale "%s" und "%s" stehen weniger als 40 m auseinander.'):format(a.name, b.name))
      end
    end
  end

  -- Fahrplan
  local lastArrive = -1
  local nm = data.count("mission")
  for i = 1, nm do
    local m = data.get("mission", i)
    if m.station < 1 or m.station > nst then
      add(2, ("Fahrplan, Halt %d: Bahnhof existiert nicht."):format(i))
    else
      if m.arrive <= lastArrive then add(1, ("Fahrplan, Halt %d (%s): Ankunftszeit nicht nach dem vorigen Halt."):format(i, sts[m.station].name)) end
      lastArrive = m.arrive
    end
  end
  if nst > 0 and nm == 0 then add(0, "Bahnhoefe vorhanden, aber kein Fahrplan.") end

  -- Bewuchs
  for i = 1, veg.count() do
    local model = veg.model(i)
    if not sys.exists(model) then add(1, "Bewuchs: Modell fehlt: " .. model) end
  end

  -- stabil nach Schwere sortieren (Fehler zuerst), Reihenfolge innerhalb gleicher Schwere bleibt
  local sorted = {}
  for sev = 2, 0, -1 do for _, it in ipairs(out) do if it.sev == sev then sorted[#sorted + 1] = it end end end
  return sorted
end

return M
