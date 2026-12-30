/* Stub dichiarato del backend DX12 per piattaforme non Windows
 * (Linux/macOS/Web) o build con HTOOL_RENDERER_DX12=OFF.
 * Stessa API di renderer_dx12.hpp, nessuno simbolo D3D12: ogni
 * chiamata dichiara la non disponibilita' e il chiamante usa OpenGL.
 * Questo file NON e' una prova del renderer DX12 vero. */
#include "renderer_dx12.hpp"

#include <cstdio>

extern "C" {

bool dx12_compiled_in(void) { return false; }

bool dx12_init(SDL_Window *window, bool debug_layer)
{
    (void)window;
    (void)debug_layer;
    return false;
}

void dx12_shutdown(void) {}
bool dx12_is_ready(void) { return false; }

const char *dx12_adapter_name(void)
{
    return "Direct3D 12 non disponibile su questa piattaforma";
}

const char *dx12_status(void)
{
#if defined(_WIN32)
    return "DX12 disattivato in build (HTOOL_RENDERER_DX12=OFF): "
           "fallback OpenGL dichiarato";
#else
    return "DX12 solo Windows: fallback OpenGL dichiarato";
#endif
}

bool dx12_resize(int w, int h)
{
    (void)w;
    (void)h;
    return false;
}

SDL_Surface *dx12_render_viewer(int w, int h, const SceneParams *scene,
                                const CameraParams *cam)
{
    (void)w; (void)h; (void)scene; (void)cam;
    return nullptr;
}

SDL_Surface *dx12_render_map(int w, int h, const MapCity *cities,
                             int city_count, const int (*routes)[2],
                             int route_count, const MapParams *map)
{
    (void)w; (void)h; (void)cities; (void)city_count;
    (void)routes; (void)route_count; (void)map;
    return nullptr;
}

int dx12_selftest(void)
{
    std::printf("SKIP dx12 selftest: backend DX12 non compilato "
                "(solo Windows); nessun test DX12 eseguito\n");
    return 0;
}

} /* extern "C" */
