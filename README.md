# HTool — ETS2 Modding Toolkit 3D

**HTool** è un toolkit open source per chi crea mod per **Euro Truck Simulator 2**:
un **renderer 3D vero in C/C++ + SDL3, OpenGL 3.3 core e Direct3D 12
nativo su Windows** con camion procedurale
dettagliato e officina, **map visualizer Europa 3D**, **mod manager** con
parsing `manifest.sii`, conflitti e profili, una **suite di tools ETS2**
(route planner, mercato carichi, telemetria, benchmark, save inspector,
sound inspector), **paintjob editor** con export PNG/DDS e un assistente AI
in **Python** (Unsloth + Qwen).

> **Onestà tecnica:** i backend 3D sono **OpenGL 3.3 core** (fallback
> OpenGL ES 3.0) e, su Windows, **Direct3D 12 nativo C++20**
> (`src/render/`, selezione `--renderer=auto|gl|dx12`, fallback OpenGL
> sempre dichiarato). DX12 renderizza **offscreen + readback** nella UI
> SDL come OpenGL (swapchain DXGI predisposto, non attivo: costi e
> limiti in [docs/RENDERER_DX12.md](docs/RENDERER_DX12.md)); niente
> shadow map/MSAA sul backend DX12 in questa fase.
> Dalla fase 1 HTool ha un **core parser ETS2 reale in C++20**
> (`src/core/`, API C stabile): ZIP `.scs` STORE/DEFLATE, HashFS v1 in
> sola lettura, SII/SUI testuale completo, `.mat`/TOBJ testuali, DDS
> legacy/DX10 con decode BC1/BC3, indice `def/`, settori mappa e
> diagnostica PMD/PMG/PPD. > **Archivi `.scs` veri**: magic `PK\x03\x04` = ZIP mod letto nativo;
> `SCS#` = HashFS ufficiale: v1 nativo in sola lettura, **v2 estratto
> davvero con tool esterno fornito da te** (Extractor open-source
> GPL-2.0 o `scs_packer` ufficiale SCS) in cache sandbox con overlay
> VFS — senza tool la UI lo dichiara, nessun bypass
> ([docs/SCS_WRAPPER.md](docs/SCS_WRAPPER.md)). **Plugin nativo SCS SDK
> C/C++** (Telemetry + Input, DLL/SO in `bin/win_x64/plugins`, shared
> memory verso HTool e client C#) in
> [docs/SCS_SDK_PLUGIN.md](docs/SCS_SDK_PLUGIN.md); **scripting C#
> esterno** (mai dentro il gioco) in
> [docs/SCRIPTING_CSHARP.md](docs/SCRIPTING_CSHARP.md).
> Restano **non supportati e dichiarati**:
> SII binario/cifrato (nessun bypass), geometria PMG
> (fallback procedurale), settori reali da validare sui file
> dell'utente. Tabella completa e fonti in
> [docs/FORMATS.md](docs/FORMATS.md). Camion, mappa e asset restano
> **originali e procedurali**, nessun contenuto SCS. Stime di economia,
> pedaggi, telemetria e benchmark sono **simulazioni dichiarate**.

![Browser ETS2](docs/screenshots/htool-browser.png)
![Ispettore SII](docs/screenshots/htool-inspector.png)
![Mappa settori](docs/screenshots/htool-map-sector.png)
![Camion 3D](docs/screenshots/htool-viewer.png)
![Mappa Europa 3D](docs/screenshots/htool-map.png)
![Tools](docs/screenshots/htool-tools.png)

## Funzionalità reali (v2.0, fase 2 renderer DX12 + release)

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
- Scansione cartella `mod/` (`.scs`/`.zip`), parsing **`manifest.sii`**
  via core parser (nome, autore, categoria, versione; anche DEFLATE e
  HashFS v1)
- Attiva/disattiva, **ordine di caricamento** con priorità, **rilevamento
  conflitti** (stessa categoria/nome), **profili** salva/carica
- Scanner archivio: elenco voci ZIP, statistiche tipi file, drag & drop
- Archivi HashFS v2: estrazione via tool esterno utente (Extractor/scs_packer) con cache sandbox; senza tool, stato dichiarato nel menu avanzato (F2 estrai, F5 probe tool)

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

### 6 — Browser/Ispettore ETS2 + core parser C++20 (`src/core/`)
- Apri **cartella gioco/mod estratta** o archivio **`.scs`/`.zip`**
  (drag & drop o argomento): elenco file con ricerca, anteprima
  testo/hex con offset, log parser, metadati
- Parser reali: ZIP STORE/DEFLATE (CRC, zip-slip, anti-bomb), HashFS v1
  sola lettura con percorsi recuperati dai listing e orfani dichiarati,
  SII/SUI testuale completo (`@include` anti-ciclo), `.mat`, TOBJ
  testuale (binario: euristica dichiarata), DDS BC1–BC7/DX10 con
  decode CPU BC1/BC3, PMD v4/PMG/PPD diagnostica, settori
  `.base`/`.aux` Road/Prefab/Model/City con errori precisi a offset
- **Indice def** city/country/model/prefab/road_look (anche
  `def/<base>.<mod>.sii`), libreria modelli/mappa con metadati,
  virtual FS cartella+archivio in overlay con cache LRU e thread pool
- Mappa: con settori caricati disegna nodi/strade/città reali
  (proiezione approssimata dichiarata); viewer: diagnostica PMG +
  fallback procedurale dichiarato; impostazioni renderer
  Auto/OpenGL/Direct3D 12 con backend attivo e adapter in UI

### 7 — Renderer Direct3D 12 Windows (`src/render/`, fase 2)
- Device/adapter selection con log (discreta RTX preferita su ibridi,
  fallback dichiarati fino a WARP), feature level 12_1→11_0, debug
  layer opzionale (`HTOOL_DX12_DEBUG=1`)
- Command queue, allocator per frame, descriptor heap RTV/DSV/CBV-SRV,
  root signature, PSO, HLSL embedded compilato a runtime
  (`D3DCompile`, errori loggati), vertex/index/constant buffer, depth
  buffer, fence/evento, resize
- Camion procedurale completo + mappa Europa sul backend DX12;
  integrazione offscreen+readback dichiarata, swapchain predisposto
- `--renderer=auto|gl|dx12` / `HTOOL_RENDERER`; selftest headless DX12
  su Windows con log adapter (`--selftest`)
- `--demo-fixture` genera una fixture sintetica originale per provare
  il browser senza file di gioco; test fixture byte-per-byte in
  `tests/core_tests.cpp` (ctest)

### Assistente AI — `python/htool_ai.py`
- `doctor` hardware/quantizzazione, `chat` modding ETS2, `explain-file`
  `.sii`/`.def`, `gen-def` bozze `.sii`; Unsloth opzionale, nessun download
  modelli senza conferma

## Build

### Linux
```bash
sudo apt install build-essential cmake libsdl3-dev libgl1-mesa-dev zlib1g-dev
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
./build/htool [modello.obj | archivio.scs | cartella-gioco]
./build/htool --demo-fixture
./build/htool --selftest
ctest --test-dir build --output-on-failure
```
Se SDL3 non è installata, CMake la compila da sorgente (FetchContent, tag
`release-3.2.16`). Senza header GL di sistema SDL ripiega su OpenGL ES/EGL
(dichiarato in configure) e l'app su finestra software per le viste 2D.
Senza zlib le entry DEFLATE sono rifiutate con errore dichiarato (STORE
funziona comunque).

### Windows (MSYS2/MinGW, DX12 attivo)
```powershell
# In shell MSYS2 MINGW64: pacman -S mingw-w64-x86_64-gcc mingw-w64-x86_64-cmake mingw-w64-x86_64-ninja mingw-w64-x86_64-SDL3 mingw-w64-x86_64-zlib
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DHTOOL_RENDERER_DX12=ON
cmake --build build
.\build\htool.exe --renderer=dx12
.\build\htool.exe --selftest   # include render DX12 headless + log adapter
```
Con vcpkg/MSVC funziona allo stesso modo (RAII COM proprio, niente
WRL). `HTOOL_RENDERER_DX12=OFF` compila lo stub dichiarato e usa
OpenGL.

### Pacchetti release (CPack)
```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build
cd build && cpack        # ZIP su Windows, TGZ su Linux
```
Il pacchetto Windows contiene exe, `SDL3.dll` e dipendenze runtime
non di sistema (se SDL3 è statica da FetchContent, nessuna DLL:
dichiarato), README, LICENSE, docs e licenze terze. Le release da tag
`v*` sono pubblicate da `.github/workflows/release.yml` con checksum
SHA256 e note in [docs/RELEASE_NOTES.md](docs/RELEASE_NOTES.md).

### QA screenshot
```bash
./build/htool --screenshot-dir docs/screenshots
./build/htool --screenshot-fixture docs/screenshots
```
Renderizza le 5 viste classiche, oppure browser/ispettore/mappa settori
su fixture sintetica, e salva PNG reali (llvmpipe software dichiarato).

## Controlli

| Tasto / azione | Effetto |
|---|---|
| `1`–`6` | Camion 3D / Mappa / Mod / Tools / Paintjob / Browser ETS2 |
| Trascina + rotella | Ruota camera/mappa, zoom |
| `W A S D` | Guida camion, gas/freno telemetria |
| `C` | Camera orbitale/guida/cabina |
| `E` / `L` | Motore telemetria / fari |
| Click / Shift+click mappa | Partenza / destinazione |
| `Ctrl+K` | Ricerca globale |
| `R` / `H` / `ESC` | Reset / aiuto / esci |
| Drag & drop | `.obj`, `.scs`/`.zip`, cartella gioco, file ETS2 singoli |

## Roadmap onesta

- [x] Renderer 3D OpenGL, camion procedurale, mappa 3D, tools suite
- [x] Core parser C++20 fase 1: SII, ZIP/HashFS v1, MAT/TOBJ/DDS,
  indice def, settori, diagnostica PMD/PMG/PPD, browser/ispettore
- [ ] Validazione settori/PMG su file reali dell'utente; geometria PMG
- [ ] HashFS v2 (oggi: rilevato, usa scs_packer ufficiale)
- [ ] Decode CPU BC7 e anteprima texture nel viewer
- [x] Backend Direct3D 12 nativo Windows (offscreen+readback dichiarato)
- [ ] Presentazione DX12 diretta via swapchain + UI su DX12 (niente readback)
- [ ] Shadow map e MSAA sul backend DX12; validazione su RTX 4060 reale

## Licenza e disclaimer

MIT — vedi [LICENSE](LICENSE). HTool è un progetto indipendente della
community, **non affiliato a SCS Software**. Euro Truck Simulator 2 è un
marchio di SCS Software. Usa HTool solo con contenuti che hai il diritto di
modificare.
