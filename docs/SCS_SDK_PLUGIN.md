# Plugin nativo SCS SDK (C/C++) — Telemetry + Input

Questo è il canale **ufficiale** SCS per i plugin: una libreria nativa
C/C++ (DLL su Windows, SO su Linux) che il gioco carica da
`bin/win_x64/plugins` (Windows) o `bin/linux_x64/plugins` (Linux).
È una cosa diversa dalle mod `.scs` (dati: ZIP/HashFS, vedi
`docs/SCS_WRAPPER.md`) e dallo scripting C# esterno
(`docs/SCRIPTING_CSHARP.md`): **il C# non gira dentro il gioco**, è un
client esterno che legge la telemetria pubblicata da questo plugin.

## Base ufficiale e licenza

- SDK ufficiale SCS, versione **1.17** (ultima stabile sulla Modding Wiki
  "Telemetry" al momento della scrittura):
  `https://download.eurotrucksimulator2.com/scs_sdk_1_17.zip`
- Gli header ufficiali sono vendorizzati in `src/sdk/include/` perché la
  licenza SDK (`src/sdk/SCS_SDK_LICENSE.txt`, © SCS Software 2016) lo
  permette espressamente: uso, copia, modifica e ridistribuzione con
  l'avviso di copyright e il permesso inclusi, senza garanzia.
- Il codice del plugin (`src/sdk/htool_telemetry_plugin.cpp`) è originale
  HTool; gli header restano SCS con la loro licenza.

## Export implementati

Telemetry API (richiesta dal gioco):

- `scs_telemetry_init(version, params)` — accetta major version 1
- `scs_telemetry_shutdown()`

Input API (documentata dall'SDK 1.14):

- `scs_input_init(version, params)` — registra un device virtuale
  `htool_virtual_input` con 4 assi float (sterzo, acceleratore, freno,
  frizione) e 4 pulsanti bool
- `scs_input_shutdown()`

**Limite dichiarato:** il device Input è per ora *neutro*: non inietta
ancora eventi nel gioco (il callback risponde "nessun evento"). Alimentare
assi/pulsanti da HTool/C# è il passo successivo; la struttura shared memory
ha già i campi.

## Cosa registra il plugin

Eventi: `frame_start`, `paused`, `started`, `configuration`, `gameplay`.

Canali telemetria: placement mondo (posizione + heading/pitch/roll),
velocità, giri motore, marcia, marcia visualizzata, carburante, AdBlue,
distanza/tempo/limite di navigazione, sterzo/acceleratore/freno/frizione.

Dalla configurazione estrae: marca e nome camion, capacità serbatoio,
nome rimorchio, carico e città di partenza/destinazione del job.

## Shared memory / IPC

Il plugin pubblica uno snapshot (`src/sdk/htool_telemetry_shared.h`,
magic `HTLM`, seqlock per letture coerenti) in:

- Windows: mapping `Local\HToolTelemetry`
- Linux: POSIX shm `/htool-telemetry`
- Debug/test: file indicato da `HTOOL_TELEMETRY_FILE`

Lettori: il menu avanzato di HTool (stato telemetria live/assente
dichiarata) e il client C# `TelemetryClient` esterno.

## Installazione (con conferma)

Dal menu avanzato, azione installa-plugin con argomento
`<cartella gioco>|confirm`: copia `htool_telemetry.dll` (Windows) o
`htool_telemetry.so` (Linux) in `bin/win_x64/plugins` /
`bin/linux_x64/plugins` del gioco, creando le cartelle. **Nessuna
installazione silenziosa**: senza `|confirm` l'azione rifiuta.

In alternativa copia a mano il file dal pacchetto release
(`sdk-plugin/htool_telemetry.dll`) nella cartella plugins del gioco.

Comandi console del gioco (disponibili solo se all'avvio c'è almeno un
plugin telemetria):

- `sdk reinit` — deinit + init di tutte le API SDK
- `sdk unload` — deinit + scarica i plugin
- `sdk reload` — deinit, scarica, ricarica, init

## Verifica

- Export verificati con `nm -D` sulla `.so` Linux:
  `scs_telemetry_init/shutdown`, `scs_input_init/shutdown`.
- Mock host (`tests/sdk_mock_host.cpp`, POSIX): carica il plugin con
  `dlopen`, simula il gioco (log/register), chiama init, spara
  configurazione camion + canali velocità/placement + frame_start,
  shutdown, e rilegge la shared memory: **15 controlli, 0 fallimenti**.
- Non ancora verificato: DLL Windows, caricamento nel gioco vero
  ETS2/ATS e telemetria live — servono il tuo PC e il gioco. Il menu
  dichiara "telemetria assente" finché non arriva un frame reale.
