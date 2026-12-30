# Licenze di terze parti

HTool è distribuito con licenza MIT (vedi `LICENSE`). I componenti di
terze parti inclusi nei pacchetti release restano sotto le rispettive
licenze:

## SDL3 (Simple DirectMedia Layer)

- Copyright (c) 1997-2025 Sam Lantinga e contributori SDL.
- Licenza: **zlib license** — uso, copia, modifica e redistribuzione
  consentiti, anche commerciali, mantenendo l'avviso di copyright e
  senza attribuire falsamente l'origine del software; nessuna
  garanzia.
- Testo completo: https://www.libsdl.org/license.php e nel pacchetto
  MSYS2 (`share/licenses/SDL3/`).
- Nei pacchetti Windows `SDL3.dll` (build MSYS2/MinGW) è redistribuita
  sotto questa licenza. Se SDL3 è compilata statica da sorgente via
  FetchContent (tag `release-3.2.16`), nessuna DLL è inclusa e la
  stessa licenza si applica al codice collegato.

## zlib

- Copyright (c) 1995-2024 Jean-loup Gailly e Mark Adler.
- Licenza: **zlib license** (stesse condizioni sopra).
- Usata dal core parser per le entry DEFLATE degli archivi `.scs`/ZIP;
  su Windows può arrivare come `zlib1.dll` nel pacchetto, su Linux è
  la libreria di sistema. Testo: https://zlib.net/zlib_license.html

## Componenti di sistema Windows (non redistribuiti)

Direct3D 12 (`d3d12.dll`), DXGI (`dxgi.dll`), compilatore HLSL
(`d3dcompiler_47.dll`) e OpenGL (`opengl32.dll`) sono componenti del
sistema operativo Microsoft, usati a runtime e **non** inclusi nei
pacchetti HTool.

## SCS SDK 1.17 (header ufficiali)

- Copyright (c) 2016 SCS Software.
- Licenza permissiva stile MIT inclusa in `src/sdk/SCS_SDK_LICENSE.txt`:
  uso, copia, modifica, pubblicazione e ridistribuzione consentiti con
  avviso di copyright e permesso inclusi; nessuna garanzia.
- Gli header in `src/sdk/include/` sono vendorizzati sotto questa
  licenza; il codice del plugin HTool è originale MIT.

## Tool esterni NON inclusi (forniti dall'utente)

- **Extractor** (github.com/sk-zk/Extractor): GPL-2.0. HTool lo invoca
  come processo separato se l'utente lo installa; non è incluso né
  ridistribuito nei pacchetti HTool.
- **scs_packer** ufficiale SCS Software: proprietà SCS, da scaricare
  dai canali ufficiali; HTool lo invoca soltanto, mai ridistribuito.
- **7-Zip / unzip / tar**: fallback opzionali di sistema per gli ZIP,
  invocati come processi esterni, non inclusi.
- **.NET 8** (Microsoft, MIT): runtime/SDK richiesto per lo scripting
  C# esterno; non incluso nei pacchetti, da installare da
  https://dotnet.microsoft.com.

## Contenuti

Camion, mappa, fixture di demo e tutti gli asset grafici sono
originali e procedurali: nessun contenuto SCS Software è incluso.
Euro Truck Simulator 2 è un marchio di SCS Software; HTool è un
progetto indipendente della community, non affiliato a SCS Software.
Usa HTool solo con contenuti che hai il diritto di modificare.
