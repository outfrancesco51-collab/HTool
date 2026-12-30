# HTool 2.0.0 — note di release

Toolkit open source per mod di Euro Truck Simulator 2: camion 3D
procedurale con configuratore, mappa Europa 3D con route planner,
mod manager, tools ETS2, paintjob editor, browser/ispettore ETS2 con
core parser C++20 e assistente AI Python. Asset originali e
procedurali, nessun contenuto SCS. Progetto indipendente, non
affiliato a SCS Software.

## Novità 2.0.0 (fase 2: renderer DX12 + release completa)

- **Backend Direct3D 12 nativo C++20 su Windows**
  (`src/render/renderer_dx12.cpp`): adapter selection con log
  (discreta RTX preferita su portatili ibridi, fallback dichiarati),
  command queue/allocator per frame, descriptor heap RTV/DSV/CBV-SRV,
  root signature, PSO, HLSL embedded compilato a runtime con
  `D3DCompile`, vertex/index/constant buffer, depth buffer,
  fence/evento, resize, debug layer opzionale.
- **Selezione renderer** `--renderer=auto|gl|dx12` (o
  `HTOOL_RENDERER`) e impostazione nella vista Browser: DX12 attivo
  solo su Windows, fallback OpenGL sempre dichiarato in UI e log.
- Integrazione dichiarata: rendering **offscreen + readback** nella
  UI SDL esistente, come OpenGL; swapchain DXGI predisposto nel
  codice ma non usato per presentare in questa fase. Costi e limiti
  (niente shadow map DX12, niente MSAA) in
  [RENDERER_DX12.md](RENDERER_DX12.md).
- **Pacchetti release**: ZIP Windows x64 (exe + `SDL3.dll` e
  dipendenze runtime non di sistema, README, LICENSE, docs, licenze
  terze, assistente Python) e TGZ Linux x64, con checksum SHA256.
  Se SDL3 è compilata statica da sorgente, nessuna `SDL3.dll` è
  necessaria e il pacchetto lo dichiara.
- Selftest esteso: su Windows `--selftest` include il render DX12
  headless con log adapter; altrove lo skip DX12 è dichiarato.

## Dalla fase 1 (core parser, inclusa)

- Core parser ETS2 C++20 (`src/core/`, API C stabile): ZIP `.scs`
  STORE/DEFLATE, HashFS v1 in sola lettura, SII/SUI testuale completo,
  `.mat`/TOBJ testuali, DDS legacy/DX10 con decode BC1/BC3, indice
  `def/`, settori mappa, diagnostica PMD/PMG/PPD. Dettagli e limiti
  in [FORMATS.md](FORMATS.md).
- Non supportati e dichiarati: SII binario/cifrato (nessun bypass),
  geometria PMG (fallback procedurale). HashFS v2 solo via tool esterno utente.

## Espansione .SCS + SDK + C# (inclusa in 2.0.0)

- **Wrapper .SCS** (`src/scs/`, API C + C++): magic `PK\x03\x04` ZIP
  nativo, `SCS#` HashFS v1 nativo sola lettura, HashFS v2 estratto con
  tool esterno fornito dall'utente (Extractor GPL-2.0 o `scs_packer`
  ufficiale, mai ridistribuiti), cache sandbox con SHA-256, anti
  zip-slip/anti-bomb, overlay VFS, menu avanzato C++ nel Browser
  (F2 estrai, F3 script C#, F4 traduci def, F5 probe tool).
  Dettagli: [SCS_WRAPPER.md](SCS_WRAPPER.md).
- **Plugin nativo SCS SDK 1.17** (`src/sdk/`, header ufficiali con
  licenza SCS inclusa): Telemetry + Input API, canali
  placement/velocità/navigazione, config camion/rimorchio/job, shared
  memory `Local\HToolTelemetry` / `/htool-telemetry`. Installazione in
  `bin/win_x64/plugins` solo con conferma. Device Input per ora
  neutro (dichiarato). Dettagli: [SCS_SDK_PLUGIN.md](SCS_SDK_PLUGIN.md).
- **Scripting C# esterno** (`src/scripting/`, net8.0): classi
  ScsArchive/VirtualFileSystem/SiiDocument/DefTranslator/Transform3D/
  SceneGraph/TelemetryClient, host separato per script utente `.cs`,
  esempi ListScs/TranslateVehicle/RotateNode. Richiede .NET 8 runtime;
  senza, lo scripting è dichiarato assente.
  Dettagli: [SCRIPTING_CSHARP.md](SCRIPTING_CSHARP.md).
- Sul tuo PC servono: Extractor o scs_packer per HashFS v2, .NET 8 per
  il C#, ETS2/ATS per provare plugin e telemetria live.

## Avvio

Windows: estrai lo ZIP ed esegui `htool.exe`
(`--renderer=dx12` per forzare Direct3D 12, `--selftest` per la
diagnostica con log adapter). Linux: estrai il TGZ ed esegui
`bin/htool`. Serve una GPU con OpenGL 3.3 oppure, su Windows,
Direct3D 12 feature level 11_0 o superiore.

## Verifica onesta

Build e test Linux verificati in CI. Il backend DX12 è verificato
dalla CI Windows (build MSYS2/MinGW + selftest headless); la prova
su hardware reale (RTX 4060 Laptop) richiede il test dell'utente con
il log `[dx12]` di avvio.
