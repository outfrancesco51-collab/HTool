# HTool.Scripting — C# scripting per HTool

Classi C# originali (net8.0, **zero pacchetti NuGet esterni**, solo BCL) per
leggere archivi `.scs`, tradurre il linguaggio mod ETS2 (SII/def) in oggetti
tipizzati, applicare rotazioni/trasformazioni 3D e leggere la telemetria del
plugin nativo SCS SDK **da fuori dal gioco**.

> **C# resta esterno, mai dentro il gioco.** Il plugin SCS SDK è nativo
> C/C++ (`src/sdk/`); la libreria e gli script C# girano in un processo
> separato e leggono solo la memoria condivisa/file pubblicati dal plugin.
> Nessun codice C# viene caricato in ETS2/ATS.

## Struttura

```
src/scripting/
  HTool.Scripting/     libreria (net8.0)
    ScsArchive.cs        .scs ZIP nativo + HashFS via tool esterno
    VirtualFileSystem.cs overlay cartelle/archivi (ultimo mount vince)
    Sii.cs               parser/writer SII/def testuale generico
    DefTranslator.cs     AST -> DTO tipizzati, JSON, generazione DTO C#
    Math3D.cs            Vector3D / Quaternion / Rotation / Transform3D / Matrix4x4D
    Scene.cs             ModelNode / SceneGraph
    MapSector.cs         settori mappa .base/.aux/.mbd (layout docs/FORMATS.md)
    MaterialTexture.cs   .mat / .tobj / header DDS
    ScriptContext.cs     log, root filesystem consentite, limiti tempo/output
    TelemetryClient.cs   client esterno telemetria plugin nativo
  HTool.ScriptHost/    console host (list/translate/rotate-demo/telemetry/run)
  examples/            ListScs.cs, TranslateVehicle.cs, RotateNode.cs
  tests/               test console con assert propri (nessun framework esterno)
```

## Build e test

Serve .NET SDK 8. Nessun restore da rete: i progetti non hanno
`PackageReference` (il progetto temporaneo degli script utente azzera anche
le sorgenti NuGet con un `nuget.config` generato).

```sh
cd src/scripting
dotnet build HTool.Scripting/HTool.Scripting.csproj -c Release
dotnet build HTool.ScriptHost/HTool.ScriptHost.csproj -c Release
dotnet run --project tests/HTool.Scripting.Tests -c Release
```

## Host CLI

```sh
dotnet run --project HTool.ScriptHost -c Release -- list <archivio.scs>
dotnet run --project HTool.ScriptHost -c Release -- translate <file.sii> [out.json]
dotnet run --project HTool.ScriptHost -c Release -- rotate-demo [out.json]
dotnet run --project HTool.ScriptHost -c Release -- telemetry
dotnet run --project HTool.ScriptHost -c Release -- run examples/RotateNode.cs
dotnet run --project HTool.ScriptHost -c Release -- run examples/ListScs.cs --allow <cartella> -- <archivio.scs>
dotnet run --project HTool.ScriptHost -c Release -- run examples/TranslateVehicle.cs --allow <cartella> -- <file.sii> [out.json]
```

`run` compila lo script utente `.cs` con `dotnet build` di un progetto
temporaneo generato che referenzia `HTool.Scripting` (niente Roslyn in
processo, niente pacchetti esterni), poi lo esegue in un **processo
separato** con timeout (default 30 s, `--timeout`), stdout/stderr catturati
e troncati a 4 MiB, working directory sandbox temporanea (rimossa a fine
run, `--keep-temp` per tenerla). Le cartelle `--allow` sono passate allo
script via `HTOOL_ALLOWED_ROOTS` e lette da `ScriptContext.FromEnvironment()`.
Se l'host non trova `HTool.Scripting.csproj` (cerca risalendo dalla cartella
del binario e dalla cwd), imposta `HTOOL_SCRIPTING_DIR=<...>/src/scripting`.
Se `dotnet` non è nel PATH, imposta `HTOOL_DOTNET=<percorso dotnet>`.

### Limiti sandbox onesti

Un processo separato con timeout **non è una sandbox del sistema operativo**:
uno script utente è C# normale con i privilegi dell'utente e può fare
qualsiasi cosa possa fare l'utente (rete, filesystem, processi).
`ScriptContext` limita solo il codice che passa volontariamente dalla sua
API (root consentite, budget tempo/output, check cooperativi; i symlink
dentro una root possono comunque puntare fuori). Esegui solo script di cui
ti fidi. Per isolamento vero servono meccanismi OS (utente separato,
container, AppContainer, ecc.), fuori scope qui.

## Archivi `.scs`

- **ZIP** (magic `PK\x03\x04`, anche vuoto `PK\x05\x06`/spanned `PK\x07\x08`):
  letto nativamente con `System.IO.Compression`. Guardie: zip-slip (`..`,
  percorsi assoluti, drive letter), entry ≤ 512 MiB, totale ≤ 4 GiB,
  rapporto di compressione ≤ 1000 (anti decompression-bomb), ≤ 200 000 entry.
- **HashFS v1/v2** (magic `SCS#`, versione u16 LE a offset 4): **non**
  decodificato nativamente, nessuna chiave/bypass. Viene estratto con un
  tool esterno configurabile (`ScsArchiveOptions.ExternalToolPath`, oppure
  ricerca nel PATH di `scs-extract`, `Extractor`, `scs_packer` e varianti
  `.exe`), lanciato **senza shell** (`UseShellExecute=false`, argv separati),
  con timeout (default 5 min, kill dell'albero di processi) e output
  catturato. Il template argomenti è configurabile
  (`ExternalToolArgumentsTemplate`, default `"{archive} {output}"`,
  placeholder `{archive}`/`{output}`; es. per scs_packer:
  `extract "{archive}" -root "{output}"`). L'estratto è cachato in
  `<cache>/<sha256-archivio>/` con marker `.htool-complete`: a parità di
  hash il tool non viene rilanciato. Senza tool disponibile l'apertura
  fallisce con un errore preciso che spiega le alternative.

## SII/def e traduttore

Parser generico completo per SII testuale: `SiiNunit`, unit
`classe : nome { ... }`, attributi, array `[]`/`[i]`, stringhe con escape,
numeri (inclusi float esadecimali `&3f800000`), bool, token, tuple,
placement `(x, y, z) (qw; qx, qy, qz)`, blocchi annidati, unit annidate,
commenti `#`/`//`/`/* */`, `@include` con resolver (file o VFS), anti-ciclo
e limiti di profondità/conteggi. SII binario/cifrato (`ScsC`/`BSII`) è
rilevato e rifiutato, mai aggirato.

`DefTranslator` mappa le classi note in DTO tipizzati — `VehicleDef`,
`AccessoryDef` (tutte le `accessory_*_data`), `CargoDef`, `CityDef`,
`PrefabDef`, `ModelDef`, `ModManifestDef` (`mod_package`) — e tutto il resto
in `UnknownDef`. Ogni attributo resta disponibile genericamente
(`Properties`), gli attributi sconosciuti sono preservati in
`UnknownAttributes`, e l'export JSON include la lista completa e ordinata
degli attributi: **SII → JSON → SII** fa round-trip senza perdere dati
(verificato nei test). `GenerateCSharpDtos` genera classi DTO C# originali
con tipi inferiti da unit campione.

## Matematica 3D e scena

Coordinate destrorse, Y in alto, angoli in **gradi** alla superficie API.
Ordine di Eulero: yaw (Y) \* pitch (X) \* roll (Z). `Quaternion` (prodotto
di Hamilton, slerp, matrice), `Rotation` (wrapper amichevole),
`Transform3D` (posizione/rotazione/scala, `Apply`, `Compose`, `Inverse`,
matrice; con scala non uniforme sotto rotazione il risultato esatto richiede
la matrice completa, dichiarato nel codice), `ModelNode`/`SceneGraph`
(gerarchia, world transform, rotazioni ricorsive, orbit, bounds).

## Settori mappa, materiali, texture

`MapSector` segue il layout documentato in `docs/FORMATS.md` (header 16 B,
versione supportata 1, item Road `0x03`/Prefab `0x04`/Model `0x05`/City
`0x0C` con bounds kdop 57 B preservati, nodi 40 B, token u64 opachi in hex;
`.mbd` solo header/conteggi). Versioni/tipi sconosciuti sono errori duri con
offset esatto, niente salti indovinati. Come in FORMATS.md, il layout è
community-documentato e **va validato su settori reali** prima di
dichiararlo completo. `Material` parsa `.mat` testuali (effetto +
`texture[i]`/`texture_name[i]`), `Tobj` parsa il formato testuale e per il
binario fa solo una scansione stringhe dichiarata a bassa confidenza,
`DdsHeader` legge header DDS legacy/DX10 (BC1–BC7 riconosciuti, livelli mip
e stima payload).

## Telemetria (client esterno)

`TelemetryClient` legge il layout condiviso di
`src/sdk/htool_telemetry_shared.h` (magic `HTLM` `0x48544C4D`, versione 1,
struct 624 B, seqlock: sequence dispari = scrittura in corso, si riprova;
sequence deve essere identica prima/dopo la lettura). Sorgenti in ordine:

1. file da env `HTOOL_TELEMETRY_FILE` (test/mock/debug);
2. Windows: mapping `Local\HToolTelemetry` via `MemoryMappedFile`;
3. POSIX shm `/htool-telemetry` (Linux: `/dev/shm/htool-telemetry`).

Lo snapshot espone flags running/paused/job, timestamp/frame, stringhe
game/truck/trailer/cargo/job, placement double x/y/z, heading/pitch/roll in
giri unitari (con conversione in gradi), speed/rpm/gear/displayedGear,
fuel/capacità/adblue, navigazione (distanza/tempo/limite), steering/
throttle/brake/clutch, input buttons/axes, ultimo evento gameplay, più
JSON. Il comando `telemetry` dell'host stampa lo snapshot JSON oppure
dichiara l'assenza (JSON `{"telemetry":"absent",...}` su stdout, motivo su
stderr, exit code 1) se gioco/plugin non stanno pubblicando.

Ripeto: **il C# è sempre esterno al gioco** — consuma la telemetria da un
altro processo; dentro ETS2/ATS gira solo il plugin nativo.
