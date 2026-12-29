/* HTool real 3D renderer: SDL3 window + OpenGL 3.3 core.
 * Declared honestly: this is OpenGL, not SDL_GPU. SDL_GPU needs per-backend
 * compiled shaders (SPIR-V/MSL/DXIL via SDL_shadercross); OpenGL 3.3 gives
 * one GLSL source that runs on Windows/Linux/macOS and llvmpipe for QA. */
#ifndef HTOOL_GL3D_H
#define HTOOL_GL3D_H

#include <SDL3/SDL.h>
#include <stdbool.h>

typedef struct {
    float cab_color[3];
    float trailer_color[3];
    int trailer_type;      /* 0 box, 1 tanker, 2 flatbed, 3 curtain */
    bool spoiler, bullbar, roof_lights, side_skirts, exhaust_stack;
    float steer;           /* radians, front wheels */
    float wheel_rot;       /* radians */
    float truck_x, truck_z, truck_yaw;
    float speed_kmh;
    bool headlights;
    int quality;           /* 0 low, 1 medium, 2 high, 3 ultra */
    bool shadows, fog;
    float time_s;
    /* optional user OBJ model rendered on a turntable beside the truck */
    const float *obj_verts;   /* xyz triples */
    const int *obj_tris;      /* index triples */
    int obj_vert_count, obj_tri_count;
    float obj_center[3], obj_radius;
} SceneParams;

typedef struct {
    float yaw, pitch, distance;
    int mode;              /* 0 orbit, 1 chase/drive, 2 cab first person */
    float fp_x, fp_y, fp_z;/* first-person free camera */
} CameraParams;

typedef struct {
    const char *name;
    const char *country;
    double lat, lon;
} MapCity;

typedef struct {
    float yaw, pitch, distance, pan_x, pan_z;
    int from, to;
    float anim_t;          /* 0..1 truck along selected route */
    float time_s;
    bool fog;
} MapParams;

bool gl3d_init(SDL_Window *window);
void gl3d_set_es(bool es); /* OpenGL ES 3.0 fallback (GLSL ES 3.00) */
void gl3d_shutdown(void);
const char *gl3d_renderer_name(void);
/* Renders into an internal FBO and returns a new SDL_Surface (caller frees
 * with SDL_DestroySurface), or NULL on failure. */
SDL_Surface *gl3d_render_viewer(int w, int h, const SceneParams *scene,
                                const CameraParams *cam);
SDL_Surface *gl3d_render_map(int w, int h, const MapCity *cities, int city_count,
                             const int (*routes)[2], int route_count,
                             const MapParams *map);
/* Project a city to screen pixels for UI labels; false if behind camera. */
bool gl3d_map_project(int w, int h, const MapParams *map, double lat, double lon,
                      float *out_x, float *out_y);

#endif
