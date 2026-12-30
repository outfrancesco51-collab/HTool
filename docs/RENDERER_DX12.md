# Renderer Direct3D 12 — architettura e limiti dichiarati

Backend 3D nativo Windows aggiunto in fase 2 (HTool 2.0.0):
`src/render/renderer_dx12.cpp` / `.hpp`, C++20, RAII COM proprio
(nessun WRL, compatibile MinGW/MSYS2 e MSVC), link `d3d12`, `dxgi`,
`d3dcompiler`, `dxguid`. Opzione CMake `HTOOL_RENDERER_DX12` (default
ON, effettiva solo su Windows); fuori Windows si compila
`renderer_dx12_stub.cpp` con la stessa API e stato dichiarato.

## Selezione renderer

```powershell
.\htool.exe --renderer=auto   # default: DX12 su Windows, poi OpenGL
.\htool.exe --renderer=dx12   # forza DX12 (fallback OpenGL se init fallisce)
.\htool.exe --renderer=gl     # forza OpenGL 3.3
$env:HTOOL_RENDERER = "dx12"  # equivalente via ambiente
```

La stessa scelta è nella vista **6 Browser → RENDERER 3D**, con
backend attivo e adapter mostrati in UI. Se DX12 fallisce a runtime,
HTool ripiega su OpenGL e lo dichiara in status bar: mai schermo nero
silenzioso.

## Integrazione con la UI SDL (scelta dichiarata)

Percorso attivo: **offscreen texture D3D12 + readback CPU in
`SDL_Surface`**, esattamente come il backend OpenGL. La UI SDL
(software renderer) resta l'unica a presentare sulla finestra.

- Costo: una copia GPU→CPU sincrona per frame (fence wait) più
  l'upload della surface come texture SDL. A 1600×848 sono ~5,4 MB
  copiati due volte per frame: è il prezzo dell'integrazione minima
  onesta, non il percorso finale.
- Lo **swapchain DXGI è predisposto** nel codice (create per HWND,
  backbuffer+RTV, `Present`, `ResizeBuffers`), creato solo con
  `HTOOL_DX12_SWAPCHAIN=1` e **non** usato per presentare: due present
  sullo stesso HWND (SDL + DXGI) si disturbano. Il passo successivo
  dichiarato è renderizzare la scena nei backbuffer e spostare anche
  la UI su DX12 (o su una texture condivisa), eliminando il readback.

## Cosa fa il backend

- **Adapter selection con log**: enumera gli adapter DXGI, li logga
  tutti (`[dx12] adapter[i] "nome" vendor VRAM score`) e li ordina con
  scoring dichiarato (NVIDIA/AMD discreta e nome RTX/Radeon RX
  preferiti, Intel/iGPU e shared-only penalizzati, software escluso).
  Su un portatile ibrido Intel UHD + RTX 4060 la RTX vince; se la
  preferita fallisce `D3D12CreateDevice`, prova le altre in ordine e
  infine WARP, dichiarando ogni fallback nel log.
- **Feature level** provati in ordine 12_1 → 12_0 → 11_1 → 11_0.
- **Debug layer** opzionale (`HTOOL_DX12_DEBUG=1`): se i Graphics
  Tools non sono installati, lo dichiara e continua senza.
- Command queue diretta, **command allocator per frame** (2 frame in
  flight), command list, **descriptor heap RTV/DSV/CBV-SRV**
  (shader-visible, CBV per frame + slot SRV riservati), **root
  signature** (tabella CBV `b0` + root constants `b1` per la matrice
  model), **PSO** grafica completa.
- **HLSL embedded** compilato a runtime con `D3DCompile`
  (`vs_5_0`/`ps_5_0`, strictness; debug+skip-optimization col debug
  layer): errori loggati con il blob diagnostico completo.
  Illuminazione emisferica + sole + speculare, emissivo (fari/marker),
  nebbia esponenziale, tonemap leggero.
- **Vertex/index buffer indicizzati** in upload heap a crescita
  geometrica, mappati persistenti: la mesh procedurale è ricostruita
  su CPU ogni frame (come OpenGL), quindi upload heap è la scelta
  onesta per dati dinamici. **Constant buffer** upload con uno slot
  256 B per frame.
- **Depth buffer** D32_FLOAT, target offscreen R8G8B8A8_UNORM,
  **resize** con ricreazione RT/DSV/readback, **fence + evento Win32**
  con timeout e `GetDeviceRemovedReason` in caso di stallo.
- Scene: camion procedurale completo del configuratore (cabina,
  parabrezza inclinato, griglia, fari emissivi, specchi, serbatoi,
  4 rimorchi, ruote con sterzo/rotazione, spoiler/bullbar/luci
  tetto/minigonne/scarico), officina, container, coni, lampioni,
  alberi, montagne, griglia di riferimento, OBJ utente su turntable;
  mappa Europa stilizzata con graticola, rotte sollevate, marker
  città pulsanti e mini-camion sulla rotta selezionata. Asset
  originali procedurali, nessun contenuto SCS.
- Camere orbitale/inseguimento/cabina come OpenGL.

## Limiti dichiarati (fase 2)

- **Nessuna shadow map DX12** (OpenGL ha PCF 2048): il flag ombre del
  configuratore non ha effetto sul backend DX12.
- Nessuna texture/SRV attiva (slot heap riservati), niente MSAA
  (target 1x, come il readback OpenGL), cull `NONE` dichiarato per
  winding misto delle mesh procedurali.
- Readback sincrono: niente pipelining reale dei 2 frame in flight
  finché la UI resta SDL.
- **Non verificato su Windows/RTX 4060** al momento della consegna:
  la verifica è CI Windows (build MSYS2/MinGW + `--selftest` con
  render headless 320×180 e controllo pixel) e il test reale di
  Francy. Il log `[dx12]` (adapter, feature level, shader, errori
  HRESULT) va incollato nel report di test.

## Selftest

```powershell
.\htool.exe --selftest
```

Su Windows include il selftest DX12 headless (init senza finestra,
render viewer+mappa 320×180, varianza/colori pixel, log adapter).
Su Linux/macOS stampa `SKIP dx12 selftest` dichiarato: non è una
prova DX12.
