# HTool — ETS2 Modding Toolkit 3D

**HTool** è un toolkit open source per chi crea mod per **Euro Truck Simulator 2**:
un **renderer 3D vero in C + SDL3 + OpenGL 3.3 core** con camion procedurale
dettagliato e officina, **map visualizer Europa 3D**, **mod manager** con
parsing `manifest.sii`, conflitti e profili, una **suite di tools ETS2**
(route planner, mercato carichi, telemetria, benchmark, save inspector,
sound inspector), **paintjob editor** con export PNG/DDS e un assistente AI
in **Python** (Unsloth + Qwen).

> **Onestà tecnica:** il backend 3D è **OpenGL 3.3 core** (fallback OpenGL
> ES 3.0), non SDL_GPU: SDL_GPU richiede shader compilati per backend
> (SPIR-V/MSL/DXIL via SDL_shadercross), OpenGL dà una sorgente GLSL unica
> su Windows/Linux/macOS. I formati proprietari ETS2 (PMD/PMG, settori
> `.base`/`.aux`, archivi `.scs` hash dei DLC) **non sono supportati** e
> HTool non finge il contrario: camion, mappa e asset sono **originali e
> procedurali**, nessun contenuto SCS. Stime di economia, pedaggi,
> telemetria e benchmark sono **simulazioni dichiarate**, non dati ETS2.

![Camion 3D](docs/screenshots/htool-viewer.png)
![Mappa Europa 3D](docs/screenshots/htool-map.png)
![Tools](docs/screenshots/htool-tools.png)

## Funzionalità reali (v1.0)

### 1 — Camion 3D + configuratore (`src/gl3d.c`)
- Renderer OpenGL 3.3: shader GLSL, depth test, **shadow map 2048 PCF**,
  nebbia esponenziale, sky gradient, tonemap, illuminazione emisferica +
  sole + speculare
- Camion procedurale dettagliato: cabina con parabrezza inclinato, griglia,
  fari emissivi, specchi, gradini, serbatoi, telaio, quinta ruota, ruote
  cilindriche con **sterzo e rotazione**, 4 rimorchi (box, cisterna,
  pianale con casse, centinato con coste)
- Ambiente officina/strada: asfalto con segnaletica, capannone, container,
  coni, lampioni, alberi, montagne, nuvole
- Configuratore: 8 colori cabina, rimorchio, spoiler, bullbar, luci tetto,
  minigonne, scarico verticale, fari, ombre, nebbia, qualità, statistiche
  stimate
- Camere: **orbitale**, **guida/inseguimento** (WASD, il camion si muove e
  sterza), **cabina in prima persona**
- Modelli **OBJ** esportati (Blender + SCS Blender Tools) su turntable
  rotante, drag & drop

### 2 — Mappa Europa 3D + route planner
- 20 città reali da coordinate geografiche, continente stilizzato originale
  estruso, mare, graticola, rotte come nastri 3D sollevati, marker città
  pulsanti, **mini-camion animato** sulla rotta selezionata, etichette
  proiettate, pan/zoom/orbita (Ctrl+trascina)
- Planner: distanza haversine, strada stimata, tempo, carburante, pedaggi
  stimati, usura, ricavo e profitto con carico/consumo/prezzo gasolio
  regolabili (stime dichiarate)

### 3 — Mod manager / scanner
- Scansione cartella `mod/` (`.scs`/`.zip` ZIP), parsing **`manifest.sii`**
  (nome, autore, categoria, versione; entry deflate dichiarate non lette)
- Attiva/disattiva, **ordine di caricamento** con priorità, **rilevamento
  conflitti** (stessa categoria/nome), **profili** salva/carica
- Scanner archivio: elenco voci ZIP, statistiche tipi file, drag & drop
- Archivi `.scs` hash dei DLC segnalati come non supportati, senza crash

### 4 — Tools ETS2
- **Telemetria simulata**: velocità, RPM, marce 12 rapporti, carburante,
  danni, odometro; W/S gas/freno, E motore
- **Mercato carichi simulato**: 10 offerte deterministiche, accetta carico
  e imposta rotta in mappa
- **Benchmark RTX 4060 Laptop**: profili risoluzione/MSAA/scaling con FPS
  **stimati** (non misurati su ETS2), applica qualità a HTool
- **Save/profile inspector**: scansione struttura `profiles/` in sola
  lettura e **backup** con tetti di sicurezza (Linux; Windows dichiarato
  parziale)
- **Sound mod inspector**: conteggio wav/ogg/mp3 negli archivi
- **Progetto HTool**: export/import JSON di configuratore, rotta, qualità,
  tema
- **Ricerca globale** Ctrl+K su città, tools e mod; temi **Noir/Paper**
  bianco e nero premium

### 5 — Paintjob editor
- Canvas 512×256 per fiancata rimorchio: pennello, palette, striscia decal,
  decal testo HTOOL, pulisci
- Export **PNG** (encoder proprio) e **DDS BGRA non compresso** (converti in
  BC7 per la mod finale), applica colore al rimorchio 3D

### Assistente AI — `python/htool_ai.py`
- `doctor` hardware/quantizzazione, `chat` modding ETS2, `explain-file`
  `.sii`/`.def`, `gen-def` bozze `.sii`; Unsloth opzionale, nessun download
  modelli senza conferma

## Build

### Linux
```bash
sudo apt install build-essential cmake libsdl3-dev libgl1-mesa-dev
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
./build/htool [modello.obj | archivio.scs]
./build/htool --selftest
```
Se SDL3 non è installata, CMake la compila da sorgente (FetchContent, tag
`release-3.2.16`). Senza pacchetto GL di sistema l'app ripiega su OpenGL ES
3.0 se disponibile.

### Windows
```powershell
cmake -B build -DCMAKE_TOOLCHAIN_FILE=C:/vcpkg/scripts/buildsystems/vcpkg.cmake
cmake --build build --config Release
.\build\Release\htool.exe
```

### QA screenshot
```bash
./build/htool --screenshot-dir docs/screenshots
```
Renderizza le 5 viste e salva PNG reali (usato per gli screenshot sopra,
llvmpipe software dichiarato in QA).

## Controlli

| Tasto / azione | Effetto |
|---|---|
| `1`–`5` | Camion 3D / Mappa / Mod / Tools / Paintjob |
| Trascina + rotella | Ruota camera/mappa, zoom |
| `W A S D` | Guida camion, gas/freno telemetria |
| `C` | Camera orbitale/guida/cabina |
| `E` / `L` | Motore telemetria / fari |
| Click / Shift+click mappa | Partenza / destinazione |
| `Ctrl+K` | Ricerca globale |
| `R` / `H` / `ESC` | Reset / aiuto / esci |
| Drag & drop | `.obj` turntable, `.scs`/`.zip` scanner |

## Roadmap onesta

- [x] Renderer 3D OpenGL, camion procedurale, mappa 3D, tools suite
- [ ] Parser `.sii` strutturato con validazione
- [ ] Lettura archivi `.scs` hash in sola lettura; inflate per manifest
  deflate
- [ ] Parser PMD/PMG per modelli nativi ETS2
- [ ] Texture DDS/TOBJ e materiali `.mat` (BC7)
- [ ] Backend SDL_GPU con shader SDL_shadercross
- [ ] Settori mappa `.base`/`.aux`

## Licenza e disclaimer

MIT — vedi [LICENSE](LICENSE). HTool è un progetto indipendente della
community, **non affiliato a SCS Software**. Euro Truck Simulator 2 è un
marchio di SCS Software. Usa HTool solo con contenuti che hai il diritto di
modificare.
