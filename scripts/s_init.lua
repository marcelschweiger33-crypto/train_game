-- Startpruefung: laedt alle Module einmal (Syntaxfehler fallen sofort auf, nicht erst bei der ersten Fahrt) und meldet,
-- welche Skripte und Zugprofile vorhanden sind. Wird beim Programmstart und nach F6 aufgerufen.
local M = {}

local MODULES = { "s_config", "s_trains", "s_controls", "s_rules", "s_validate" }

function M.boot()
  local errors, loaded = {}, {}
  for _, name in ipairs(MODULES) do
    local ok, err = pcall(require, name)
    if ok then loaded[#loaded + 1] = name else errors[#errors + 1] = name .. ": " .. tostring(err) end
  end
  local profiles = {}
  local okT, trains = pcall(require, "s_trains")
  if okT then
    for _, p in ipairs(trains.list()) do
      local ok, err = pcall(require, p)
      if ok then profiles[#profiles + 1] = p else errors[#errors + 1] = p .. ": " .. tostring(err) end
    end
  end
  local summary = ("Lua: %d Module geladen (%s), Zugprofile: %s"):format(#loaded, table.concat(loaded, ", "), #profiles > 0 and table.concat(profiles, ", ") or "-")
  if #errors > 0 then summary = summary .. "\nLua-FEHLER:\n  " .. table.concat(errors, "\n  ") end
  return { ok = #errors == 0, summary = summary }
end

return M
