# HTool .SCS wrapper — leggere davvero gli archivi ETS2/ATS

HTool distingue i due formati `.scs` dai **primi 4 byte** (magic) e li legge
in modo diverso. Nessun asset SCS è incluso nel repository e nessun tool
esterno viene ridistribuito da HTool.

## I due formati

| Magic (primi 4 byte) | Formato | Come lo legge HTool |
|---|---|---|
| `PK\x03\x04` | **ZIP** (mod create dalla community, spesso rinominate `.scs`) | **Nativo**: parser ZIP interno (STORE + DEFLATE, CRC, anti zip-slip/anti-bomb). Fallback opzionale: `7z`/`unzip`/`tar` esterni. |
| `SCS#` + versione u16 = 1 | **HashFS v1** (file di gioco fino a 1.49) | **Nativo**: lettore HashFS v1 interno (layout community documentato), sola lettura. |
| `SCS#` + versione u16 = 2 | **HashFS v2** (file di gioco da 1.50) | **Tool esterno fornito dall'utente**: HTool non lo decifra/aggira da solo. Serve uno degli estrattori sotto, oppure apri la cartella già estratta. |

## Tool esterni per HashFS v2 (da installare tu)

HTool cerca, in quest'ordine di preferenza, un eseguibile configurato da te:

1. **Extractor** (open-source, GPL-2.0, github.com/sk-zk/Extractor) — supporta
   HashFS v1+v2 e ZIP. Comando usato da HTool:
   `extractor <archivio.scs> -d <cartella destinazione>`
2. **scs_packer** (ufficiale SCS Software, dalla Modding Wiki
   "Game Archive Packer") — estrae HashFS v1+v2 (crea solo v2); **non**
   estrae gli ZIP normali. Comando usato da HTool:
   `scs_packer extract <archivio.scs> -root <cartella destinazione>`
3. **scs-extract** (varianti open-source): HTool prova
   `scs-extract <archivio.scs> <destinazione>` e la forma
   `scs-extract -x -d <destinazione> <archivio.scs>`.

Per gli ZIP il fallback esterno (solo se il nativo fallisce o se lo forzi) è
`7z x -y -o<dest> -- <archivio>`, `unzip -q -o <archivio> -d <dest>` o
`tar -xf <archivio> -C <dest>`.

### Dove mettere il tool

HTool lo cerca in: percorso esplicito (impostazioni/variabili d'ambiente),
cartella dell'eseguibile HTool, sottocartella `tools/`, poi nel `PATH`.
Variabili d'ambiente:

- `HTOOL_SCS_EXTRACTOR` — percorso di Extractor / scs-extract
- `HTOOL_SCS_PACKER` — percorso di scs_packer ufficiale
- `HTOOL_SCS_7Z` — percorso di 7z
- `HTOOL_SCS_TOOL_CMD` — comando personalizzato con segnaposto
  `{archive}` e `{dest}` (eseguito senza shell: niente injection)
- `HTOOL_SCS_CACHE` — cartella cache (default: temp di sistema
  `htool-scs-cache`)

Su Windows metti per esempio `extractor.exe` o `scs_packer.exe` accanto a
`htool.exe` (oppure in `tools\`). Il pannello **MENU AVANZATO** del Browser
mostra lo stato reale dei tool (trovato + versione dal probe `--help`,
oppure "assente" con le istruzioni). Se il tool manca, HTool lo dichiara:
non inventa contenuti e non aggira protezioni.

Licenze: Extractor è GPL-2.0 — HTool lo *invoca* come processo separato
fornito da te, non lo include né lo ridistribuisce. `scs_packer` è
proprietà di SCS Software: scaricalo solo dai canali ufficiali SCS e non
ridistribuirlo. Vedi `docs/THIRD_PARTY_LICENSES.md`.

## Cache sandbox

Ogni archivio viene estratto in una cache isolata:

- chiave = nome archivio + primi 16 hex dello **SHA-256** del file: se
  l'archivio cambia, la cache si invalida da sola;
- estrazione in cartella staging, poi rinomina atomica; marker
  `.htool-cache.json` con hash, dimensione, formato e tool usato;
- validazione post-estrazione: niente symlink, niente percorsi fuori dalla
  sandbox, limiti anti-bomb (500.000 file / 16 GiB estratti);
- le entry zip-slip (`../`) vengono rifiutate, non "sanificate" in silenzio;
- timeout sui processi esterni (default 120 s) con kill allo scadere;
- quoting sicuro degli argomenti (niente shell: `fork/execvp` su POSIX,
  `CreateProcess` con command line quotata su Windows).

La cartella estratta viene montata come **overlay** nel Virtual FS di HTool:
browser, inspector SII/def/mat/tobj/dds, mappa e viewer leggono da lì.

## API C del wrapper

Header: `src/scs/scs_wrapper.h` (implementazione C++ in
`src/scs/scs_wrapper.cpp`). Funzioni principali:

- `ht_scs_detect(path, &format, detail, cap)` — magic ZIP/HashFS v1/v2
- `ht_scs_probe_tools(config, out, cap)` — stato reale dei tool esterni
- `ht_scs_extract(path, config, &result, err, cap)` — estrai in cache
- `ht_scs_clear_cache(config, err, cap)` — svuota la cache
- `ht_scs_sha256_file(path, out_hex65)` — hash archivio

## Scorciatoie nel Browser

- **F2** estrai/indicizza l'archivio selezionato e monta l'overlay
- **F3** esegui l'esempio di scripting C# `ListScs.cs` (se host presente)
- **F4** traduci il file SII/def selezionato in JSON via C# (se host presente)
- **F5** probe dei tool esterni

## Limiti onesti

- HashFS v2 **senza tool esterno non si legge**: è dichiarato in UI.
- I modelli PMG restano diagnostica/fallback finché il formato non è
  completamente documentato (vedi `docs/FORMATS.md`): niente geometria
  inventata.
- L'estrazione reale di file di gioco ETS2/ATS va provata sul tuo PC con
  il tuo tool e i tuoi file; qui è verificata con fixture sintetiche e un
  tool finto che simula la CLI di Extractor (test `htool_scs_tests`).
