# TSC Engine – Projektstatus

Stand: 04.12.2026. Grundlage: die hochgeladenen Quelldateien (Renderer, Map, Gelände, Gleise, Zug, Physik, Editor, `main.cpp`) und die Änderungen der letzten Sitzungen.

**Wie verlässlich ist das?** „Fertig" heißt: im Code vollständig umgesetzt und eingebunden, ohne offene Platzhalter. Der Build lief bis zur Modell-Physik und dem aufgeräumten Editor nachweislich durch. **Seitdem neu und nur geprüft, nicht gebaut oder gestartet:** verbogene Schiene/Schwelle, Achsensperre, „Ausrichten (frei)". Geprüft heißt hier: Syntax-Check von `track.cpp`, `train.cpp`, `physics_world.cpp` und dem GLB-Teil von `renderer.cpp` gegen die echten Header; bei `editor_ui.h` und `main.cpp` nur Klammerbilanz und Durchsicht. **Zur Laufzeit getestet ist nichts davon.**

**Neu am 05.12. (zweite Runde: Fahrpult, Kurvenphysik, Höhenkarten-Import):** `train.cpp` fährt über Gleiswechsel und Weichen (`walk` mit `nextTrack`) – der frühere Hinweis „fehlt“ ist damit erledigt. Neu: Kurvenwiderstand (Röckl), empfohlene Kurvengeschwindigkeit, Fahrstufen/Wendeschalter/Bremsstufen und ein Fahrpult mit Tacho in `main.cpp`, Import von Höhenkarten (`.asc`, `.pgm`, `.r16`) ins Gelände (`terrain.h/.cpp`, `terrain_import.h`, Gelände-Tab). **Geprüft:** Zugphysik und Import mit Testprogrammen gegen Attrappen (Renderer, Map), echte Dateien `train.cpp`/`terrain.cpp` kompiliert; Fahrpult und Editor-Abschnitt nur als Mock auf Syntax. **Nicht gegen echtes ImGui/SDL gebaut, nicht gestartet.** Siehe „Fahrpult und Kurvenphysik“ und „Höhenkarten-Import“.

**Neu am 05.12. (Kurvenplaner):** Ecken von Gleisen werden zu **Übergangsbogen – Kreisbogen – Übergangsbogen** abgerundet, statt als Knick (z. B. 90°) durch den Spline zu laufen. `track.h/.cpp` wurden gegen Attrappen des Renderers **kompiliert und mit Testprogrammen geprüft** (90°-Ecke R = 300 m endet exakt auf dem Zielpunkt in 90°; zu wenig Platz verkleinert den Radius; S-Kurve mit Mindestgerade; Speichern/Laden des Entwurfs). Die neuen Editor-Teile (`editor_ui.h`) wurden nur in einem Mock mit Attrappen auf Syntax/Typen geprüft, **nicht gegen echtes ImGui gebaut und nicht gestartet**. Siehe Abschnitt „Kurvenplaner“.

**Neu seit 22.11. (Sitzung vom 02.–04.12.):** `conf.json` (Engine-Einstellungen), MSAA, Occlusion-Culling-Horizont über mehrere Frames verteilt, Physik-Anzeige in `main.cpp` (Taste F3) mit Physik-Tab im Editor und **Spline-Collider** für Gleise, **Zug-Bibliothek** (Ordner `train/` mit JSON pro Zug) samt Test-Zug, Linienfarbe der Collider, LOD-Datei **pro Map**, Führerstand-Kamera folgt der Fahrtrichtung. **Wichtig: nichts davon wurde in der Engine gebaut oder gestartet.** Geprüft wurde so:
- `engine_config.h` und `train_library.h`: mit Testprogrammen gegen Attrappen (Laden, Speichern, Begrenzen, defekte Datei, unbekannte Schlüssel, Rundlauf).
- `physics_world.cpp` (Spline-Collider): Syntax-Check gegen die **echten Jolt-Header** (Attrappen für `track.h`/`train.h`); **nicht gelaufen**, Jolt konnte nicht gebaut werden.
- Horizont-Aufbau (`updateHorizon`): Logik mit Testprogramm (2760 statt 16 560 `heightAt`-Aufrufe pro Frame; Karte in 195 von 200 Frames gültig).
- `test_train.glb`: mit trimesh geprüft (alle Teile geschlossen, Flächen nach außen, Maße), `test_train.json` lädt mit `train_library.h`. **Nicht** im Renderer geladen.
- `editor_ui.h`, `main.cpp`, `renderer.*`, `physics_debug_draw.cpp`: nur Klammerbilanz und Durchsicht.

**Neu seit 21.11. (später ergänzt):** eigenes Verschiebe-Gizmo (jeder Pfeil nur eine Achse) und „Weiche per Klick auf ein Gleis setzen“ im Editor, `Track::splitAt`/`branchFrom`. Beides nur gegen echtes ImGui syntaxgeprüft (nicht gebaut/gestartet); die Achsenrechnung wurde numerisch geprüft, die Gleisteilung und die Weichenzuordnung (Stamm links/rechts, vorwärts/rückwärts) mit Testprogramm.

**Neu seit 21.11.:** Gleisbögen (Klothoide), weicherer Spline, Weichenmodelle und deren Darstellung. `track.h/.cpp` wurden gegen Attrappen des Renderers **kompiliert** (glm, nlohmann-json), die Kurvenrechnung wurde numerisch nachgemessen (45°-Bogen R = 300 m endet bei −45°, 90°-Bogen R = 100 m endet exakt bei (100, 110), Richtungssprung 0,0485° pro 0,25 m). **Nicht** gegen den echten Renderer gebaut, nicht in der Engine gestartet, die Weichenmodelle nicht in der Engine geladen.

---

## ✅ Fertig

| System | Dateien | Was es kann |
|---|---|---|
| **Renderer** | `renderer.h/.cpp` | Offscreen-Szene mit Reverse-Z, kamera-relatives Zeichnen (double), Instancing, Frustum-/Distanz-/LOD-Culling, Spot-Lichter, Tageszeit/Himmel/Nebel, Qualitätsstufen, GPU-Profiling, GLB- und DDS-Laden. Neu: GLB-Geometrie als CPU-Daten laden (`loadGlbGeometry`, zum Verformen), **MSAA** (2/4/8x, Szene wird aufgelöst), Occlusion-Culling-Horizont über 6 Frames verteilt |
| **Modell-Physik per Namens-Kürzel** | `model_physics.h`, `renderer.cpp`, `train.h/.cpp`, `physics_world.h/.cpp` | Teile eines GLB werden am Namensanfang erkannt (`COL_`, `HULL_`, `BOGIE_`, `WHEEL_`, `PANTO_`, `NOCOL_`) und als Jolt-Collider gebaut. Siehe Abschnitt unten. |
| **Map (Chunks)** | `map.h/.cpp` | Ordner-Format (`map.json` + Chunk-Dateien), Streaming um die Kamera, nur geänderte Chunks werden gespeichert (atomar), Lesezeichen, Start-Kamera, Legacy-Import, Picking (Kugeln um die Bounds, das kleinste Objekt gewinnt) |
| **Gelände** | `terrain.h/.cpp` | Höhenfeld pro Chunk, Pinsel (anheben/senken/glätten/einebnen), Undo/Redo-Snapshots, Streaming, Speichern, Mesh pro Chunk, `heightAt`, Raycast. Einebnen mit Stärke × Zeit ≥ 1 ebnet sofort auf die Zielhöhe ein (nutzbar für Einschnitt/Damm). |
| **Gleissystem** | `track.h/.cpp` | Zentripetaler Catmull-Rom-Spline (kein Überschwingen, alle 1 m abgetastet, Fahrtrichtung weich interpoliert), Überhöhung, Radius-/Steigungsauswertung, Überhöhungsvorschlag, Weichen/Verbindungen (`nextTrack`, `toggleSwitch`), Speichern/Laden (`rail.json`) |
| **Gleis aus zwei Modellen** *(neu)* | `track.h/.cpp`, `renderer.h/.cpp`, `editor_ui.h`, `models/schiene_gerade.glb`, `models/schwelle.glb` | Nur noch **zwei** Modelle. Die gerade Schiene (1 m) wird für beide Schienen entlang des Pfads **verbogen** (Kurven, Steigung, Überhöhung): Teilstücke von ca. 64 m mit eigenem Mesh, nur im Umkreis von max. 500 m um die Kamera. Die Schwelle wird alle 0,6 m aufgereiht. Pro Gleis einstellbar: Schiene, Schwelle, Schienenabstand (1,5075 m), Schwellenabstand. Gespeichert in `rail.json`, rückgängig machbar. Das alte starre Gleisstück (`model` + `pieceLength`) gilt weiter, solange Schiene und Schwelle leer sind. Die Biegung wurde an einem 90°-Bogen mit R = 30 m nachgerechnet (Radius, Nähte, Orientierung stimmen). |
| **Gleisbögen** *(neu)* | `track.h/.cpp` | `CurveSpec` + `Track::buildCurve`, `appendCurve`, `appendStraight`: Übergangsbogen (Klothoide) – Kreisbogen – Übergangsbogen, tangentenstetig, Krümmung und Überhöhung steigen im Übergang linear. Einstellbar: Radius, Winkel, rechts/links, Steigung, Übergangslänge (automatisch R/6, 20–120 m; 0 = keiner), Überhöhung fest oder aus Entwurfsgeschwindigkeit (max. 6°). Punktabstand 5 m (bei kleinen Radien kleiner). Bedienung im Gleis-Tab (**„Bogen und Gerade“**) und neu im **Kurvenplaner** (Ecken abrunden). |
| **Weichen: Modelle und Darstellung** *(neu)* | `track.h/.cpp`, `models/weiche_rechts.glb`, `models/weiche_links.glb`, `weiche_erzeugen.py` | Pro Verbindung mit ≥ 3 Enden wird ein Weichenmodell gezeichnet (`RailScene::addSwitches`), Seite nach der tatsächlichen Abzweigrichtung. Auf den ersten 30 m werden Schiene/Schwelle der angeschlossenen Gleise nicht doppelt gezeichnet. `RailWorld::addBranch` legt einen tangentialen Abzweig an ein Gleisende. Modellpfade stehen in `rail.json`. Siehe Abschnitt „Weichen“. |
| **Zugphysik (1D auf der Schiene)** | `train.h/.cpp` | Fester 120-Hz-Schritt, Zugkraft (Kraft-/Leistungs-/Haftgrenze), Bremse, Roll- und Luftwiderstand, Hangabtrieb, Stillstandslogik, Prellbock am Gleisende, Wagenposen über zwei Drehgestelle. Drehgestellabstand kommt aus dem Modell, wenn es `BOGIE_`-Teile hat. |
| **Physik-Anzeige** | `physics_world.h/.cpp`, `physics_debug_draw.h/.cpp`, `main.cpp`, `editor_ui.h` | Jolt-Welt mit **Spline-Collider** für die Gleise (ein Dreiecksnetz je Abschnitt, folgt dem Spline) um die Kamera und kinematischen Wagen-Collidern, float-sicherer Ursprung, Debug-Linien-Renderer (eigene Linienfarbe). **Eingebunden in `main.cpp`, Taste F3, Physik-Tab im Editor.** Siehe Abschnitt unten. |
| **Engine-Einstellungen** *(neu)* | `engine_config.h`, `main.cpp` | `conf.json` neben der .exe: Fenster, Grafik (inkl. MSAA und Qualitätsstufe), Culling, Eingabe, Profiling, Linienfarbe der Physik-Anzeige. Wird beim ersten Start angelegt, beim Beenden gespeichert. |
| **Zug-Bibliothek** *(neu)* | `rail/train_library.h`, `editor_ui.h`, `train/` | Spielerzüge als `train/<Name>.glb` + `train/<Name>.json` (Masse, Antrieb, Bremse, Höchstgeschwindigkeit, Wagenliste). Laden, Speichern, Neu anlegen im Zug-Tab. Enthält einen Test-Zug. |
| **Editor** | `editor_ui.h`, `main.cpp` | Objekte platzieren, Gelände malen, Gleise bearbeiten, Zug-Konfiguration, Weichen per Klick umstellen. Siehe Abschnitt „Editor" unten. |

---

## ⚙️ Engine-Einstellungen (`conf.json`, neu, mit Attrappen getestet)

Datei `<exe-Ordner>/conf.json` (Code: `engine_config.h`). Enthält **nur** Engine- und Rechnerwerte. Alles, was zur Map gehört (Assets, Nebel, Startkamera, Ladeumkreis, Tageszeit), steht in den Map-Dateien.

| Bereich | Schlüssel |
|---|---|
| `window` | `width`, `height`, `fullscreen` |
| `graphics` | `preset` (`low`/`medium`/`high`), `renderScale`, `anisotropy`, `maxTextureSize`, `msaa` (0/2/4/8), `vsync`, `maxFps`, `drawSky`, `renderOnChange`, `renderOnChangeRefresh`, `dynamicResolution` (`enabled`, `targetMs`, `minScale`) |
| `culling` | `frustum`, `occlusion`, `cullBeyondFog`, `drawDistance`, `minObjectPixels`, `lodDistance` |
| `input` | `mouseSensitivity`, `cameraSpeed`, `fovDeg` |
| `debug` | `profiling`, `physics` (`customColor`, `color` als drei Werte 0–1) |

**Regeln:** Fehlt die Datei oder ein Schlüssel, gelten die Standardwerte im Code (die Engine startet immer). Kaputtes JSON: Meldung in der Konsole, Standardwerte, die Datei wird **nicht** überschrieben. Unbekannte Schlüssel bleiben beim Speichern erhalten. Werte werden begrenzt (z. B. `renderScale` 0,25–2, MSAA nur 0/2/4/8, Fenster mindestens 320 × 240). Speichern ist atomar (`conf.json.tmp` → `conf.json`). Ablauf in `main.cpp`: `load()` → Fenster → `presetFromConfig()` + `applyTo()` → beim Beenden (und beim ersten Start) `capture()` + `save()`.

**Qualitätsstufe:** wird mit gespeichert (`Renderer::qualityPreset()`). Beim Laden gilt zuerst die Stufe, dann die Einzelwerte darunter; ein Wert, den du nach dem Preset im Grafik-Tab änderst, bleibt also erhalten.

**Nicht in `conf.json`:** Assets (stehen in den Map-Dateien), Zugphysik-Konstanten, Tastenbelegung (noch nicht einstellbar).

---

## 🖼️ MSAA und Occlusion-Culling-Horizont (neu, nicht gebaut)

- **MSAA:** Die Szene hat ein eigenes Ziel mit 2x/4x/8x. Es wird nach dem Zeichnen aufgelöst; das aufgelöste Bild dient auch für „Nur bei Änderung rendern“. Auswahl im Editor (Grafik-Tab), die Grafikkarte kann die Stufe begrenzen („Aktiv: …“); geht MSAA nicht, wird es abgeschaltet. **Nicht geglättet** werden Alpha-Test-Kanten (Laub): dafür wäre Alpha-to-Coverage nötig.
- **Horizont:** Der Gelände-Horizont für das Occlusion Culling wurde früher bei jeder Kamerabewegung über 1 m in einem Frame komplett neu berechnet (ca. 16 500 `heightAt`-Aufrufe), das war der „Hügel“ im Frame-Graphen. Jetzt: Aufbau über 6 Frames (`kHorizonSlices`), alle Teile messen von derselben Kameraposition, danach Tausch gegen die aktive Karte. Neuaufbau ab 3 m Abweichung (`kHorizonTrigger`). Entfernt sich die Kamera mehr als 8 m (`kHorizonReserve`, steckt als Sicherheit in den Werten), wird das Culling bis zur nächsten fertigen Karte ausgesetzt: lieber zeichnen als fälschlich weglassen. Bei sehr schneller Fahrt (ca. über 50 m/s) geschieht das öfter. Bei Geländeänderung oder neuer Reichweite ist die Karte ungültig, bis die neue fertig ist (ca. 6 Frames).

---

## 🧱 Physik-Anzeige, Spline-Collider und Physik-Tab (neu, nicht gestartet)

**Einbindung (`main.cpp`):** `PhysicsWorld` und `PhysicsDebugDraw` werden angelegt, nach `train.update` läuft `physics.update(...)`, am Ende der Szene (nach dem Raster) werden die Linien gezeichnet (`camera.position - physics.origin()`, `renderer.viewProjection()`), beim Beenden zuerst Debug-Draw, dann Physik, dann Renderer abgebaut. **Taste F3** schaltet die Anzeige; Standard **aus**. Solange sie aus ist, werden keine Collider gebaut (kostet nichts). Der Zustand steht in `SceneSig`, damit das Szenenbild beim Umschalten neu gezeichnet wird. Jolt muss mit `DEBUG_RENDERER_IN_DEBUG_AND_RELEASE=ON` gebaut sein, sonst meldet `physDraw.init()` das und F3 tut nichts.

**Spline-Collider (Gleise):** statt vieler gerader Boxen entsteht pro Abschnitt (`segmentLength`, Standard 32 m) **ein statisches Dreiecksnetz**, das dem Gleis-Spline exakt folgt (Kurven, Steigung, Überhöhung). Alle 2 m ein Querschnitt (geschlossenes Rechteck: Spurweite + Schienenkopf breit, 0,16 m dick, Oberkante = Schienenoberkante), Flächen nach außen gedreht, Endkappen. Nur Abschnitte im Umkreis (`trackRadius`, Standard 250 m), maximal 6000 Bodies. Syntax gegen die echten Jolt-Header geprüft; **nicht gelaufen** (nicht geprüft: ob `MeshShapeSettings::Create` bei jedem Gleis fehlerfrei durchläuft).

**Physik-Tab im Editor:**
- Status (Jolt läuft, Anzahl Gleis-/Wagen-Collider), „Collider anzeigen (F3)“.
- Anzeige: Gleis-/Wagen-Collider, Kollisionsformen, Constraints, Bounding-Boxen, Schwerpunkt-Achsen, Geschwindigkeiten, Tiefentest; **Linienfarbe** (Haken „Eigene Linienfarbe“, Farbrad, Schnellwahl Gelb/Cyan/Weiß/Magenta/Orange; Standard Gelb, in `conf.json` gespeichert). Aus = Jolt-Farben (grau/grün, auf dunklem Grund schlecht sichtbar). Gleise und Wagen haben dieselbe Farbe (Jolt nennt beim Zeichnen den Körper nicht).
- Gleis-Collider (Spline): Radius, Abschnittslänge, Spurweite (greifen beim Loslassen des Reglers), „neu bauen“.
- Zugphysik (nur Anzeige: Geschwindigkeit, Masse, Länge) und je Wagenmodell die erkannten Teile (COL/HULL/BOGIE/WHEEL/PANTO/NOCOL, Drehgestellabstand) samt Kürzel-Hilfe.

**Grenzen:** Die Wagen-Collider sind kinematisch und folgen der Schienenphysik, es gibt keine Kollisionen oder Reaktionen. Der Neuaufbau der Gleis-Collider beim Wegfahren (> 30 % des Radius, also etwa 75 m) kann bei F3 an einen Hänger verursachen; für echte Physik müsste er schrittweise passieren. `vehicle_physics.h/.cpp` wird nicht benutzt (früherer Ansatz).

---

## 🚆 Zug-Bibliothek (`train/`, neu, mit Attrappen getestet)

Code: `rail/train_library.h` (Namespace `trainlib`), Bedienung im **Zug-Tab → „Zug-Bibliothek (Ordner train/)“**. Der Ordner `train/` neben der .exe wird beim Start angelegt. Pro Zug: `train/<Name>.glb` (Modell) + `train/<Name>.json`.

```json
{
  "version": 1, "name": "Test-Triebwagen", "description": "",
  "tractiveForce_kN": 110, "power_kW": 1200, "brakeForce_kN": 150,
  "maxSpeed_kmh": 120, "adhesion": 0.3, "couplingGap_m": 0.5,
  "cars": [ { "model": "train/test_train.glb", "length_m": 20, "bogieSpacing_m": 13,
              "mass_t": 60, "powered": true, "count": 1 } ]
}
```
- **Laden** („In Map laden“): übernimmt den Zug in die Map; steht die Map auf einem Gleis, wird der Zug dort neu gesetzt. **Speichern:** schreibt den Zug aus der Map unter dem Dateinamen (gleiche Nachbarwagen als `count`); beim Speichern gehen eigene Zusatzschlüssel der Datei verloren. **Neu anlegen:** JSON mit Standardwerten für ein gewähltes Modell.
- Fehlende Schlüssel behalten die Standardwerte, Werte werden begrenzt; eine Datei ohne Wagen wird abgelehnt (der Zug in der Map bleibt unverändert). Defekte Dateien erscheinen in der Liste als „(defekt)“.
- **Antrieb-Bereich im Zug-Tab:** neue Zeile „Anfahrbeschleunigung“ (Zugkraft / Gesamtmasse; Ändern setzt die Zugkraft passend), dazu Haftgrenze, Bremsverzögerung, Gesamtmasse und angetriebene Masse. Das sind **Näherungen**, nicht die Rechnung aus `train.cpp`.
- **Test-Zug:** `train/test_train.glb` + `train/test_train.json`: roter Triebwagen, 20 m lang, 2,8 m breit, `COL_Wagenkasten`, `BOGIE_vorne/hinten` (13 m Abstand), 8 × `WHEEL_…` (Achse X, Radius 0,46 m), `PANTO_1`, Fenster, Zierstreifen, Frontscheibe vorn (+Z). Die JSON beschreibt zwei Wagen (60 t, der erste angetrieben), 110 kN, 1200 kW, 150 kN Bremse, 120 km/h. Modell mit trimesh geprüft; Laden im Renderer **nicht** getestet.
- Es werden nur die bisher im Editor bekannten Felder von `TrainConfig`/`CarConfig` gespeichert.

---

## 🌲 Wald-Leistung: Ausdünnen und Sortieren (neu, Hilfsfunktionen getestet, nicht gestartet)

Gilt für **Instanzen von Modellen mit Alpha-Test-Material** (Bäume, Sträucher; erkannt an `alphaCutoff > 0`), nicht für Gleise oder Gebäude. In `Renderer::drawModelInstanced`.
- **Ausdünnen** (`foliageThinStart/End/Keep`): ferne Bäume werden pro Baum fest zufällig weggelassen (Hash der Weltposition, kein Flackern, ein Baum, der bei 500 m bleibt, bleibt auch bei 300 m). Dichte fällt von 100 % bei `Start` auf `Keep` bei `End`. Standard: Niedrig 200/500 m, 35 %; Mittel 300/700 m, 50 %; Hoch aus. Im Profiler unter „Ausgedünnt“.
- **Sortieren** (`sortFoliage`, Standard an): nahe Instanzen eines Laub-Modells (ab 256) werden grob von vorn nach hinten gezeichnet (Zählsortierung in 64 Stufen, O(n)), damit Early-Z dahinterliegende Blatt-Fragmente verwirft, bevor der Laub-Shader läuft. Das ist im dichten Wald der größte GPU-Fresser (Überzeichnung).
- **Einstellbar** im Grafik-Tab unter „Wald-Leistung“ und in `conf.json` (`graphics.foliage`: `thinStart`, `thinEnd`, `thinKeep`, `sort`); die Qualitätsstufen setzen die Ausdünnung.
- **Getestet** mit Testprogramm: Hash gleichverteilt (Abweichung unter 1 %), Dichte nach Entfernung stimmt, Sortierung vollständig und innerhalb einer Stufe geordnet. **Nicht gemessen**, wie viel das in der Engine bringt.
- **Grenzen:** Das Ausdünnen macht den fernen Wald sichtbar lichter (bei Nebel kaum zu sehen); Bäume werden nicht größer skaliert. Der Wert der Sortierung hängt davon ab, ob die Grafikkarte Early-Z mit `discard` unterstützt (die meisten tun es).

---

## 🛠️ Editor (aufgeräumt und erweitert)

**Aufbau**
- **Map-Tab** nach Häufigkeit sortiert: Warnungen/Meldungen und Rückgängig/Wiederholen oben, dann Objekt hinzufügen, Objekte der Map, Auswahl, Ausrichten (frei), Raster-Schrittweiten; Datei, Startkamera und Chunks sind eingeklappt.
- **Gleis-Tab:** Gleisliste und Eigenschaften einklappbar; Schiene, Schwelle, Schienen- und Schwellenabstand pro Gleis; „Standard-Schiene" und „Standard-Schwelle" für neue Gleise.
- **Zug-Tab:** Wagen eingeklappt mit Kurzinfo im Titel (Länge, Masse, Antrieb); „Platzieren" ist nur offen, solange kein Zug auf einem Gleis steht.
- **Physik-Tab** (neu), siehe Abschnitt „Physik-Anzeige“. **Zug-Tab:** Zug-Bibliothek und Anfahrbeschleunigung, siehe „Zug-Bibliothek“.
- Inspector etwas breiter, Tabs dürfen schrumpfen.

**Ausrichten (frei)** (gilt für alle gewählten Objekte, Drehung um den Mittelpunkt jedes Objekts)
- Drehen um X/Y/Z in einstellbaren Schritten, in **Weltachsen** oder **Achsen des Objekts**.
- Drehen um eine **beliebige Achse** mit beliebigem Winkel.
- **Waagerecht** (Neigung entfernen, Blickrichtung bleibt), **An Gelände** neigen (Normale aus vier Nachbarhöhen), **Rotation 0**.
- **Versatz** um genaue Meter in Welt- oder Objektachsen.
- Rechnet im selben Euler-Format wie das Gizmo (ImGuizmo). Die Rechnung wurde mit der echten ImGuizmo-Bibliothek numerisch getestet.

**Achsensperre** (Frei / X / Y / Z)
- Gizmo: nur der gewählte Pfeil bzw. Ring wird gezeichnet; beim Verschieben zählt zusätzlich nur der Anteil entlang der Achse (Welt- oder Objektachse laut „Lokal").
- Ziehen im Bild (`main.cpp`): frei = waagerecht auf der Höhe des Objekts; mit Sperre nur auf **einer Weltachse**; **Y = senkrecht**. Alternativ beim Anklicken **X / Y / Z halten**.
- Zieht das Gizmo gerade, wird das Ziehen im Bild abgebrochen (`gizmoUsing()`), damit beides nicht gleichzeitig wirkt.

**Bekannte Eigenheiten**
- Das Zahlenfeld „Rotation" zeigt bei manchen Drehungen ungewohnte Werte (z. B. 180 / 90 / 180 statt 0 / 90 / 0). Die Lage stimmt; so rechnet ImGuizmo Drehungen in Winkel um.
- Im allerersten Bild eines Gizmo-Zugriffs kann das Objekt noch einmal kurz frei zucken.
- In den Tabs „Gleis" und „Gelände" gehört die Maus dem jeweiligen Werkzeug: Modelle anklicken und ziehen geht nur in den anderen Tabs.
- Das Ziehen im Bild nutzt immer Weltachsen, auch wenn „Lokal" an ist.

---

## 🪨 Gelände an Gleis anpassen und Schotterbett (neu, am 22.11.)

- **Gelände anpassen:** Gleis-Tab → „Gelaende“ → „Gelaende an das Gleis anpassen“. Planum (Standard 3 m je Seite, 0,70 m unter der Schienenoberkante) und seitliche Böschung (1 : 2) als Damm oder Einschnitt; „An dieses Gleis“ oder „An alle Gleise“, ein Undo-Schritt. `Terrain::fitToPath` (fehlende Chunks werden angelegt/geladen). Getestet mit Testprogramm: Abweichung unter der Achse bis 0,04 m (Kurve), Undo stellt den Zustand wieder her.
- **Schotterbett:** pro Gleis (`ballast`, `ballastWidth`, Standard an, 3,6 m), erzeugt aus der Gleisform (Trapez mit Böschung 1 : 1,5, Krone 0,2 m unter der Schienenoberkante), folgt Kurven, Steigung und Überhöhung, kein Modell nötig, eigene erzeugte Kachel-Textur. Wird wie die Schienen pro Gleis zwischengespeichert (nur geändertes Gleis wird neu gebaut). Unter dem Weichenmodell läuft der Schotter durch (zwei Gleise überlappen).
- **Schotterende und Weichen (22.11.):** An freien Gleisenden läuft der Schotter 2 m weit abgerundet aus (Querschnitt schrumpft elliptisch zur Spitze); an Verbindungen/Weichen gibt es keine Kappe. Unter jeder Weiche liegt statt der überlappenden Einzelbetten **ein** durchgehendes Schotterbett (30 m, zur Abzweigseite breiter, `RailScene::addSwitchBallast`), die Betten der angeschlossenen Gleise beginnen erst hinter dem Weichenmodell. Mit Testprogramm geprüft (Zonen, keine verkehrten Dreiecke, Seite -X). Der Weichen-Schotter nutzt den Radius 190 m des Modells (`kSwitchModelRadius`).
- **Grenzen:** Das Gelände hat nur alle `cellSize()` Meter (Standard 4 m) einen Höhenpunkt, ein schmales Planum wird dadurch leicht verwaschen (bis ca. 0,2 m); Brücken/Tunnel/Bahnsteige fehlen; bei gekippter Überhöhung wird das Planum waagerecht angelegt; „Standard“ nach Neustart: alte Maps bekommen automatisch Schotterbett (Standard an).
- **Nur kompiliert/getestet mit Attrappen, nicht in der Engine gestartet.**

---

## 🎯 Gizmo und Weichen im Editor (neu, ungetestet in der Engine)

- **Verschieben-Gizmo:** ImGuizmo wird nur noch für Drehen/Skalieren benutzt. Verschieben macht ein eigenes Gizmo mit drei Pfeilen (X rot, Y grün, Z blau): ein Pfeil anklicken und ziehen bewegt **nur** entlang dieser Achse (nächster Punkt der Achse zum Mausstrahl). Gilt für Map-Objekte (Welt- oder Objektachsen laut „Lokal“, Raster, Mehrfachauswahl) und Gleispunkte. Achsensperre zeigt nur den gewählten Pfeil. Es gibt keine Flächen-Griffe mehr (Bewegung in zwei Achsen: Ziehen im Bild).
- **Weiche per Klick:** Gleis-Tab → „Verbindungen und Weichen“ → „Weiche per Klick auf ein Gleis setzen“. Klick auf eine Stelle eines Gleises (mind. 8 m vom Ende): das Gleis wird dort geteilt, ein Abzweig (Seite, Radius, Länge wie bei „Weiche anlegen“, Richtung: in/gegen Streckenrichtung) angelegt. Vorschau am Mauszeiger, Esc beendet. Drei Undo-Schritte.
- Grenzen: nach dem Teilen kann die Tangente am Teilungspunkt um etwa 0,5° abweichen. Das Weichenmodell passt nur zu R = 190 m.

---

## 🔭 Modell-LOD per Namensmuster (neu, mit Testprogramm geprüft, nicht in der Engine gestartet)

Gilt **automatisch für jedes** über `Renderer::loadGlbModel` geladene Modell (Map-Objekte, Wagen, Gleisteile) und für Instancing.

| Name im GLB (Node oder Mesh) | Bedeutung |
|---|---|
| `[Name]_LOD_0` | volles Modell, wird **nah** gezeichnet |
| `[Name]_LOD_1` | stark vereinfachte Version, wird **fern** gezeichnet |

- **Umschaltung:** `RenderSettings::lodDistance` (Editor: „LOD-Distanz“). LOD_0, solange irgendein Teil der Gruppe innerhalb der Distanz liegt, danach LOD_1. `0` = aus (immer LOD_0).
- **Exklusiv:** beide Stufen einer Gruppe rechnen mit derselben gemeinsamen Kugel (Mitte + Radius); die Entscheidung hängt nur davon ab, nicht vom Culling des einzelnen Nodes. Bei Instancing landet jede Instanz im Puffer entweder bei den nahen oder bei den fernen, LOD_0 zeichnet nur die nahen, LOD_1 nur die fernen.
- **Namen:** Groß-/Kleinschreibung egal, `_ - . Leerzeichen` als Trenner, auch `LOD0`, Blender-Duplikat `.001` am Ende wird ignoriert. Nur die Stufen 0 und 1 gibt es. `three_LOD_2` ist **kein** LOD-Name (wird normal gezeichnet).
- **Vererbung:** hat ein Node keinen LOD-Namen, zählt der Name seines Meshes, dann der nächste benannte Vorfahre (LOD-Node mit Kindern = alle Kinder gehören zu dieser Stufe).
- **Waisen:** hat eine Gruppe nur LOD_0 oder nur LOD_1, wird sie immer gezeichnet; die Konsole nennt sie beim Laden („unvollstaendig“).
- **mergeStatic:** Batches werden pro Gruppe und Stufe getrennt, LOD_0 und LOD_1 landen nie im selben Mesh.
- **CPU-Modus** (`loadGlbGeometry`, Schiene/Schwelle zum Verformen): liefert nur LOD_0, nie beide.
- **Altes Teile-LOD** (`schwelle`/`sleeper` im Namen = nur nah) bleibt unverändert. **Geändert:** `lod1` im Namen gilt nicht mehr als „nur nah“; `xyz_lod1` wird jetzt als LOD-Stufe 1 gelesen.
- **Grenzen:** keine Hysterese (an der Grenze kann ein Objekt bei zitternder Kamera umschalten), keine Überblendung. Bei Instancing entscheidet die Kugel des **ganzen Modells** für alle Gruppen gemeinsam.

### LOD_1 zur Kamera drehen (Billboard, im Editor wählbar)

- **Wo:** Editor → Grafik → „LOD_1 zur Kamera drehen“ (Liste mit Filter, „nur aktive“, „nur Modelle mit LOD_1“, Sammelaktionen „Aus / Hochachse / Voll“ für alle sichtbaren) und im Objekt-Inspector direkt unter „Modell“. Oben in der Liste steht immer das Modell des gewählten Objekts.
- **Modi pro Modelldatei:**
  - **Aus** – LOD_1 bleibt wie modelliert.
  - **Hochachse** – dreht sich nur um die senkrechte Achse zur Kamera (Bäume, Schilder bleiben aufrecht).
  - **Voll** – schaut aus **jeder** Kameraposition zur Kamera, auch von oben und unten. Gekippt wird um die Unterkante der Gruppe, der Fuß bleibt am Boden.
- **Vorschau:** „LOD_1 erzwingen (Vorschau)“ zeigt überall die ferne Stufe, damit man das Drehen aus der Nähe prüfen kann (nicht gespeichert, Schwellen bleiben).
- **Blickrichtung der Fläche:** wird beim Laden aus den Normalen der LOD_1-Teile bestimmt. Ohne eindeutige Richtung (z. B. Kreuz aus zwei Karten) gilt +Z.
- **Gilt pro Modelldatei** (alle Objekte damit), sofort und ohne Neuladen. Gespeichert wird **pro Map** in `<Map-Ordner>/lod_billboards.txt` (ein Pfad pro Zeile, ohne Zusatz = Hochachse, `pfad | full` = Voll; **keine Kommentarzeile** mehr; Pfade relativ zum exe-Ordner). Jede Änderung wird sofort gespeichert. Beim Start und bei jedem Map-Wechsel (`openMap`) werden zuerst alle Modi zurückgesetzt, dann die Datei der Map gelesen; „Speichern unter“ kopiert die Datei mit dem Map-Ordner. **Vorlage:** gibt es die Datei in der Map noch nicht, wird einmalig die alte `<exe-Ordner>/lod_billboards.txt` gelesen; geändert wird dann in den Map-Ordner geschrieben (die alte Datei kann danach gelöscht werden). Die Datei entsteht erst bei der ersten Änderung. Nicht Teil von Undo/Redo und nicht in `map.json`. Ein Umschalten macht das gecachte Szenenbild ungültig („Nur bei Änderung rendern“).
- **Instancing:** die fernen Instanzen bekommen pro Billboard-Gruppe gedrehte Kopien der Matrizen hinter den normalen. Nur LOD_1-Nodes dieser Gruppe lesen sie, andere Teile des Modells bleiben unverändert.
- **Grenzen:** keine Überblendung beim Umschalten. Modelle ohne `_LOD_1` zeigen „(kein LOD_1)“, der Modus bewirkt dort nichts.

## 🧩 Modell-Physik per Namens-Kürzel

Der **Objektname** (Node-Name im GLB, in Blender der Objektname) muss mit dem Kürzel **beginnen**, Groß-/Kleinschreibung egal. Danach folgt `_`, `-`, `.` oder Leerzeichen, z. B. `COL_body`, `wheel-1`, `Bogie.front`.

| Kürzel | Wirkung | Wird gezeichnet? |
|---|---|---|
| `COL_` | Kollisionsbox (OBB aus den Bounds des Nodes) | nein |
| `HULL_` | konvexe Hülle aus den Vertices (max. 256 Punkte, auf 1 cm gerundet) | nein |
| `BOGIE_` | Drehgestell, Box-Collider. Auch ein leerer Node (Empty) als Punktmarke möglich. Mit ≥ 2 Stück ergibt sich der Drehgestellabstand aus dem Z-Abstand. | ja |
| `WHEEL_` | Rad, Zylinder-Collider. Achse = dünnste Ausdehnung, Radius aus dem Mesh. | ja |
| `PANTO_` | Stromabnehmer, Box-Collider | ja |
| `NOCOL_` | explizit nur Anzeige, keine Physik | ja |
| *(kein Kürzel)* | nur Anzeige, keine Physik (wie bisher) | ja |

**Regeln und Annahmen**
- Modell zeigt nach vorne (**+Z**), oben ist **+Y**, Ursprung = **Mitte zwischen den Drehgestellen** (so wie die Wagenpose in `train.cpp`).
- Das Kürzel gilt nur für den Node selbst, **nicht für Kinder**.
- Das Erkennen läuft vor dem Zusammenfassen (`mergeStatic`), deshalb funktioniert es auch mit `mergeStatic = true`.
- Fehlen Kasten-Teile (`COL_`/`HULL_`) oder Drehgestelle im Modell, gelten die alten Standardformen (Box 2,9 × 3,2 m, Kugeln 0,45 m).
- Beim Laden wird eine Zeile ausgegeben, z. B. `Modell-Physik (…): 2 COL, 0 HULL, 2 BOGIE, 8 WHEEL, 1 PANTO, Drehgestellabstand 14.2 m`. Fehlt sie, hat das Modell keine erkannten Teile.
- Die Collider werden neu gebaut, wenn sich Modell, Teileanzahl, Drehgestellabstand oder Wagenlänge ändern.

---

## 🔀 Weichen (neu, nur kompiliert)

**Modell** (`weiche_erzeugen.py` erzeugt es, Parameter oben im Skript)
- Meter, Oben = +Y, Länge +Z (30 m), Schienenkopf-Mitte x = 0, Oberkante y = 0. **Ursprung = Zungenspitze** = `Junction::pos`; Stammgleis auf der −Z-Seite.
- Abzweig: Kreisbogen R = 190 m, Herzstück bei z ≈ 23,9 m (1:9). Teile: zwei Stockschienen, Zunge, Abzweigschienen, Herzstück, Schwellen (nach Abzweigseite länger).
- Node-Namen `Schiene_*` und `Schwelle_*`, keine Physik-Kürzel (nur Anzeige).
- **Seiten:** nach der Überhöhungs-Konvention in `track.h` (Rechtskurve = Überhöhung +, Richtung dreht nach −X) zweigt `weiche_rechts.glb` nach −X ab, `weiche_links.glb` (gespiegelt) nach +X. `RailScene` wählt das Modell aber nach der **tatsächlichen** Abzweigrichtung, die Benennung ist also nur Kosmetik.

**Benutzung**
- Gleis A endet am Punkt P. Ein gerades Gleis B beginnt an P, ein Abzweig C beginnt an P. C am besten mit `RailWorld::addBranch(A, true, spec)` und `spec.radius = 190`, `spec.transition = 0`.
- Die Verbindung hat dann 3 Enden → Weiche (Stamm = A, Weichenstellung wie bisher per Taste T / Klick).

**Einschränkungen**
- Das Modell passt nur, wenn die angeschlossenen Gleise ungefähr der Modellgeometrie folgen (R = 190 m, erste 30 m). Sonst weicht das Bild vom Gleis (und damit vom Zug) ab.
- Die Weichen-Modelle sind rein optisch, die Zugfahrt über die Weiche braucht `nextTrack` in `train.cpp` (siehe Abweichung unten).
- `Renderer::loadGlbModel` unterscheidet Schiene und Schwelle über die Node-Namen (`Schwelle_*` = nur nah). Das passt zu den Weichenmodellen. Das neue Modell-LOD (`_LOD_0`/`_LOD_1`) ist davon unabhängig.
- Das Schienenprofil im Modell ist UIC60-ähnlich und wurde ohne Blick auf `schiene_gerade.glb` gewählt.
- Widerspruch im Code: der Kommentar bei `railFrameAt` nennt X = „rechts“, die Überhöhungs-/Kurvenlogik meint rechts = −X. Die Weichenwahl ist davon unabhängig (geometrisch), die Benennung im Gleis-Tab könnte aber verwirren.

---

## 🛤️ Kurvenplaner (neu am 05.12.)

**Problem vorher:** Der Spline läuft durch jeden Kontrollpunkt. Wer Punkte per Strg+Klick an einer Ecke setzt (z. B. 90°), bekommt dort einen Knick mit Radius von wenigen Metern. Das ist weder realistisch noch fahrbar.

**Lösung (`Track::roundPolygon`, `setDesign`, `roundCorners`):** Die geklickten Punkte sind der **Entwurf** (Tangentenpolygon). Jede Ecke wird durch Übergangsbogen (Klothoide) – Kreisbogen – Übergangsbogen ersetzt. Der Bogen **beginnt vor der Ecke und endet dahinter** (Tangentenlänge, bei 90° und R = 300 m je ca. 325 m), die Ecke liegt nicht mehr auf dem Gleis. Start- und Endpunkt bleiben exakt.
- **Platz:** Passen die Tangenten zweier Ecken nicht auf die Strecke dazwischen (abzüglich „Mind. Gerade“), wird der Radius automatisch verkleinert. Unter der Warnschwelle (`m_minRadiusLimit`, Standard 150 m) wird die Ecke rot gemeldet; ab Radius 40 m abwärts (`hardMinRadius`) oder bei Knick über 170° bleibt die Ecke eckig und wird als „zu wenig Platz“ gemeldet.
- **Höhe:** Das Profil des Polygons wird nach Strecke auf den Bogen übertragen (stetige Steigung über die Ecke). Bei „Neue Punkte aufs Gelände setzen“ werden die Höhen danach ans Gelände gelegt.
- **Überhöhung/Übergangsbogen:** aus den Einstellungen von „Bogen und Gerade“ bzw. „Überhöhung“ (Entwurfsgeschwindigkeit).
- **Entwurf:** wird in `rail.json` mitgespeichert (`design`), solange die Gleispunkte unverändert sind (Prüfsumme). Wird ein Punkt von Hand bewegt, ist der Entwurf ungültig und wird ignoriert. Undo/Redo nimmt den Entwurf mit.

**Bedienung (Gleis-Tab → „Kurvenplaner (Ecken abrunden)“)**
- **„Beim Setzen automatisch abrunden“** (Standard **an**): Strg+Klick hängt einen Eckpunkt ans Ende an, die vorige Ecke wird sofort zum Bogen. Ein kurzes Startstück (< 30 m, z. B. von „Neues Gleis“) wird dabei durch den ersten Klick ersetzt. Gilt für Gleise ohne Punkte, mit 1–2 Punkten oder mit gültigem Entwurf; sonst wird normal ein Punkt gesetzt und eine Meldung gezeigt.
- **„Ecken abrunden“** für ein Gleis, das schon als eckiges Polygon gezeichnet wurde; danach **„Neu abrunden“** mit anderem Radius. **„Wieder eckig (bearbeiten)“** setzt die Punkte auf die Eckpunkte zurück, **„Entwurf vergessen“** behält die Kurven, rundet aber nicht mehr neu.
- Im Bild: Eckpunkte des Entwurfs als gelbe Quadrate mit dünner Linie; Auswertung je Ecke (Knick, Radius, grün/gelb/rot) im Tab.

**Zusätzlich für die Zugfahrt:** `Track::radiusAtS(s)` und `Track::curveSpeedLimit(s, maxLateralAcc = 0.65)` (Radius und empfohlene Höchstgeschwindigkeit in m/s, Überhöhung wird angerechnet).

**Grenzen:** Der Radius gilt für alle Ecken eines Gleises gleich (verkleinert nur bei Platzmangel). Bereits gebogene Gleise ohne Entwurf nicht mit „Ecken abrunden“ behandeln (Punkte im Abstand weniger Meter gelten sonst als Ecken). Nach dem Abrunden bewegte Punkte (Gizmo) machen den Entwurf ungültig. Ein Weichenabzweig ist weiter ein eigenes Gleis mit festem Radius.

---

## 🕹️ Fahrpult und Kurvenphysik (neu am 05.12.)

**Fahrpult** (`drawHud` in `main.cpp`, unten Mitte, über ImGui-Vordergrund-Zeichenliste, auch bei ausgeblendetem Editor mit F1): Tacho mit Skala bis zur Höchstgeschwindigkeit des Zuges (Bogen grün, rot bei Überschreitung des Kurventempos), gelbe Marke = empfohlene Kurvengeschwindigkeit, große km/h-Anzeige, Fahrstufe (8 Segmente), Wendeschalter (VOR/RUECK), Bremse (4 Segmente, in %), Zugkraft in kN, Steigung in %, Kurvenlimit bzw. „Gerade Strecke“ und eine gelbe Warnung „Kurve in x m: max y km/h“, wenn der Zug auf den nächsten 500 m zu schnell für eine Kurve ist. Zeile mit der Tastenbelegung am unteren Rand. Skaliert mit der Fensterhöhe.

**Kurvenphysik** (`train.cpp`): Kurvenwiderstand nach Röckl (R ≥ 300 m: 650/(R−55) ‰, darunter 500/(R−30) ‰ des Gewichts), gemittelt über Zugspitze, Mitte und Ende. Neue Getter an `Train`: `tractiveForce()`, `gradient()`, `curveResistance()`, `curveLimit()` (strengste empfohlene Geschwindigkeit unter dem Zug) und `curveLimitAhead(world, dist, &atDistance)` (folgt Weichen entsprechend der Stellung). Basis ist `Track::curveSpeedLimit(s)`: v = √((0,65 m/s² + g·tan(Überhöhung))·R).

**Grenzen:** Die Kurvengeschwindigkeit wird nur angezeigt, nicht erzwungen. Keine Zwangsbremsung, kein Entgleisen, keine Signale. Das Fahrpult nutzt die Standardschrift von ImGui (kein Foto-Instrument). Die Tastenbelegung ist fest.

---

## 🧩 Mehrere Abschnitte importieren (Folge-Import, neu am 06.12.)

**Problem:** Eine lange Strecke (z. B. Selzthal–St. Michael, ca. 58 × 29 km) importiert man in mehreren Abschnitten. Früher bekam jeder Import seine eigene Mitte und seinen eigenen Nullpunkt der Höhe, die Abschnitte passten nicht zusammen (im Test 87 m Höhenfehler an der Naht).

**Lösung:** Der **erste** Import legt Lage (UTM-Mitte ↔ Spielkoordinaten, Maßstab, Zone) und **Höhenbezug** (Bezugshöhe, Versatz, Überhöhung) in `<map>/terrain/georef.json` fest. Jeder weitere Import mit gleicher UTM-Zone setzt die Karte anhand ihrer Koordinaten automatisch richtig neben die vorhandenen, mit demselben Höhenbezug („Folge-Import“, Häkchen im Import-Abschnitt, Standard an). Mitte, Maßstab und Höhenfelder sind dann gesperrt, der Editor zeigt die berechnete Mitte. Zum Beginn einer ganz neuen Karte das Häkchen ausschalten.

**Nähte:** Abschnitte mindestens 300 m überlappen lassen, „Randverlauf“ (Standard 150 m) mischt den Rand in das schon vorhandene Gelände. Getestet: zwei Abschnitte mit 200 m Überlappung, Abweichung an der Naht 0,03 m gegenüber der Referenzfläche (ohne gemeinsamen Höhenbezug 87 m).

**Zone:** Die UTM-Zone einer `.asc` steht nicht in der Datei, nur in der `.prj` daneben; `terrain_import.h` liest sie (z. B. „WGS 84 / UTM zone 33N“, auch Südhalbkugel). Ohne `.prj` trägt man Zone und Hemisphäre im Gelände-Tab ein. Folge-Import nur bei gleicher Zone und Hemisphäre. Getestet gegen pyproj: Wien/Rottenmann (33N), Sydney (56S), Kapstadt (34S), Seattle (10N), Oslo (32N), Abweichung unter 1 cm.

**Grenzen:** Polygon-Masken (Clip by mask) in QGIS nicht verwenden: Lücken (NODATA) werden mit dem tiefsten Wert gefüllt und ergeben Gruben/Plateaus. Immer nur die rechteckige Ausdehnung (Extent) des Polygons verwenden. Gedrehte Karten gibt es nicht (Norden ist immer −Z). Der Folge-Import setzt die Lage der ersten Karte voraus; bei einer vor dieser Änderung importierten Karte fehlt der Höhenbezug (einmal neu importieren, oder die erste Karte neu ansetzen).

---

## 🗺️ 2D-Karte, Linientypen, Prüfansicht (neu am 07.12., ersetzt die OSM-Anzeige)

**OSM wurde komplett entfernt** (Skript `osm_herunterladen.py`, OSM-Teil in `geo_overlay.h`, Anzeige und Knöpfe im Editor). Orientierung wie im TSC-Editor, ohne Fremddaten und ohne Breite/Länge von Hand:

- **2D-Karte (Taste 9, auch Knopf im Gelände-Tab):** Fenster mit dem ganzen Gelände von oben (Höhenfarbe + Schummerung aus Nordwest), Gleise, Kamera (gelb) und Zug (rot). Ziehen = verschieben, Mausrad = zoomen, **Strg+Klick = Kamera dorthin** (lädt das Gelände dort sofort). Maßstab und Norden (oben = −Z), Tooltip mit x/z/Höhe. Die Übersicht kommt aus `Terrain::buildOverview` (liest geladene Chunks und Chunk-Dateien, ohne den Speicher zu belasten), Genauigkeit 16–128 m wählbar. Nach dem Import öffnet sich die Karte automatisch und die Kamera steht über der Kartenmitte.
- **Streckenbau-Schritte (Gelände-Tab):** Liste in der TSC-Reihenfolge (Gelände, Gleise, Kurven prüfen, Gelände anpassen, Zug) mit Häkchen.
- **Linientypen:** `Track::lineType` (Hauptstrecke, Nebenstrecke, Güter/Werk, Rangier), gespeichert in `rail.json` (`lineType`). Mindestradius je Typ im Gleis-Tab einstellbar (Voreinstellung 300/200/100/75 m), steuert Warnungen, Fehlerliste, Kurvenplaner und die rote Anzeige im Bild. `m_minRadiusLimit` folgt dem gewählten Gleis (`syncMinRadius`).
- **Prüfansicht (Gleis-Tab):** Gleis färben nach Kurvenradius, Steigung, Überhöhung oder empfohlenem Kurventempo (grün/gelb/rot), im Bild und auf der 2D-Karte (`trackViewColor`, `Track::bankAt`, `stationAt`).

**Getestet (Attrappen/Mock):** `buildOverview` (im Speicher und von der Platte, Wert gegen `heightAt`), 2D-Karte zeichnet Gelände/Gleise/Kamera, Zoomstufen begrenzen die Zahl der Rechtecke (weit heraus 2, nah 2500, Standard ca. 4000), Prüfansichten liefern Farben, Kamerasprung, Mindestradius je Typ. **Nicht getestet:** echtes ImGui (Mausbedienung, Zoom, Fenster), Aussehen, Leistung bei 25 000 Chunks.

**Grenzen:** Die 2D-Karte zeigt nur Gelände, keine Straßen, Flüsse oder Orte (dafür ein Luftbild als Kachel-Textur verwenden). Die Übersicht wird nach Malen, Anpassen und Import automatisch nachgezogen (bei offener Karte, Ansicht bleibt), nicht aber nach Undo/Redo (dann „Neu berechnen“). Mindestradien je Typ werden nicht in der Map gespeichert (Voreinstellung bei jedem Start).

---

## ▶️ Skripte per Knopf im Editor (neu am 06.12.)

**Was:** Die Python-Skripte laufen jetzt aus dem Editor, ohne Terminal. `ui/tool_runner.h` (`ToolRunner`) startet ein Programm in einem Hintergrund-Thread (`popen`, stdout und stderr zusammen), das Bild hängt nicht. Aufruf `python3 -u <Skript> <Argumente>` (Windows: `python`), Argumente werden in Anführungszeichen gesetzt (Leerzeichen und Anführungszeichen in Pfaden sind erlaubt).

**Knöpfe:**
- Gelände-Tab → **Texturen** → „Kachel-Texturen aus Bild erzeugen“: Bild aus `heightmaps/` wählen (.tif/.png/.jpg), Auflösung je Chunk (64/128/256), startet `terrain_textur_kacheln.py` mit dem Map-Ordner und der Chunk-Größe, liest danach die Kacheln neu ein.
- Unter dem Knopf läuft eine Anzeige („Skript läuft …“) mit den letzten 8 Zeilen der Ausgabe und dem Fehlercode.

**Wo die Skripte liegen müssen:** `<Asset-Ordner>/tools/` (gesucht wird außerdem direkt im Asset-Ordner, in `../tools/` und in `./tools/` neben dem Arbeitsverzeichnis). Sonst meldet der Editor „… nicht gefunden“.



**Grenzen:** Kein Abbrechen (der Prozess läuft zu Ende; bei Netzproblemen bis zu einigen Minuten). Nur ein Skript gleichzeitig. Der öffentliche Overpass-Server ist für wenige Abfragen gedacht; das Spiel startet sie nur auf Knopfdruck, nie automatisch. Der Editor ruft externe Programme auf: Skripte nur aus vertrauenswürdiger Quelle in `tools/` legen.

---

## 🖼️ Kachel-Texturen fürs Gelände: Luftbild/Karte (neu am 06.12.)

**Idee:** Das Gelände hatte eine einzige Bodentextur. Jetzt kann **jeder Chunk ein eigenes Bild** bekommen (z. B. Luftbild oder Karte), das Kante an Kante auf den Chunk gelegt wird. Chunks ohne Bild behalten die Bodentextur.

**Ablauf:**
1. Höhenkarte importieren (legt `<map>/terrain/georef.json` an).
2. Ein georeferenziertes Bild im **gleichen Koordinatensystem wie die Höhenkarte** (UTM, nach Norden ausgerichtet, ohne Drehung) bereitstellen. In QGIS z. B. eine Luftbild-/Kartenebene laden und mit „Karte in Raster konvertieren“ (Projekt-KBS = EPSG der Höhenkarte, Ausdehnung = Polygon-Extent, 1–2 m je Pixel) als GeoTIFF/PNG ausgeben.
3. `python3 terrain_textur_kacheln.py bild.tif <Mapordner> [--texels 128]` schneidet das Bild in `<map>/terrain/tex/<cx>_<cz>.png`. Georeferenz aus GeoTIFF-Tags, Weltdatei (`.wld/.pgw/.jgw/.tfw`) oder `--bounds`. Braucht `pip install pillow`.
4. Editor: Gelände-Tab → Texturen → „Kachel-Texturen neu einlesen“. Schalter „Kachel-Texturen verwenden“ (wird in `terrain.cfg` als `photo=0/1` gespeichert).

**Technik (`terrain.cpp`):** `Terrain::chunkTexture` lädt `tex/<cx>_<cz>.png` einmal pro Chunk über `renderer.loadTextureFile` und merkt sich die ID (`m_chunkTex`); fehlende oder kaputte Dateien merkt es sich als „keine“ (`m_noChunkTex`). Im Mesh bekommt ein Foto-Chunk UV 0..1 mit einem halben Texel Abstand zum Rand (kein Durchscheinen am Nachbarrand, unabhängig von der Wiederholungs-Einstellung des Samplers). Die Pixelgröße wird aus dem PNG-Kopf gelesen. API: `setChunkTextures`, `chunkTexturesEnabled`, `chunkTextureCount`, `reloadChunkTextures`.

**Getestet (Attrappen):** Foto-Chunk bekommt die Datei und UV (0,5/N … (N−0,5)/N), andere Chunks behalten die Bodentextur, Neubau des Meshs lädt die Datei nicht erneut, Ein-/Ausschalten, kaputte Datei → Rückfall. Skript: Lage der Pixel in den Kacheln gegen ein Testbild mit Farbverlauf geprüft (Mitte und Rand, teilweise gedeckte Randchunks mit Füllfarbe). **Nicht getestet:** Aussehen im Renderer (Mip-Maps, Nähte, Farbraum sRGB), Leistung mit vielen Foto-Chunks, Skript mit echten GeoTIFFs aus QGIS.

**Grenzen:** Der Renderer gibt Texturen nicht frei: jeder besuchte Chunk behält sein Bild im Grafikspeicher (128 px ≈ 85 KB, 256 px ≈ 340 KB; „neu einlesen“ lädt erneut und verbraucht dafür neuen Speicher). Eine Strecke mit ~2000 besuchten Chunks braucht bei 128 px ca. 170 MB. Keine Detail-Textur darüber, keine Mischung zwischen Foto und Bodentextur, kein Abblenden mit Abstand. Das Luftbild zeigt Schatten, Bewuchs und Gebäude von heute. **Lizenz der Bilder prüfen** (z. B. basemap.at CC BY 4.0, BEV-Orthofoto CC BY 4.0, Quelle nennen). Chunk-Größe im Skript standardmäßig 256 m (`--chunk`).

---

## ⛰️ Höhenkarten-Import (neu am 05.12.)

**Wo:** Tab **Gelände** → Werkzeug „Gelände malen“ → Abschnitt **„Höhenkarte importieren (Berge)“**. Code: `Terrain::importGrid` (`terrain.cpp`), Loader in `terrain/terrain_import.h`.

**Formate:** `.asc` (ESRI ASCII Grid, empfohlen: Punktabstand und Lücken stehen in der Datei), `.pgm` (P5, 8/16 Bit) und `.r16/.raw` (16 Bit Little Endian ohne Kopf, quadratisch oder mit Breite). Bei PGM/RAW gibt man Punktabstand sowie tiefste und höchste Höhe ein. GeoTIFF/PNG vorher mit GDAL oder QGIS in `.asc` umwandeln (`gdal_translate -of AAIGrid dgm.tif dgm.asc`). Dateien liegen im Ordner **`heightmaps/`** neben der .exe (oder absoluter Pfad). Offene Höhendaten z. B. von data.gv.at (Österreich) oder Copernicus DEM; **Lizenz der Daten beachten**.

**Einstellungen:** Mitte der Karte = Kameraposition (oder feste Koordinaten), waagerechter Maßstab (1 = echt), Höhen-Überhöhung, „Tiefsten Punkt auf feste Höhe legen“ (Standard an, sonst liegen Alpentäler bei 600 m und mehr über dem Nullpunkt) mit Höhe, Randverlauf (Standard 150 m: am Kartenrand geht das Gelände in das vorhandene über, sonst Kante). Norden der Karte zeigt nach **−Z**. Bilinear auf das Gelände-Raster (4 m) umgerechnet; Lücken (NODATA) werden mit dem tiefsten Wert gefüllt.

**Ablauf für Berge mit Strecke:** (1) Karte importieren, (2) Gleis mit dem Kurvenplaner setzen, (3) „Höhenprofil glätten / Steigung begrenzen“, (4) „Gelände an alle Gleise anpassen“ (Damm/Einschnitt).

**Undo und Speicher:** Bis ca. 400 Chunks ist der Import mit Strg+Z rückgängig; größere Karten (ab etwa 5 × 5 km) werden **sofort gespeichert und nicht rückgängig** gemacht (Speicher), danach werden weit entfernte Chunks entladen. Vor großen Importen die Map sichern. Ein 9 × 9 km-Gelände sind ca. 1300 Chunks (ca. 22 MB auf der Platte).

**Beispiel:** `hoehenkarte_beispiel.py` erzeugt `heightmaps/beispiel_berge.asc` (9 × 9 km, 600–1700 m, breites Tal in der Mitte) zum Testen ohne echte Geodaten.

**Getestet (Attrappen):** ASC mit Lücken, Lage und Höhe von Hügel und Ecke, Nord = −Z, Randverlauf, Undo, Speichern/Streaming/Neuladen, PGM, RAW, unbekanntes Format. **Nicht getestet:** Darstellung im Renderer (Mesh-Aufbau läuft über 6 Chunks pro Frame, bei vielen Chunks dauert es, bis alles sichtbar ist), Laufzeit großer Karten in der Engine (Import blockiert kurz, grob 1–3 s je 5 Mio. Punkte).

**Grenzen:** Das Gelände hat nur alle 4 m einen Höhenpunkt (Hänge wirken bei 10-m-Daten weich, bei feineren Daten gehen Details verloren). Eine Textur für alles: keine Fels-/Schnee-Materialien nach Höhe oder Neigung. Keine Bäume, kein Wasser. Mesh-Aufbau und Occlusion-Culling bei sehr hohen Bergen nicht gemessen.

---

## 🚆 Zugsteuerung – aktueller Stand: **funktioniert grundlegend, aber nur manuell und nur auf einem Gleis**

### Das ist da
- **Eingabe** (`main.cpp`, neu): `↑`/`↓` = Fahrstufe +/− (0–8), `X` = Fahrstufe 0, `R` = Wendeschalter (nur im Stand), `B`/`V` = Bremsstufe +/− (Viertelschritte), `Leertaste` halten = Vollbremsung, `H` = Fahrpult ein/aus, `T` = Weiche, `C` = Führerstand. Bei angelegter Bremse (> 5 %) fällt die Zugkraft weg. Fahrstufe, Bremsstufe und Wendeschalter bleiben stehen (nicht mehr pro Frame zurückgesetzt).
- **`Train::setInput(throttle, brake)`** → `Train::update()` mit festem Zeitschritt und Schutz gegen die „Spirale des Todes" (max. 12 Schritte pro Frame).
- **Führerstand-Kamera** (Taste C) über `frontPose()` (Augenhöhe 3,2 m über der Schiene). **Neu:** Die Blickrichtung folgt jeden Frame der Fahrtrichtung der Zugspitze (Kurven und Steigungen), leicht geglättet (Gleisstöße, Weichen). Mit gedrückter rechter Maustaste schaut man relativ dazu um (bis ca. 125° zur Seite, Nicken bis ca. 70°). Beim Einschalten Blick geradeaus. Die Kamera schaut immer nach vorn, auch beim Rückwärtsfahren. Nur durchgesehen, nicht gestartet.
- **Wagen** werden aus `TrainConfig` aufgebaut (Länge, Drehgestellabstand, Masse, angetrieben ja/nein, Kupplungsabstand). Der Drehgestellabstand wird durch `BOGIE_`-Teile im Modell überschrieben (`Train::bogieSpacingFor`).
- **Weichen** lassen sich in der Welt per Klick umstellen (`toggleSwitch`).

### Stand von `train.cpp`
Die hochgeladene `train.cpp` (05.12.) enthält die Fahrt über Gleiswechsel/Weichen (`walk` mit `RailWorld::nextTrack`), Hangabtrieb über drei Punkte (Spitze, Mitte, Ende), Prellbock vorne und hinten und die Modell-Physik-Teile. Die frühere Abweichung ist damit gegenstandslos.

### Das fehlt noch
1. ~~Fahrt über Gleiswechsel und Weichen~~ erledigt (die hochgeladene `train.cpp` hat `walk()` mit `nextTrack`; im Test über zwei Gleise gefahren). Offen: Gleisenden an Weichen müssen exakt übereinander liegen (Toleranz 0,5 m).
2. ~~Fahrschalter mit Stufen und Wendeschalter~~ erledigt (8 Fahrstufen, Wendeschalter, Bremsstufen).
3. Signale und Streckengeschwindigkeit; nur die feste Höchstgeschwindigkeit aus `TrainConfig`.
4. ~~Kurvenwiderstand~~ erledigt (siehe „Fahrpult und Kurvenphysik“). Die Kurvengeschwindigkeit wird nur **angezeigt**, nicht erzwungen (kein Entgleisen, keine Zwangsbremsung).
5. Gleisenden an Weichen sollten **exakt** übereinander liegen: die Verbindungstoleranz ist 0,5 m, und der Zug springt dort um diesen Versatz. (`addBranch` setzt den Abzweig exakt auf den Endpunkt, von Hand gezogene Enden nicht.)
6. Gamepad / einstellbare Tastenbelegung, Pantograph / Stromversorgung.

### Nicht mit der Zugsteuerung verbunden
- **`vehicle_physics.h/.cpp`** (Jolt-Radfahrzeug, Rad-/Rahmen-/Bügel-Erkennung, Pantograph-Animation) wird in `main.cpp` **nicht benutzt**. Es ist ein separater, früherer Ansatz. Der Zug fährt ausschließlich über `rail/train.cpp`.
- **`PhysicsWorld` und `PhysicsDebugDraw`** sind jetzt in `main.cpp` eingebunden (Taste F3, siehe „Physik-Anzeige“); sie spiegeln den Zug nur, die Fahrt läuft weiter über `rail/train.cpp`.

---

## 🗺️ Was für einen vollwertigen Map-Generator noch fehlt

**Gelände** (Stand laut `terrain.h/.cpp`)
- Nur **eine** Textur für das ganze Gelände, keine Materialien nach Neigung oder Höhe (Gras, Fels, Schotter).
- **Höhenkarten-Import gibt es jetzt** (`.asc`, `.pgm`, `.r16/.raw`, siehe unten); GeoTIFF/PNG nur nach Umwandlung (GDAL/QGIS). Keine Geländegenerierung mit Seed (Rauschen, Erosion).
- Keine Löcher für Tunnel, kein Wasser (Flüsse, Seen).
- Einschnitt/Damm unter dem Gleis müssen von Hand eingeebnet werden.

**Gleise**
- **Kurvenwerkzeug:** „Bogen anhängen“ und der neue **Kurvenplaner** (Ecken abrunden, auch beim Setzen) gibt es. Es fehlt noch: Radius je Ecke einzeln einstellen, Vorschau des Bogens vor dem Setzen, Entwurfspunkte direkt im Bild verschieben (dafür „Wieder eckig“ nutzen). Von Hand gezogene Spline-Punkte (ohne Entwurf) können weiter zu enge Bögen ergeben, der Editor warnt nur (rote Stellen).
- **Pfad zeichnen und glätten**, danach automatisch Gleis legen; Routenplanung von A nach B mit Grenzen für Steigung und Radius.
- Weichenmodelle gibt es jetzt (rechts/links, R = 190 m, 30 m), aber nur diese eine Bauform: keine Kreuzungsweichen, Doppelweichen, andere Radien oder Winkel im Modell; Kreuzungen, parallele Gleise, exaktes Einrasten der Gleisenden fehlen.
- Brücken, Tunnel, Durchlässe.
- Fahrleitungsmasten und Signale automatisch entlang der Strecke.

**Szenerie:** Bäume/Büsche verteilen (Dichte, Abstand zum Gleis), Gebäude, Dörfer, Straßen, Zäune, Bahnübergänge, schnelles Zeichnen sehr vieler Instanzen.

**Generator selbst:** Dialog „Map erzeugen" (Größe, Geländetyp, Seed, Gleisplan), deterministisch, als ein Schritt rückgängig machbar, Teile neu erzeugen, Generierung im Hintergrund.

**Editor-Werkzeuge:** Prefabs/Gruppen, Ebenen, Messwerkzeug (Entfernung, Steigung), Übersichtskarte, Fehlerliste (Gleis durch Gebäude, zu enger Radius, zu steil).

**Zugseite an der Map:** Signale, Streckengeschwindigkeit, Bahnhöfe und Haltepunkte.

---

## ⚠️ Bewusst vereinfacht / nur Anzeige

| Punkt | Bemerkung |
|---|---|
| `PhysicsWorld` | Spiegelt nur Gleise (Spline-Collider) und Wagen. Es gibt **keine** echten Kollisionen oder Reaktionen, der Zug wird nicht von Jolt bewegt. Die Modell-Collider sind kinematisch und folgen der Schienenphysik. Nur aktiv, wenn F3 an ist. |
| Wagen-Collider | Aus den benannten Modellteilen, sonst Standardmaße (Kasten 2,9 × 3,2 m Querschnitt, Kugel 0,45 m). |
| Räder | Collider ja, aber **keine Drehung/Animation** (mit `mergeStatic = true` ohnehin nicht einzeln bewegbar). |
| Gleis-Collider | Spline-Netze (je `segmentLength` ≈ 32 m ein Body), maximal 6000 Bodies, nur im Radius um die Kamera, Neuaufbau nach ca. 75 m Fahrt (möglicher Hänger bei F3 an). Wagen-Collider: maximal 4000 Bodies. |
| Spline-Dichte | Die Polylinie hat etwa alle 2 m einen Punkt. Der Spline-Collider tastet den Spline selbst alle 2 m ab (`Track::sample`), nicht die Polylinie. Die Fahrtrichtung wird in `sample()` weich interpoliert, deshalb bleiben Kurven rund. |
| Gleisende nach `appendCurve` | Die Richtung am allerletzten Punkt eines Gleises weicht um etwa 1° von der idealen ab (einseitige Tangente). Die Position stimmt. |
| Verbogene Schienen | Ohne Stirnflächen (Stücke werden aneinandergereiht): am Gleisende sieht man in das hohle Profil. Kein Schotterbett (nur zwei Modelle). Beim Ziehen eines Punkts wird nur jedes dritte Bild neu gebaut, **und nur das geänderte Gleis** (jedes Gleis hat eine `version`, `RailScene` cached die Schienen-Meshes je Gleis; getestet mit Attrappen-Renderer: 5 statt 15 Mesh-Uploads). Weiter alles neu bei Kamerasprung > 25 % des Radius oder wenn Gleise hinzukommen/wegfallen. |
| Physik-Schrittweite | Jolt läuft mit `dt` der Kamera-Frames (max. 1/30 s), unabhängig von der festen Zugphysik. Da nichts simuliert wird, ist das unkritisch. |
| Modell-Ursprung | Annahme: Mitte zwischen den Drehgestellen. Sitzen die `BOGIE_`-Teile asymmetrisch, wird der Versatz **nicht** ausgeglichen. |
| Map-Objekte | Laden Modelle über denselben Lader, bekommen aber noch **keine** Collider aus den Namens-Kürzeln. |

---

## Vorschlag für die nächsten Schritte

0. **Alles bauen und starten.** Das ist der wichtigste Schritt: fast alles seit dem letzten gebauten Stand (Gleisbögen, Weichen, verbogene Schienen, Gizmo, MSAA, Horizont, Spline-Collider, Physik-Tab, Zug-Bibliothek, `conf.json`, LOD pro Map, Führerstand-Kamera) ist nur geprüft, nicht gelaufen. Fehlermeldungen des ersten Baus bitte schicken. Typische Stolpersteine: `#include`-Pfade (`engine_config.h` neben `main.cpp`, `train_library.h` in `rail/`), `ImGui::BeginListBox` bei älterem ImGui, Jolt ohne Debug-Renderer.
1. **Test-Zug und Physik prüfen:** `train/` neben die .exe, im Zug-Tab „Neu einlesen“ → „Test-Triebwagen“ → „In Map laden“ → auf ein Gleis setzen. F3: Gleis-Spline und Wagen-Collider sichtbar? Konsole: `Modell-Physik (…): 1 COL, 0 HULL, 2 BOGIE, 8 WHEEL, 1 PANTO, Drehgestellabstand 13 m`? Sitzen die Räder auf den Schienen? Steht der Zug richtig herum (Frontscheibe vorn)?
2. **Spline und Weichen testen:** Gleis mit `appendStraight`/`appendCurve` (R = 300 m, 45°), Weiche mit `addBranch` (R = 190 m, `transition = 0`), Taste T. Konsole auf „Modell konnte nicht geladen werden“ achten.
3. **`train.cpp` klären** (siehe Abweichung oben, die Datei lag zuletzt nicht vor) und **Fahrt über Weichen/Gleiswechsel** einbauen, Wagenposen über Gleiswechsel hinweg verketten. Das blockiert alles Weitere. Dort auch Kurvenwiderstand und, wenn gewünscht, die Zugphysik überarbeiten.
4. **Fahrschalter mit Stufen und Wendeschalter** statt Pfeiltasten, Fahrpult/HUD (Tacho, Bremse, Zugkraft); danach **Signale und Streckengeschwindigkeit** (kleine Datenstruktur an der Strecke: Gleis, Position, Zustand; Editor, Zug und Anzeige nutzen sie gemeinsam), Bahnhöfe/Haltepunkte.
5. **Animation per Code** (Räder: Drehung aus der Geschwindigkeit; Stromabnehmer: Fortschritt 0–1; Drehgestelle folgen dem Gleis), gesteuert über die Kürzel `WHEEL_`/`BOGIE_`/`PANTO_`. Bewegte Teile dürfen nicht mit `mergeStatic` verschmolzen werden. GLB-Animations-Clips erst später, falls Türen oder Führerstand-Hebel gebraucht werden.
6. **Gleis-Handwerk:** Kurvenwerkzeug im Gleis-Tab, exaktes Einrasten der Gleisenden, Gelände unter dem Gleis anpassen (Letzteres gibt es schon, siehe oben).
7. Kürzel auch für **Karten-Objekte** nutzen (statische Collider für Gebäude, Signale).
8. **Spielregeln:** Auftrag/Fahrplan, Wertung, Reaktion auf Fehler (Zwangsbremse), Spielstand, Menü.
9. Gelände-Generator und Verteilen von Vegetation, am Ende der „Map erzeugen“-Dialog.

**Ziel „erste spielbare Map“:** 3–5 km Strecke, zwei Bahnhöfe, eine Weiche, zwei bis drei Signale, eine Geschwindigkeitsbeschränkung, Fahrpult mit Tacho, ein Auftrag („von A nach B, in B halten“). Dafür: Punkte 0–4, dann Fahrpult und Auftrag aus 8. **Außerdem fehlen** (siehe oben und Liste der letzten Besprechung): Ton (in den bekannten Dateien kein Audiosystem), andere Züge/Gegenverkehr, Fahrleitung/Strom, Bahnübergänge, Brücken, Tunnel, Gelände-Materialien und Wasser, Szenerie-Verteilung, Fehlerliste im Editor.