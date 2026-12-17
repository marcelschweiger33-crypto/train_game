-- Beispielprofil fuer Zuege, deren Modellpfad "ice" enthaelt (siehe Registry in s_trains.lua). Nach Bedarf anpassen/kopieren.
return {
  name     = "ICE (Beispiel)",
  controls = { maxNotch = 10, brakeStep = 0.2 },
  ops      = { svcDecel = 0.7, emergDecel = 1.1 },   -- bessere Bremsen als der Standard: Warnungen kommen spaeter
  hooks    = {
    onStart = function(api) api.message("ICE: Fahrstufen 0-10", 0) end,
  },
}
