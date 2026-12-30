/* HTool - backend Direct3D 12 nativo (solo Windows).
 *
 * Integrazione dichiarata (fase 2): rendering OFFSCREEN su texture
 * D3D12 + readback CPU in SDL_Surface, esattamente come il backend
 * OpenGL esistente (gl3d.c). La UI SDL (software renderer) resta
 * l'unica a presentare sulla finestra: un DXGI swapchain che presenta
 * sullo stesso HWND combatterebbe con la presentazione SDL, quindi
 * lo swapchain e' PREDISPOSTO nel codice (create/present/resize in
 * renderer_dx12.cpp) ma NON attivo di default. Costo dichiarato del
 * readback: una copia GPU->CPU sincrona per frame (fence wait) +
 * upload della surface come texture SDL; a 1600x848 sono ~5,4 MB per
 * frame copiati due volte. E' il prezzo dell'integrazione minima
 * onesta con la UI esistente; il percorso swapchain diretto e' il
 * passo successivo dichiarato in docs/RENDERER_DX12.md.
 *
 * Su piattaforme non Windows (o con HTOOL_RENDERER_DX12=OFF) viene
 * compilato renderer_dx12_stub.cpp: stessa API, stato dichiarato
 * "non disponibile", nessun simbolo D3D12.
 */
#ifndef HTOOL_RENDERER_DX12_HPP
#define HTOOL_RENDERER_DX12_HPP

#include <SDL3/SDL.h>
#include <stdbool.h>

#include "../gl3d.h" /* SceneParams / CameraParams / MapCity / MapParams */

#ifdef __cplusplus
extern "C" {
#endif

/* Scelta renderer da CLI/UI: --renderer=auto|gl|dx12.
 * auto = DX12 su Windows se init riesce, altrimenti OpenGL dichiarato. */
typedef enum {
    HT_RENDERER_AUTO = 0,
    HT_RENDERER_GL   = 1,
    HT_RENDERER_DX12 = 2
} HtRendererChoice;

/* true se il backend DX12 e' compilato in questo binario (Windows +
 * HTOOL_RENDERER_DX12=ON). Non implica che init riesca sulla macchina. */
bool dx12_compiled_in(void);

/* Inizializza device/adapter/queue/heaps/PSO/shader. window puo' essere
 * NULL (selftest headless): serve solo per predisporre lo swapchain.
 * debug_layer: abilita ID3D12Debug se disponibile (log dichiarato).
 * Idempotente: una seconda chiamata a init riuscito ritorna true. */
bool dx12_init(SDL_Window *window, bool debug_layer);
void dx12_shutdown(void);
bool dx12_is_ready(void);

/* Nome adapter scelto (es. "NVIDIA GeForce RTX 4060 Laptop GPU") o
 * stringa dichiarata se non inizializzato/non disponibile. */
const char *dx12_adapter_name(void);
/* Stato leggibile per UI/log: backend attivo, feature level, fallback. */
const char *dx12_status(void);

/* Ridimensiona target offscreen/depth/readback (chiamata anche
 * implicitamente dai render quando la dimensione cambia). */
bool dx12_resize(int w, int h);

/* Render offscreen + readback. Ritorna una nuova SDL_Surface
 * (SDL_PIXELFORMAT_RGBA32, il chiamante la libera con
 * SDL_DestroySurface) o NULL su errore: il chiamante ripiega su
 * OpenGL e lo dichiara. */
SDL_Surface *dx12_render_viewer(int w, int h, const SceneParams *scene,
                                const CameraParams *cam);
SDL_Surface *dx12_render_map(int w, int h, const MapCity *cities,
                             int city_count, const int (*routes)[2],
                             int route_count, const MapParams *map);

/* Selftest headless: init senza finestra, render viewer+mappa 320x180,
 * verifica pixel non uniformi, log adapter/feature level su stdout.
 * Ritorna il numero di failure. Su non-Windows stampa lo skip
 * dichiarato e ritorna 0 (non e' una prova DX12). */
int dx12_selftest(void);

#ifdef __cplusplus
}
#endif

#endif /* HTOOL_RENDERER_DX12_HPP */
