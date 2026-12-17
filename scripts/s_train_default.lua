-- Standard-Zugprofil (Rueckfall fuer alle Zuege ohne eigenes Profil). Leere Tabellen = Werte aus s_config.lua.
return {
  name     = "Standard",
  controls = {},   -- z. B. maxNotch = 8, brakeStep = 0.25
  ops      = {},   -- z. B. svcDecel = 0.6, emergDecel = 0.9   (Bremsleistung dieses Zugs)
  hooks    = {},   -- onStart(api), onTick(api, dt), onStationArrived(api, ergebnis), onSignalViolation(api, name)
}
