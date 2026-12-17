-- Bedienung: reine Funktion (Aktion, Zustand) -> neuer Zustand. Zustand = { notch, brake, reverser, speed }.
local trains = require("s_trains")   -- Zugprofil hat Vorrang vor s_config
local M = {}

local handlers = {
  throttleUp   = function(s) s.notch = math.min(s.notch + 1, trains.control("maxNotch")) end,
  throttleDown = function(s) s.notch = math.max(s.notch - 1, 0) end,
  throttleZero = function(s) s.notch = 0 end,
  reverser     = function(s)
    if math.abs(s.speed) < trains.control("reverserMaxSpeed") then s.reverser = -s.reverser; s.notch = 0 end   -- nur im Stand
  end,
  brakeApply   = function(s) s.brake = math.min(s.brake + trains.control("brakeStep"), 1.0) end,
  brakeRelease = function(s) s.brake = math.max(s.brake - trains.control("brakeStep"), 0.0) end,
}

function M.apply(action, s)
  local h = handlers[action]
  if h then h(s) end
  return s
end

return M
