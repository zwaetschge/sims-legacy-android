# Die Sims: Legacy Collection — Android ARM64 (Clean-Room Lazy JIT & Self-Build AOT)

**[English (README.md)](README.md)**

Ein Clean-Room x86-32 → ARM64 nativer Rekompilierungs- & Lazy-JIT-Port von **The Sims: Legacy Collection** (PC Steam, AppID `3314060`) für Android (`ch.plum.simsrecomp`) — sowohl als vorgebaute, 100 % Clean-Room **Lazy-JIT APK** als auch als reproduzierbarer **Self-Build ARM64 AOT Pfad** (mit automatischem Lazy-JIT-Fallback).

- **Kein Wine, kein Box64, kein x86-Emulator**: `Sims.exe`, `ijl10.dll` und `gimex.dll` laufen über einen Clean-Room Rust `iced-x86` + Cranelift ARM64 JIT (`acjit-v6`) mit persistentem On-Device-Codecache, eigener Win32-Laufzeitumgebung, direkter x86-32 ↔ ARM64 Vulkan-1.1-Brücke (`gfx/vk32/vk32_bridge.c`) und DirectSound-8 → AAudio Software-Mixer.
- **Kein Grafik-Übersetzungsoverhead**: Im Gegensatz zu Direct3D-Ports spricht *Die Sims: Legacy Collection* direkt natives Vulkan 1.1 über unsere UMA-sichere x86-32 ↔ ARM64 Brücke.

> [!IMPORTANT]
> **Rechtliches / Bring Your Own Copy (BYOC)**
> Dieses Repository und alle vorgebauten Lazy-JIT APKs enthalten **keinerlei urheberrechtlich geschützte Spieldateien, EA-Assets oder rekompilierten Spielcode**. Du benötigst deine eigene legal erworbene PC-Kopie von **The Sims: Legacy Collection** (Steam). *The Sims* und *The Sims: Legacy Collection* sind Marken von Electronic Arts Inc.; dieses Projekt steht in keiner Verbindung zu EA oder Valve.

## Android ARM64 Hardware-Screenshots (Galaxy Tab S8 Ultra · Adreno 730 · Android 16)

| Live-Modus — Villa Spinnweb (Konstante 60,0 FPS · Neue 2-zeilige Touch-Leiste) | Nachbarschaft 1 + alle 7 Erweiterungspacks |
|---|---|
| ![Live-Modus mit 60 FPS auf Galaxy Tab S8 Ultra](docs/images/dev-ingame.png) | ![Nachbarschaft 1 auf Galaxy Tab S8 Ultra](docs/images/dev-neighborhood.png) |

| Zweisprachiger Android-Launcher (DE / EN) | Ladebildschirm (Direktes natives Vulkan 1.1) |
|---|---|
| ![Zweisprachiger Launcher auf Android 16](docs/images/dev-launcher.png) | ![Ladebildschirm auf Galaxy Tab S8 Ultra](docs/images/dev-loading.png) |

> **Hardware-Verifizierung (`v0.1.1-lazy`):** Verifiziert auf **Samsung Galaxy Tab S8 Ultra (Snapdragon 8 Gen 1 · Adreno 730 · Android 16 · System-Vulkan)** direkt von microSD-Karte (`3,5 GB`): EA-Intro, Ladebildschirm, voll besiedelte Nachbarschaft 1 + alle 7 Erweiterungen (Altstadt, Stadt, Urlaub, Studio-Park, Stadt der Magie), **konstante `60,0 fps`** im Live-Modus in Villa Spinnweb (`1152×720`, `Present #11600+`), `48000 Hz` AAudio Stereo-Float, komplette 3-Modi-Touch-Steuerung & 2-zeilige Schnellleiste sowie sauberer `:game`-Prozessneustart ohne „Beenden erzwingen“.

## Schnellstart (Kein PC nötig): Vorgebaute Clean-Room Lazy-JIT APK

1. Lade **`SimsLegacy-Android-0.1.1-lazy.apk`** (~6 MB) aus den **[GitHub Releases](https://github.com/zwaetschge/sims-legacy-android/releases/latest)** herunter und installiere sie auf deinem ARM64-Android-Gerät (Android 10+ / Vulkan 1.1+).
2. Kopiere deinen eigenen **The Sims: Legacy Collection** PC-Ordner (oder ein `.zip` davon, ~3,5 GB) auf das Gerät oder die microSD-Karte.
3. Öffne **Die Sims Legacy**, tippe auf **Ordner importieren** oder **ZIP / ZIP64 importieren** — oder lege den Ordner unter `Android/data/ch.plum.simsrecomp/files/game/` (intern oder SD-Karte) ab und tippe auf **Speicher / SD neu scannen**.
4. Tippe auf **Spielen**! Beim 1. Start kompiliert der JIT die benötigten x86-32-Funktionen direkt auf dem Gerät in den persistenten Cache; ab dem 2. Start startet das Spiel deutlich schneller direkt aus dem Cache.

| | **Lazy-JIT Edition (`--lazy`)** | **Self-Build AOT Edition (`--aot`)** |
| :--- | :--- | :--- |
| **APK-Größe** | **~6 MB** (100 % Clean-Room, `0` geliftete Symbole) | Lokaler Eigenbau (**nicht** weitergeben) |
| **PC-Build nötig?** | **Nein** (fertig in den [GitHub Releases](https://github.com/zwaetschge/sims-legacy-android/releases/latest) oder `./build.sh --lazy`) | Ja (Docker-Build mit deiner PC-Kopie) |
| **Ausführung** | On-Device **Cranelift ARM64 JIT** + persistenter Disk-Cache (`acjit-v6`) | Eigene ARM64 AOT-Objekte + automatischer Lazy-JIT-Fallback |
| **Vulkan / Audio / Steuerung** | Identisch (Direktes Vulkan 1.1, DirectSound 8 → AAudio, 3-Modi-Touch / Maus / S-Pen) | Identisch |

## Funktionen

- **Mobile-First Touch-, Maus- & S-Pen-Steuerung**:
  - **3 sofort umschaltbare Touch-Modi** (werden gespeichert):
    - **Touch** *(Standard)*: 1-Finger-Tipp = sauberer Klick ohne Fehlklicks; 1-Finger-Ziehen = geschmeidiges Kamera-Schwenken (im unteren linken Sims-UI-Menü automatisch Links-Ziehen); langes Drücken = haptischer Rechtsklick / Ziehen.
    - **Bauen (Drag)**: sofortiges 1:1 Links-Ziehen für Wände, Böden, Pools und Möbel drehen.
    - **Maus (Trackpad)**: scharfer Mauszeiger auf dem Bildschirm (`1,35×` Trackpad-Bewegung), Hover-Tooltips, Tippen = Klick, Doppeltipp & Halten = Ziehen, langes Drücken = Rechtsklick.
  - **Universelle 2-Finger-Gesten** in allen Modi: 2-Finger-Ziehen = Kamera schwenken, 2-Finger-Pinch = Zoom, 2-Finger-Tipp = Rechtsklick.
  - **2-zeilige ausblendbare Sims-Schnellleiste (DE / EN)**: Kamera drehen (`↶`/`↷`), Stockwerk hoch/runter (`▲`/`▼`), Wände (`Pos1`), Rechtsklick, `Pause` / `1x` / `2x` / `3x`, Nächster Sim (`Leertaste`), Bildschirmtastatur (volle Gboard / Samsung Keyboard IME-Unterstützung) und Beenden.
  - **Hardware-Maus & S-Pen / Stylus**: automatische 1:1 Hover-, Mausrad- und Tastenunterstützung (blendet die Touch-Leiste automatisch aus).
- **On-Device-Import & zugängliche Spielstände (DE / EN lokalisiert)**:
  - Android SAF **Ordner-Auswahl**, **ZIP / ZIP64 Archiv-Import** oder automatische **USB / microSD-Karten-Erkennung** (`getExternalFilesDirs`).
  - Fail-Fast-Prüfung (`Sims.exe`, `gimex.dll`, `ijl10.dll`, `GameData/`, `UIGraphics/`) vor dem Kopieren mehrerer GB.
  - Zugängliche Spielstände unter `Android/media/ch.plum.simsrecomp/` + 1-Tap ZIP-Export/Import.
- **Direktes natives Vulkan + Eigene Treiber**:
  - **Auto / Integrierter Mesa Turnip (Adreno 6xx) / System-Vulkan / Eigener Treiber-Import (`.zip` Adrenotools oder `.so` via SAF)** über `libadrenotools` mit automatischem System-Fallback.
  - Auflösungs-Auswahl (`720p / 900p / 1080p / Nativ`), FPS-Limit (`60 / 30 / Unbegrenzt`), Cache leeren, **1-Tap Log kopieren** und **Log für GitHub exportieren** via Android SAF (`ACTION_CREATE_DOCUMENT`) inkl. Diagnose-Header.
  - ARMv8.0-A Basis-kompatibel (`-march=armv8-a -moutline-atomics`) und Android 15/16 16-KiB-aligned (`zipalign -P 16`).

## Benötigte PC-Dateien

Du benötigst deinen legal erworbenen Installationsordner von **The Sims: Legacy Collection** (Steam, AppID `3314060`) mit mindestens:
- `Sims.exe`, `gimex.dll`, `ijl10.dll`
- `GameData/`, `UIGraphics/`, `SoundData/`, `UserData*/` sowie den Erweiterungsordnern (`ExpansionPack*/`, `Deluxe/`)

## Eigenbau / Self-Build (Docker — Linux, macOS & Windows WSL2)

```bash
git clone https://github.com/zwaetschge/sims-legacy-android.git
cd sims-legacy-android

# Option 1: 100 % Clean-Room Lazy-JIT APK bauen (keine Spieldateien nötig)
./build.sh --lazy

# Option 2: Self-Build AOT APK aus deiner eigenen PC-Kopie (mit Lazy-JIT-Fallback)
./build.sh --aot "/pfad/zu/The Sims Legacy Collection"

# Option 3: Linux x86-64 Debug-Host bauen (Xvfb + Lavapipe)
./build.sh --host
```

Vor jedem Commit sicherstellen, dass der Baum 100 % sauber ist:

```bash
python3 tools/audit_clean_tree.py
```

## Status, Changelog & Lizenz

- **Verifizierungs-Übersicht** (Host vs. Android-Hardware): [port/RECOMP_STATUS.md](port/RECOMP_STATUS.md)
- **Änderungsprotokoll**: [CHANGELOG.md](CHANGELOG.md)
- **Lizenz & Drittanbieter-Hinweise**: Eigener Runtime-, JIT-Glue-, Vulkan-Brücken-, Launcher- und Build-Code steht unter der [MIT-Lizenz](LICENSE). Siehe [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) für Open-Source-Lizenzen (`Cranelift`, `iced-x86`, `libadrenotools`, `Mesa Turnip`) und Markenrechtshinweise.
