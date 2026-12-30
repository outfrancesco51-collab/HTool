# Scripting C# esterno — HTool.Scripting + HTool.ScriptHost

Il C# in HTool è un **layer esterno**: gira in un processo separato sul tuo
PC, mai dentro ETS2/ATS (il gioco supporta plugin nativi C/C++ via SDK,
vedi `docs/SCS_SDK_PLUGIN.md`). Serve a leggere gli archivi `.scs`,
tradurre il linguaggio delle mod (SII/def) in oggetti C#/JSON, applicare
rotazioni/trasformazioni ai nodi modello e leggere la telemetria live
pubblicata dal plugin SDK.

## Progetti (`src/scripting/`)

- **HTool.Scripting** (net8.0) — libreria con classi originali:
  - `ScsArchive` — rilevamento magic ZIP/HashFS, lettura ZIP nativa,
    HashFS via tool esterno (Extractor/scs_packer) con cache sandbox
  - `VirtualFileSystem` — overlay su cartelle estratte
  - `SiiDocument` / `DefTranslator` — parser SII/def → AST → oggetti
    tipizzati (vehicle, accessory, cargo, city, prefab, model, manifest;
    classi sconosciute preservate) → JSON / DTO C#, round-trip
  - `Transform3D` / `Vector3D` / `Quaternion` / `Rotation`
  - `ModelNode` / `SceneGraph`, `MapSector`, `Material` / `Texture`
  - `ScriptContext` — log e permessi filesystem limitati allo script
  - `TelemetryClient` — legge la shared memory/file del plugin SDK
- **HTool.ScriptHost** (net8.0) — eseguibile console: compila ed esegue
  script utente `.cs` in un processo separato con timeout e cattura
  output; CLI `list`, `translate`, `rotate-demo`, `run`, `telemetry`.

Esempi in `src/scripting/examples/`: `ListScs.cs` (elenca un .scs),
`TranslateVehicle.cs` (def veicolo → JSON), `RotateNode.cs` (rotazione
nodo modello → JSON salvato).

## Requisiti sul tuo PC

- **.NET 8 runtime** (o SDK per ricompilare): https://dotnet.microsoft.com
- Per HashFS v2: Extractor o scs_packer come in `docs/SCS_WRAPPER.md`.

Senza .NET, HTool dichiara lo scripting "assente" nel menu avanzato: i
pulsanti F3/F4 danno un errore esplicito, niente finte esecuzioni.
La build CMake pubblica l'host in `build/scripting/` solo se trova
`dotnet`; altrimenti salta il passo e lo dichiara.

Variabile `HTOOL_SCRIPT_HOST`: percorso esplicito dell'eseguibile host se
non è accanto a HTool o in `src/scripting/`.

## Sandbox: limiti onesti

Gli script girano in un processo separato con working directory dedicata,
timeout e permessi filesystem limitati dichiarati in `ScriptContext`.
**Non** è una sandbox di sistema operativo completa (niente container/
AppContainer): esegui solo script di cui ti fidi, come faresti con
qualsiasi `.cs` compilato sul tuo PC.

## Integrazione con l'app C++

L'app SDL invoca l'host come processo esterno (F3 esempio ListScs con
l'archivio selezionato, F4 traduzione del file SII/def selezionato) e ne
mostra output/errori nel log del menu avanzato. Nessun hosting CLR dentro
il processo HTool: dichiarato e voluto, per stabilità.
