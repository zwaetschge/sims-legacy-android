# Die Sims Legacy Collection — Android ARM64 Port

[English](README.md)

Clean-Room x86-32 → ARM64 native Rekompilierung & Lazy-JIT-Port von **The Sims: Legacy Collection** (PC Steam, AppID `3314060`) für Android ARM64 (`ch.plum.simsrecomp`).

- **Kein Wine, kein Box64, kein x86-Emulator**: `Sims.exe`, `ijl10.dll` und `gimex.dll` laufen über einen Clean-Room Cranelift x86-32 → ARM64 Compiler mit persistentem On-Device-Codecache, eigener Win32-Laufzeitumgebung, direkter x86-32 ↔ ARM64 Vulkan-1.1-Brücke (`gfx/vk32/vk32_bridge.c`) und DirectSound-8 → AAudio Software-Mixer.
- **100 % Clean-Room & BYOC (Bring Your Own Copy)**: Dieses Repository und alle vorab gebauten APKs enthalten **keinerlei** urheberrechtlich geschützte Spieldateien, Assets oder geliftete Spielsymbole. Du benötigst deine eigene legal erworbene PC-Kopie von *The Sims Legacy Collection*.

| Live-Modus — Villa Spinnweb (60 FPS auf Galaxy Tab S8 Ultra, Adreno 730) | Nachbarschaft 1 + alle 7 Erweiterungen |
|---|---|
| ![Live-Modus mit 60 FPS auf Galaxy Tab S8 Ultra](docs/images/dev-ingame.png) | ![Nachbarschaft 1 auf Galaxy Tab S8 Ultra](docs/images/dev-neighborhood.png) |

| Zweisprachiger Launcher (DE / EN) | Ladebildschirm (Natives Vulkan) |
|---|---|
| ![Zweisprachiger Launcher auf Android 16](docs/images/dev-launcher.png) | ![Ladebildschirm auf Galaxy Tab S8 Ultra](docs/images/dev-loading.png) |

## Funktionen

- **Dual-Mode-Unterstützung**:
  1. **Vorgebaute Clean-Room Lazy-JIT APK** — direkt auf Android installieren und deine PC-Kopie direkt auf dem Gerät importieren (kein PC-Build nötig).
  2. **Self-Build AOT Pfad (`./build.sh --aot`)** — reproduzierbares Docker-Build-Skript, um aus deiner eigenen PC-Kopie eine native ARM64 AOT + Lazy-JIT-Fallback APK zu bauen.
- **Komfortabler On-Device-Import (EN / DE lokalisiert)**:
  - Android SAF **Ordner-Auswahl**, **ZIP / ZIP64 Archiv-Import** oder direktes **USB / SD-Karten-Kopieren** (`Android/data/ch.plum.simsrecomp/files/game/`).
  - Fail-Fast-Prüfung vor dem Kopieren mehrerer GB (`Sims.exe`, `gimex.dll`, `ijl10.dll`, `GameData/`, `UIGraphics/`).
- **Direktes natives Vulkan + Eigene Treiber**:
  - Kein D3D-Übersetzungsoverhead (das Spiel spricht direkt natives Vulkan 1.1 über unsere UMA-sichere x86-32 ↔ ARM64 Brücke).
  - **Auto / Integrierter Mesa Turnip (Adreno 6xx) / System-Vulkan / Eigener Treiber-Import (`.zip` Adrenotools oder `.so` via SAF)** mit automatischem Fallback auf System-Vulkan.
- **Mobile-First Touch-, Maus- & S-Pen-Steuerung**:
  - **3 sofort umschaltbare Touch-Modi** (werden gespeichert):
    - **Touch** (Standard): 1-Finger-Tipp = sauberer Klick ohne Fehlklicks, 1-Finger-Ziehen = geschmeidiges Kamera-Schwenken (automatisches Links-Ziehen im unteren linken UI-Menü), langes Drücken = haptischer Rechtsklick / Ziehen.
    - **Bauen (Drag)**: direktes 1:1 Links-Ziehen für Wände, Böden, Pools und Möbel drehen.
    - **Maus (Trackpad)**: scharfer Mauszeiger auf dem Bildschirm mit `1,35×` Trackpad-Bewegung, Hover-Tooltips, Tippen = Klick, Doppeltipp & Halten = Ziehen, langes Drücken = Rechtsklick.
  - **Universelle 2-Finger-Gesten** in allen Modi: 2-Finger-Ziehen = Kamera schwenken, 2-Finger-Pinch = Zoom, 2-Finger-Tipp = Rechtsklick.
  - **2-zeilige ausblendbare Sims-Schnellleiste**: Kamera drehen (`↶`/`↷`), Stockwerk hoch/runter (`▲`/`▼`), Wände (`Pos1`), Rechtsklick, `Pause` / `1x` / `2x` / `3x`, Nächster Sim (`Leertaste`), Bildschirmtastatur (volle Gboard / Samsung Keyboard IME-Unterstützung) und Beenden.
  - **Hardware-Maus & S-Pen / Stylus**: automatische 1:1 Hover-, Mausrad- und Tastenunterstützung (blendet die Touch-Leiste automatisch aus).
  - Auflösungs-Auswahl (`720p / 900p / 1080p / Nativ`), FPS-Limit (`60 / 30 / Unbegrenzt`), zugängliche Spielstände unter `Android/media/ch.plum.simsrecomp/` + ZIP-Export/Import.
  - **1-Tap Log kopieren** + **Log für GitHub exportieren** via Android SAF (`ACTION_CREATE_DOCUMENT`) inkl. Diagnose-Header.
  - ARMv8.0-A Basis-kompatibel (`-march=armv8-a -moutline-atomics`) und Android 15/16 16-KiB-aligned.

## Schnellstart (Vorgebaute Clean-Room Lazy-JIT APK)

1. Lade die aktuelle `SimsLegacy-Android-*-lazy.apk` aus den **GitHub Releases** herunter und installiere sie auf deinem Android-ARM64-Gerät (Android 10+ / Vulkan 1.1+).
2. Kopiere deinen eigenen **The Sims Legacy Collection** PC-Ordner (oder ein `.zip` davon) auf das Gerät oder die SD-Karte.
3. Öffne **Die Sims Legacy**, tippe auf **Ordner importieren** oder **ZIP / ZIP64 importieren** (oder lege den Ordner unter `Android/data/ch.plum.simsrecomp/files/game/` ab und tippe auf **Speicher / SD neu scannen**).
4. Tippe auf **Spielen**! (Der erste Start erstellt den JIT-Cache und initialisiert die Nachbarschaften — alle weiteren Starts sind deutlich schneller.)

## Eigenbau / Self-Build (Linux / macOS / Windows WSL2)

```bash
git clone https://github.com/zwaetschge/sims-legacy-android.git
cd sims-legacy-android

# Option 1: 100 % Clean-Room Lazy-JIT APK bauen (keine Spieldateien nötig)
./build.sh --lazy

# Option 2: Self-Build AOT APK aus deiner eigenen PC-Kopie (mit Lazy-JIT Fallback)
./build.sh --aot "/pfad/zu/The Sims Legacy Collection"

# Option 3: Linux x86-64 Debug-Host bauen (Xvfb + Lavapipe)
./build.sh --host
```

Vor jedem Commit sicherstellen, dass der Baum 100 % sauber ist:

```bash
python3 tools/audit_clean_tree.py
```

## Status & Verifizierung

Siehe [port/RECOMP_STATUS.md](port/RECOMP_STATUS.md) für die getrennte Übersicht zwischen Host-Verifizierung und Android-Hardware-Verifizierung.

## Rechtliches

Dieses Projekt ist eine unabhängige Clean-Room-Kompatibilitätslaufzeit und Rekompilierungs-Toolchain. *The Sims* und *The Sims Legacy Collection* sind Marken von Electronic Arts Inc. Es werden keine Spieldateien, Binaries oder Assets verteilt.
