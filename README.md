# HTool — ETS2 Modding Toolkit

**HTool** è un toolkit open source per chi crea mod per **Euro Truck Simulator 2**:
un visualizzatore 3D in **C + SDL3** per i modelli esportati dai tool di modding,
un visualizzatore di mappa europea 2D, uno scanner di archivi mod e un
assistente AI in **Python** (Unsloth + modelli Qwen quantizzati) che aiuta nello
sviluppo delle mod.

> ⚠️ **Onestà tecnica:** i formati proprietari di ETS2 (modelli PMD/PMG,
> settori mappa `.base`/`.aux`, archivi `.scs` con directory hash) **non sono
> renderizzabili completamente da zero** in questo scaffold, e HTool non finge
> il contrario. Quello che trovi qui è una base reale e funzionante su cui
> costruire: modelli OBJ esportati (Blender + SCS Blender Tools esportano in
> OBJ), archivi `.scs`/`.zip` in formato ZIP standard, mappa schematica con
> città e rotte reali. La roadmap sotto spiega la strada verso PMD/PMG e
> mappa di gioco.

![Screenshot](docs/screenshot-placeholder.png)
<!-- Placeholder testuale: sostituire con uno screenshot reale del viewer 3D,
     della mappa Berlino–Milano e del pannello mod. -->

## ✨ Funzionalità reali (v0.1)

### 🚛 Visualizzatore 3D veicoli — `src/main.c`
- Loader **OBJ** completo per i modelli esportati (`v`/`vn`/`f`, triangolazione
  a ventaglio, indici `v/vt/vn`)
- Rendering software su `SDL_Renderer`: shading piatto con luce direzionale,
  wireframe, algoritmo del pittore, griglia di riferimento
- Camera orbitale con mouse (trascina per ruotare, rotella per zoom)
- Veicolo demo procedurale (cabina + rimorchio) se nessun modello è caricato
- **Drag & drop**: trascina un `.obj` nella finestra per visualizzarlo,
  un `.scs`/`.zip` per ispezionarne il contenuto

### 🗺️ Visualizzatore mappa
- 16 città europee reali (Berlino, Milano, Monaco, Vienna, Praga, Parigi,
  Amsterdam, Varsavia, Roma, Madrid, Amburgo, Zurigo, Budapest, Bruxelles,
  Copenaghen, Lione) proiettate da coordinate geografiche vere
- Rotte principali disegnate tra le città, zoom (rotella) e pan (trascina)
- Click sinistro = partenza, click destro = destinazione: distanza in linea
  d'aria (haversine) e tempo di guida stimato

### 📦 Scanner mod
- Elenca il contenuto di archivi `.scs`/`.zip` in formato ZIP (header locali)
- Scansiona la cartella `mod/` alla ricerca di archivi
- Nota: gli archivi `.scs` "hash" dei DLC ufficiali non sono ZIP e vengono
  segnalati come non leggibili, senza crash

### 🤖 Assistente AI — `python/htool_ai.py`
- `doctor`: rileva RAM, CPU, GPU (via `nvidia-smi`) e spazio SSD, consiglia la
  quantizzazione giusta (4bit / 8bit / fp16) per la tua macchina
- `chat`: sessione assistente specializzata in modding ETS2 (`.sii`, `.def`,
  struttura mod, errori comuni)
- `explain-file`: spiega un file `.sii`/`.def` riga per riga
- `gen-def`: genera una bozza di file `.sii` da una descrizione in italiano
- Backend **Unsloth** opzionale (import protetto): se manca, messaggi chiari e
  fallback documentato a llama.cpp / transformers
- Modello configurabile (`--model` o env `HTOOL_MODEL`), default
  `Qwen/Qwen3-8B`. Modelli custom (es. varianti "Flash" quantizzate) vanno
  indicati esplicitamente dall'utente se disponibili sul proprio sistema
- **Nessun download automatico** di modelli senza conferma esplicita

## 🔨 Build

### Linux
```bash
sudo apt install build-essential cmake libsdl3-dev   # o SDL3 da sorgente
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
./build/htool [modello.obj | archivio.scs]
```
Se SDL3 non è installata, CMake la scarica e compila da sorgente
(FetchContent, tag `release-3.2.16`).

### Windows
Con MSYS2/MinGW o vcpkg:
```powershell
cmake -B build -DCMAKE_TOOLCHAIN_FILE=C:/vcpkg/scripts/buildsystems/vcpkg.cmake
cmake --build build --config Release
.\build\Release\htool.exe
```

### Web (WebAssembly)
```bash
emcmake cmake -B build-web -DCMAKE_BUILD_TYPE=Release
cmake --build build-web
# servi build-web/ con un server statico e apri htool.html
```

Le build automatiche per Linux, Windows e Web sono in
`.github/workflows/build.yml`.

## 🎮 Uso rapido

| Tasto / azione | Effetto |
|---|---|
| `1` / `2` / `3` | Modalità: Viewer 3D / Mappa / Mod |
| Trascina (viewer) | Ruota camera orbitale |
| Rotella | Zoom (viewer e mappa) |
| Trascina file | Carica `.obj` o ispeziona `.scs`/`.zip` |
| Click sinistro/destro (mappa) | Partenza / destinazione |
| `R` | Reset camera o mappa |
| `F` / `TAB` / frecce | Wireframe / cambia modalità / ruota-sposta |
| `H` | Aiuto overlay |
| `ESC` | Esci |

## 🧠 Modulo AI

```bash
cd python
pip install -r requirements.txt        # solo psutil è leggero
python htool_ai.py doctor              # diagnostica hardware + consigli
python htool_ai.py chat                # assistente modding (serve backend)
python htool_ai.py explain-file ../mod/mia_mod/def/vehicle/truck.sii
python htool_ai.py gen-def "accessorio spoiler per Scania S, colore carbonio"
```

Unsloth, PyTorch e transformers sono **opzionali e pesanti** (vedi
`requirements.txt`): installali solo se hai GPU/RAM adeguate — `doctor` te lo
dice prima. Su CPU-only è consigliato llama.cpp con un modello GGUF quantizzato.

## 🛣️ Roadmap onesta

- [x] Viewer OBJ con camera orbitale e shading
- [x] Mappa schematica città/rotte con distanze reali
- [x] Scanner archivi ZIP-based `.scs`
- [x] Assistente AI con diagnostica hardware e scelta quantizzazione
- [ ] Parser `.sii` strutturato (albero unità/attributi) con validazione
- [ ] Lettura archivi `.scs` hash (directory CityHash) in sola lettura
- [ ] Parser PMD (descrittore) + PMG (geometria) per modelli nativi ETS2
- [ ] Texture DDS/TOBJ e materiali `.mat`
- [ ] Settori mappa `.base`/`.aux`: nodi, prefab, strade della mappa reale
- [ ] Editor visuale `.def` con anteprima

Ogni voce richiede reverse engineering dei formati SCS: è lavoro lungo e
verrà fatto per gradi, senza promettere date.

## 📄 Licenza

MIT — vedi [LICENSE](LICENSE).

## ⚖️ Disclaimer

HTool è un progetto indipendente della community, **non affiliato, approvato
o sponsorizzato da SCS Software**. Euro Truck Simulator 2 è un marchio di
SCS Software. Usa HTool solo con contenuti che hai il diritto di modificare.
