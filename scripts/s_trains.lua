-- Zugprofile: welcher Zug welche Skripte/Werte benutzt.
-- Der Zug wird ueber den Modellpfad seines ersten Wagens erkannt (Text darin, Gross/Klein egal). Erster Treffer gewinnt.
-- Jedes Profil ist ein eigenes Modul (s_train_*.lua) mit: name, controls{...}, ops{...}, hooks{...}.
local cfg = require("s_config")
local M = {}

-- match = Textstueck im Modellpfad ("" = trifft immer, als Rueckfall ans Ende)   profile = Modulname
M.registry = {
  { match = "ice", profile = "s_train_ice" },
  { match = "",    profile = "s_train_default" },
}

local FALLBACK = { name = "Notfall-Standard", controls = {}, ops = {}, hooks = {} }
local current, currentKey = FALLBACK, nil

function M.select(modelPath)
  local key = string.lower(modelPath or "")
  if key == currentKey then return current end
  currentKey = key
  for _, entry in ipairs(M.registry) do
    if entry.match == "" or string.find(key, string.lower(entry.match), 1, true) then
      local ok, prof = pcall(require, entry.profile)
      if ok and type(prof) == "table" then
        prof.controls = prof.controls or {}; prof.ops = prof.ops or {}; prof.hooks = prof.hooks or {}
        current = prof
        return current
      end
      sys.log("Zugprofil " .. entry.profile .. " nicht ladbar: " .. tostring(prof))
    end
  end
  current = FALLBACK
  return current
end

function M.current() return current end
function M.name() return current.name or "?" end

-- Wert mit Vorrang: Zugprofil vor Standard (s_config)
function M.control(key) local v = current.controls[key]; if v == nil then v = cfg.controls[key] end; return v end
function M.ops(key)     local v = current.ops[key];      if v == nil then v = cfg.ops[key] end;      return v end

-- Alle Profile aus der Registry (fuer die Startpruefung)
function M.list() local t = {}; for _, e in ipairs(M.registry) do t[#t + 1] = e.profile end; return t end

return M
