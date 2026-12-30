# HTool — formati ETS2 supportati (fase 1)

Parser originali in `src/core/` (C++20 dietro API C stabile
`htool_core.h`). Nessun asset SCS, nessuna chiave, nessun bypass:
i formati cifrati/binari non documentati vengono **rilevati e rifiutati**
con un errore preciso, mai aggirati.

## Tabella supporto

| Formato | Stato | Note oneste |
|---|---|---|
| ZIP `.scs`/`.zip` STORE+DEFLATE | ✅ completo | central directory, ZIP64 base, CRC, zip-slip, limiti anti-bomb; DEFLATE richiede zlib (fallback dichiarato senza) |
| HashFS v1 (`SCS#` v1 `CITY`) | ⚠️ parziale, sola lettura | layout community-documentato sotto; percorsi recuperati dai listing di directory, voci orfane dichiarate come `<hash:…>` |
| HashFS v2 | ⚠️ via tool esterno utente | rilevato dal magic `SCS#` v2; estrazione reale con Extractor (GPL-2.0) o `scs_packer` ufficiale forniti dall'utente, cache sandbox + overlay VFS; senza tool è dichiarato assente, nessun bypass — vedi [SCS_WRAPPER.md](SCS_WRAPPER.md) |
| SII/SUI testuale (`SiiNunit`) | ✅ completo generico | unit, attributi, array `[]`/`[i]`, stringhe con escape, numeri, bool, token, tuple, blocchi annidati, commenti `#`/`//`, `@include` con anti-ciclo e limite profondità |
| SII binario/cifrato (`ScsC`/`BSII`) | ⛔ rilevato, non supportato | nessun bypass/chiave; aprilo in forma testuale |
| Indice `def/` | ✅ | `def ricorsivo .sii` inclusi multi-file `def/<base>.<mod>.sii`; classi city/country/model/prefab/road_look e generiche; `@include` risolto nel VFS |
| `.mat` testuale | ✅ completo generico | effetto + `texture[i]`; sintassi unit come SII senza `SiiNunit` |
| TOBJ testuale | ✅ completo | `map <tipo>`, percorso `.dds`, `addr` |
| TOBJ binario | ⚠️ euristica dichiarata | solo scansione stringhe per percorso `.dds`, confidenza bassa esplicita |
| DDS legacy + DX10 | ✅ header/layout | BC1–BC7 e non compresso riconosciuti, dimensioni mip calcolate; decode CPU anteprima BC1/BC3/non compresso 24/32bpp |
| PMD v4 | ⚠️ diagnostica | rilevamento versione + euristica stringhe `.mat` dichiarata |
| PMG `0x506d6713/6714/6715` | ⚠️ diagnostica | versione rilevata; parser geometria **non** validato, nessun offset inventato: viewer con fallback procedurale dichiarato |
| PPD v21–24 | ⚠️ diagnostica | rilevamento + riferimenti def euristici; altre versioni rifiutate |
| Settori mappa `.base`/`.aux` | ⚠️ parziale sperimentale | layout sotto, versione supportata esplicita (1), item Road `0x03`/Prefab `0x04`/Model `0x05`/City `0x0C`; item sconosciuto = errore con offset, niente salti indovinati; token `uint64` opaco esadecimale |
| Settori `.mbd` | ⚠️ header/conteggi | |
| Virtual FS | ✅ | cartella + archivio in overlay (ultimo vince), cache LRU 64 MiB, scan cartella con thread pool |

## Layout implementati

### HashFS v1 (community-documentato)
Header 24 B: magic `SCS#`, `u16` versione = 1, `u16` flags, `char[4]`
metodo hash `CITY`, `u32` numero voci, `u32` offset tabella voci,
`u32` riservato. Voce 32 B: `u64` hash CityHash64 del percorso,
`u64` offset payload, `u32` flags (bit0 directory, bit1 compresso
zlib), `u32` CRC32, `u32` dimensione, `u32` dimensione compressa.
I payload directory sono listing testuali, una voce per riga,
directory prefissate `*`. I percorsi si recuperano camminando i
listing dalla root (hash di `""`); le voci non raggiunte restano
orfane dichiarate. Limiti: voci ≤ 200 000, entry ≤ 512 MiB.

### Settori mappa (`.base`/`.aux`)
Header 16 B: `u32` versione (supportata: **1**), `u32` flags,
`u64` riservato. Poi `u32 item_count`, item, `u32 node_count`, nodi.
Item: `u32` tipo, `u64` uid, 57 B bounds kdop, coda per tipo:
Road = token `u64`, due uid nodo, flags, lunghezza `f32`;
Prefab = token, uid nodo, posizione `3×f32`, yaw, flags;
Model = token, posizione, yaw, scala, flags;
City = token, posizione, flags/popolazione, raggio.
Nodo (40 B): uid, posizione `3×f32`, flags, uid item avanti/indietro.
`.mbd`: header + conteggi item/nodi. Versioni o tipi item sconosciuti
sono errori duri con offset esatto. Questo layout va validato su
settori reali dell'utente prima di dichiararlo completo: in UI la
mappa da settori è etichettata "approssimata dichiarata".

### Sicurezza (tutti i parser)
Bounds check su ogni lettura, limiti su conteggi/allocazioni
(file ≤ 2 GiB via lettura a range per gli archivi, entry ≤ 512 MiB,
testo ≤ 64 MiB, unit/attributi limitati), rifiuto zip-slip
(`..`, percorsi assoluti, drive letter), guardia decompression-bomb
(rapporto > 1000), verifica CRC ZIP/HashFS, errori con
file/offset/expected/actual. Test fuzz leggero (troncamenti e
mutazioni deterministiche) in `tests/core_tests.cpp`.

## Fonti

- SCS Modding Wiki (documentazione ufficiale modding, SII/def):
  https://modding.scssoft.com/wiki/Main_Page
- CityHash (algoritmo pubblico, implementazione originale in
  `core_text.cpp`): https://github.com/google/cityhash
- DDS / DX10 header (Microsoft): https://learn.microsoft.com/en-us/windows/win32/direct3ddds/dx-graphics-dds-pguide
- DXGI_FORMAT BC1–BC7 (Microsoft): https://learn.microsoft.com/en-us/windows/win32/api/dxgiformat/ne-dxgiformat-dxgi_format
- ZIP APPNOTE (PKWARE): https://pkware.cachefly.net/webdocs/casestudies/APPNOTE.TXT
- zlib: https://zlib.net/
- SDL3 (UI/renderer): https://wiki.libsdl.org/SDL3/

HashFS v1, PMD/PMG/PPD e settori mappa non hanno specifica ufficiale
pubblica completa: le parti implementate seguono la documentazione
community riassunta sopra e sono marcate parziali/sperimentali finché
non validate su file reali dell'utente.
