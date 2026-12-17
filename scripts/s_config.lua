-- Zentrale Einstellungen fuer Betrieb und Bedienung. Aenderungen wirken nach F6 (Skripte neu laden) bzw. beim naechsten Start.
return {
  ops = {
    pathAhead      = 3000,   -- m: so weit voraus werden Signale/Tafeln/Haltepunkte gesucht
    svcDecel       = 0.6,    -- m/s^2 Betriebsbremsung (fuer "BREMSEN!"-Hinweise)
    emergDecel     = 0.9,    -- m/s^2 Zwangsbremse (Grenze fuer die Ausloesung vor einem Halt-Signal)
    overTolerance  = 3.0,    -- km/h ueber dem Limit, ab denen Abzug laeuft
    overSevere     = 10.0,   -- km/h ueber dem Limit ...
    overSevereSecs = 3.0,    -- ... laenger als so viele Sekunden -> Zwangsbremse
    overPenaltyPerSec = 0.5, -- Abzug je Sekunde zu schnell
    penaltySpad    = 40.0,   -- Signal bei Halt ueberfahren
    penaltyEmerg   = 10.0,   -- sonstige Zwangsbremsung
    penaltyEarly   = 10.0,   -- zu frueh abgefahren
    penaltyMissed  = 20.0,   -- Halt verpasst
    emergHold      = 3.0,    -- s Stillstand, bis die Zwangsbremse loest
    stopBefore     = 25.0,   -- m: so weit vor dem Haltepunkt zaehlt Stehen als Halt
    stopOver       = 15.0,   -- m: so weit dahinter noch; weiter = verpasst
    perfectError   = 2.0,    -- m Haltefehler fuer volle Punkte
    zeroError      = 15.0,   -- m Haltefehler fuer 0 Punkte
    lateFree       = 30.0,   -- s Verspaetung ohne Abzug
    lateZero       = 300.0,  -- s Verspaetung fuer 0 Punkte
    minDwellCap    = 20.0,   -- s: kuerzeste Aufenthaltszeit (hoechstens)
  },
  controls = {
    maxNotch    = 8,     -- Fahrstufen
    brakeStep   = 0.25,  -- Bremsstufe je Tastendruck
    reverserMaxSpeed = 0.5,  -- m/s: Wendeschalter nur im Stand
  },
}
