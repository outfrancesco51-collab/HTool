/* HTool 3D renderer implementation. See gl3d.h for the backend rationale.
 * All geometry is original/procedural: no ETS2/SCS assets. */
#include "gl3d.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* ---- minimal OpenGL 3.3 declarations (loaded via SDL_GL_GetProcAddress) ---- */
typedef unsigned int GLenum, GLuint, GLbitfield;
typedef int GLint, GLsizei;
typedef float GLfloat;
typedef char GLchar;
typedef unsigned char GLboolean;
#define GL_FALSE 0
#define GL_TRUE 1
#define GL_DEPTH_BUFFER_BIT 0x0100
#define GL_COLOR_BUFFER_BIT 0x4000
#define GL_TRIANGLES 0x0004
#define GL_DEPTH_TEST 0x0B71
#define GL_CULL_FACE 0x0B44
#define GL_BLEND 0x0BE2
#define GL_SRC_ALPHA 0x0302
#define GL_ONE_MINUS_SRC_ALPHA 0x0303
#define GL_FLOAT 0x1406
#define GL_UNSIGNED_BYTE 0x1401
#define GL_RGBA 0x1908
#define GL_RGB 0x1907
#define GL_DEPTH_COMPONENT 0x1902
#define GL_TEXTURE_2D 0x0DE1
#define GL_TEXTURE_MIN_FILTER 0x2801
#define GL_TEXTURE_MAG_FILTER 0x2800
#define GL_TEXTURE_WRAP_S 0x2802
#define GL_TEXTURE_WRAP_T 0x2803
#define GL_LINEAR 0x2601
#define GL_NEAREST 0x2600
#define GL_CLAMP_TO_EDGE 0x812F
#define GL_TEXTURE_COMPARE_MODE 0x884C
#define GL_COMPARE_REF_TO_TEXTURE 0x884E
#define GL_ARRAY_BUFFER 0x8892
#define GL_DYNAMIC_DRAW 0x88E8
#define GL_STATIC_DRAW 0x88E4
#define GL_FRAMEBUFFER 0x8D40
#define GL_COLOR_ATTACHMENT0 0x8CE0
#define GL_DEPTH_ATTACHMENT 0x8D00
#define GL_RENDERBUFFER 0x8D41
#define GL_DEPTH_COMPONENT24 0x81A6
#define GL_RGBA8 0x8058
#define GL_DEPTH_COMPONENT32F 0x8CAC
#define GL_FRAMEBUFFER_COMPLETE 0x8CD5
#define GL_VERTEX_SHADER 0x8B31
#define GL_FRAGMENT_SHADER 0x8B30
#define GL_COMPILE_STATUS 0x8B81
#define GL_LINK_STATUS 0x8B82
#define GL_INFO_LOG_LENGTH 0x8B84
#define GL_TEXTURE0 0x84C0
#define GL_VIEWPORT 0x0BA2
#define GL_RENDERER 0x1F01
#define GL_VERSION 0x1F02
#define GL_PACK_ALIGNMENT 0x0D05

typedef void (*PFN_glViewport)(GLint, GLint, GLsizei, GLsizei);
typedef void (*PFN_glClearColor)(GLfloat, GLfloat, GLfloat, GLfloat);
typedef void (*PFN_glClear)(GLbitfield);
typedef void (*PFN_glEnable)(GLenum);
typedef void (*PFN_glDisable)(GLenum);
typedef void (*PFN_glBlendFunc)(GLenum, GLenum);
typedef void (*PFN_glDepthMask)(GLboolean);
typedef GLuint (*PFN_glCreateShader)(GLenum);
typedef void (*PFN_glShaderSource)(GLuint, GLsizei, const GLchar *const *, const GLint *);
typedef void (*PFN_glCompileShader)(GLuint);
typedef void (*PFN_glGetShaderiv)(GLuint, GLenum, GLint *);
typedef void (*PFN_glGetShaderInfoLog)(GLuint, GLsizei, GLsizei *, GLchar *);
typedef GLuint (*PFN_glCreateProgram)(void);
typedef void (*PFN_glAttachShader)(GLuint, GLuint);
typedef void (*PFN_glLinkProgram)(GLuint);
typedef void (*PFN_glGetProgramiv)(GLuint, GLenum, GLint *);
typedef void (*PFN_glGetProgramInfoLog)(GLuint, GLsizei, GLsizei *, GLchar *);
typedef void (*PFN_glUseProgram)(GLuint);
typedef void (*PFN_glDeleteShader)(GLuint);
typedef GLint (*PFN_glGetUniformLocation)(GLuint, const GLchar *);
typedef void (*PFN_glUniform1i)(GLint, GLint);
typedef void (*PFN_glUniform1f)(GLint, GLfloat);
typedef void (*PFN_glUniform3f)(GLint, GLfloat, GLfloat, GLfloat);
typedef void (*PFN_glUniformMatrix4fv)(GLint, GLsizei, GLboolean, const GLfloat *);
typedef void (*PFN_glGenVertexArrays)(GLsizei, GLuint *);
typedef void (*PFN_glBindVertexArray)(GLuint);
typedef void (*PFN_glGenBuffers)(GLsizei, GLuint *);
typedef void (*PFN_glBindBuffer)(GLenum, GLuint);
typedef void (*PFN_glBufferData)(GLenum, long, const void *, GLenum);
typedef void (*PFN_glEnableVertexAttribArray)(GLuint);
typedef void (*PFN_glVertexAttribPointer)(GLuint, GLint, GLenum, GLboolean, GLsizei, const void *);
typedef void (*PFN_glDrawArrays)(GLenum, GLint, GLsizei);
typedef void (*PFN_glGenTextures)(GLsizei, GLuint *);
typedef void (*PFN_glBindTexture)(GLenum, GLuint);
typedef void (*PFN_glTexImage2D)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *);
typedef void (*PFN_glTexParameteri)(GLenum, GLenum, GLint);
typedef void (*PFN_glActiveTexture)(GLenum);
typedef void (*PFN_glGenFramebuffers)(GLsizei, GLuint *);
typedef void (*PFN_glBindFramebuffer)(GLenum, GLuint);
typedef void (*PFN_glFramebufferTexture2D)(GLenum, GLenum, GLenum, GLuint, GLint);
typedef GLenum (*PFN_glCheckFramebufferStatus)(GLenum);
typedef void (*PFN_glReadPixels)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *);
typedef void (*PFN_glPixelStorei)(GLenum, GLint);
typedef const unsigned char *(*PFN_glGetString)(GLenum);
typedef void (*PFN_glDeleteTextures)(GLsizei, const GLuint *);
typedef void (*PFN_glDeleteFramebuffers)(GLsizei, const GLuint *);

#define GLFN(name) static PFN_##name name
GLFN(glViewport); GLFN(glClearColor); GLFN(glClear); GLFN(glEnable);
GLFN(glDisable); GLFN(glBlendFunc); GLFN(glDepthMask); GLFN(glCreateShader);
GLFN(glShaderSource); GLFN(glCompileShader); GLFN(glGetShaderiv);
GLFN(glGetShaderInfoLog); GLFN(glCreateProgram); GLFN(glAttachShader);
GLFN(glLinkProgram); GLFN(glGetProgramiv); GLFN(glGetProgramInfoLog);
GLFN(glUseProgram); GLFN(glDeleteShader); GLFN(glGetUniformLocation);
GLFN(glUniform1i); GLFN(glUniform1f); GLFN(glUniform3f);
GLFN(glUniformMatrix4fv); GLFN(glGenVertexArrays); GLFN(glBindVertexArray);
GLFN(glGenBuffers); GLFN(glBindBuffer); GLFN(glBufferData);
GLFN(glEnableVertexAttribArray); GLFN(glVertexAttribPointer);
GLFN(glDrawArrays); GLFN(glGenTextures); GLFN(glBindTexture);
GLFN(glTexImage2D); GLFN(glTexParameteri); GLFN(glActiveTexture);
GLFN(glGenFramebuffers); GLFN(glBindFramebuffer);
GLFN(glFramebufferTexture2D); GLFN(glCheckFramebufferStatus);
GLFN(glReadPixels); GLFN(glPixelStorei); GLFN(glGetString);
GLFN(glDeleteTextures); GLFN(glDeleteFramebuffers);

static bool load_gl(void)
{
#define LOAD(n) do { n = (PFN_##n)SDL_GL_GetProcAddress(#n); if (!n) { \
    fprintf(stderr, "GL: missing %s\n", #n); return false; } } while (0)
    LOAD(glViewport); LOAD(glClearColor); LOAD(glClear); LOAD(glEnable);
    LOAD(glDisable); LOAD(glBlendFunc); LOAD(glDepthMask); LOAD(glCreateShader);
    LOAD(glShaderSource); LOAD(glCompileShader); LOAD(glGetShaderiv);
    LOAD(glGetShaderInfoLog); LOAD(glCreateProgram); LOAD(glAttachShader);
    LOAD(glLinkProgram); LOAD(glGetProgramiv); LOAD(glGetProgramInfoLog);
    LOAD(glUseProgram); LOAD(glDeleteShader); LOAD(glGetUniformLocation);
    LOAD(glUniform1i); LOAD(glUniform1f); LOAD(glUniform3f);
    LOAD(glUniformMatrix4fv); LOAD(glGenVertexArrays); LOAD(glBindVertexArray);
    LOAD(glGenBuffers); LOAD(glBindBuffer); LOAD(glBufferData);
    LOAD(glEnableVertexAttribArray); LOAD(glVertexAttribPointer);
    LOAD(glDrawArrays); LOAD(glGenTextures); LOAD(glBindTexture);
    LOAD(glTexImage2D); LOAD(glTexParameteri); LOAD(glActiveTexture);
    LOAD(glGenFramebuffers); LOAD(glBindFramebuffer);
    LOAD(glFramebufferTexture2D); LOAD(glCheckFramebufferStatus);
    LOAD(glReadPixels); LOAD(glPixelStorei); LOAD(glGetString);
    LOAD(glDeleteTextures); LOAD(glDeleteFramebuffers);
#undef LOAD
    return true;
}

/* ---- math ---- */
typedef struct { float m[16]; } Mat4;
static Mat4 mat_identity(void) { Mat4 r = {{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1}}; return r; }
static Mat4 mat_mul(Mat4 a, Mat4 b)
{
    Mat4 r;
    for (int c = 0; c < 4; c++)
        for (int row = 0; row < 4; row++) {
            float s = 0;
            for (int k = 0; k < 4; k++) s += a.m[k * 4 + row] * b.m[c * 4 + k];
            r.m[c * 4 + row] = s;
        }
    return r;
}
static Mat4 mat_persp(float fov, float aspect, float zn, float zf)
{
    float f = 1.0f / tanf(fov * 0.5f);
    Mat4 r = {{f/aspect,0,0,0, 0,f,0,0, 0,0,(zf+zn)/(zn-zf),-1, 0,0,2*zf*zn/(zn-zf),0}};
    return r;
}
static Mat4 mat_ortho(float l, float rgt, float b, float t, float zn, float zf)
{
    Mat4 r = mat_identity();
    r.m[0] = 2/(rgt-l); r.m[5] = 2/(t-b); r.m[10] = -2/(zf-zn);
    r.m[12] = -(rgt+l)/(rgt-l); r.m[13] = -(t+b)/(t-b); r.m[14] = -(zf+zn)/(zf-zn);
    return r;
}
typedef struct { float x, y, z; } V3;
static V3 v3(float x, float y, float z) { return (V3){x, y, z}; }
static V3 vsub(V3 a, V3 b) { return v3(a.x-b.x, a.y-b.y, a.z-b.z); }
static V3 vcross(V3 a, V3 b) { return v3(a.y*b.z-a.z*b.y, a.z*b.x-a.x*b.z, a.x*b.y-a.y*b.x); }
static float vlen(V3 a) { return sqrtf(a.x*a.x + a.y*a.y + a.z*a.z); }
static V3 vnorm(V3 a) { float l = vlen(a); return l < 1e-8f ? v3(0,1,0) : v3(a.x/l, a.y/l, a.z/l); }
static Mat4 mat_look(V3 eye, V3 at, V3 up)
{
    V3 f = vnorm(vsub(at, eye));
    V3 s = vnorm(vcross(f, up));
    V3 u = vcross(s, f);
    Mat4 r = mat_identity();
    r.m[0]=s.x; r.m[4]=s.y; r.m[8]=s.z;
    r.m[1]=u.x; r.m[5]=u.y; r.m[9]=u.z;
    r.m[2]=-f.x; r.m[6]=-f.y; r.m[10]=-f.z;
    r.m[12]=-(s.x*eye.x+s.y*eye.y+s.z*eye.z);
    r.m[13]=-(u.x*eye.x+u.y*eye.y+u.z*eye.z);
    r.m[14]=(f.x*eye.x+f.y*eye.y+f.z*eye.z);
    return r;
}

/* ---- mesh builder: pos3 normal3 color4(emissive in a) ---- */
typedef struct { float *v; int count, cap; } Mesh;
static void mesh_push(Mesh *m, V3 p, V3 n, float r, float g, float b, float e)
{
    if (m->count + 10 > m->cap) {
        int cap = m->cap ? m->cap * 2 : 65536;
        float *nv = realloc(m->v, (size_t)cap * sizeof(float));
        if (!nv) return;
        m->v = nv; m->cap = cap;
    }
    float *d = m->v + m->count;
    d[0]=p.x; d[1]=p.y; d[2]=p.z; d[3]=n.x; d[4]=n.y; d[5]=n.z;
    d[6]=r; d[7]=g; d[8]=b; d[9]=e;
    m->count += 10;
}
static void mesh_tri(Mesh *m, V3 a, V3 b, V3 c, float r, float g, float bl, float e)
{
    V3 n = vnorm(vcross(vsub(b, a), vsub(c, a)));
    mesh_push(m, a, n, r, g, bl, e);
    mesh_push(m, b, n, r, g, bl, e);
    mesh_push(m, c, n, r, g, bl, e);
}
static void mesh_quad(Mesh *m, V3 a, V3 b, V3 c, V3 d, float r, float g, float bl, float e)
{
    mesh_tri(m, a, b, c, r, g, bl, e);
    mesh_tri(m, a, c, d, r, g, bl, e);
}
/* transform helper: yaw around Y then pitch around X then roll around Z */
static V3 xform(V3 p, V3 c, float yaw, float pitch, float roll)
{
    float cy=cosf(yaw), sy=sinf(yaw), cp=cosf(pitch), sp=sinf(pitch), cr=cosf(roll), sr=sinf(roll);
    V3 a = v3(p.x*cy + p.z*sy, p.y, -p.x*sy + p.z*cy);
    V3 b = v3(a.x, a.y*cp - a.z*sp, a.y*sp + a.z*cp);
    V3 d = v3(b.x*cr - b.y*sr, b.x*sr + b.y*cr, b.z);
    return v3(d.x + c.x, d.y + c.y, d.z + c.z);
}
static void mesh_box(Mesh *m, V3 c, V3 s, float yaw, float pitch, float roll,
                     float r, float g, float b, float e)
{
    float x=s.x/2, y=s.y/2, z=s.z/2;
    V3 p[8] = { {-x,-y,-z},{x,-y,-z},{x,y,-z},{-x,y,-z},
                {-x,-y,z},{x,-y,z},{x,y,z},{-x,y,z} };
    for (int i = 0; i < 8; i++) p[i] = xform(p[i], c, yaw, pitch, roll);
    static const int f[12][3] = {{0,1,2},{0,2,3},{5,4,7},{5,7,6},{4,0,3},{4,3,7},
                                 {1,5,6},{1,6,2},{3,2,6},{3,6,7},{4,5,1},{4,1,0}};
    for (int i = 0; i < 12; i++)
        mesh_tri(m, p[f[i][0]], p[f[i][1]], p[f[i][2]], r, g, b, e);
}
static void mesh_cyl(Mesh *m, V3 c, float radius, float len, int seg,
                     float yaw, float pitch, float roll,
                     float r, float g, float b, float e)
{
    /* axis along local X */
    for (int i = 0; i < seg; i++) {
        float a0 = (float)(2*M_PI*i/seg), a1 = (float)(2*M_PI*(i+1)/seg);
        V3 p00=v3(-len/2, cosf(a0)*radius, sinf(a0)*radius);
        V3 p01=v3(-len/2, cosf(a1)*radius, sinf(a1)*radius);
        V3 p10=v3( len/2, cosf(a0)*radius, sinf(a0)*radius);
        V3 p11=v3( len/2, cosf(a1)*radius, sinf(a1)*radius);
        mesh_quad(m, xform(p00,c,yaw,pitch,roll), xform(p10,c,yaw,pitch,roll),
                  xform(p11,c,yaw,pitch,roll), xform(p01,c,yaw,pitch,roll), r,g,b,e);
        mesh_tri(m, xform(v3(-len/2,0,0),c,yaw,pitch,roll),
                 xform(p01,c,yaw,pitch,roll), xform(p00,c,yaw,pitch,roll), r,g,b,e);
        mesh_tri(m, xform(v3(len/2,0,0),c,yaw,pitch,roll),
                 xform(p10,c,yaw,pitch,roll), xform(p11,c,yaw,pitch,roll), r,g,b,e);
    }
}
static void mesh_cone(Mesh *m, V3 c, float radius, float height, int seg,
                      float r, float g, float b, float e)
{
    V3 apex = v3(c.x, c.y + height, c.z);
    for (int i = 0; i < seg; i++) {
        float a0=(float)(2*M_PI*i/seg), a1=(float)(2*M_PI*(i+1)/seg);
        V3 p0=v3(c.x+cosf(a0)*radius, c.y, c.z+sinf(a0)*radius);
        V3 p1=v3(c.x+cosf(a1)*radius, c.y, c.z+sinf(a1)*radius);
        mesh_tri(m, p0, p1, apex, r, g, b, e);
    }
}

/* ---- shaders ---- */
static const char *kVert =
    "#version 330 core\n"
    "layout(location=0) in vec3 pos;\n"
    "layout(location=1) in vec3 normal;\n"
    "layout(location=2) in vec4 color;\n"
    "uniform mat4 mvp;\n"
    "uniform mat4 light_mvp;\n"
    "out vec3 v_pos; out vec3 v_n; out vec4 v_c; out vec4 v_shadow;\n"
    "void main(){ v_pos=pos; v_n=normal; v_c=color;\n"
    "  v_shadow=light_mvp*vec4(pos,1.0);\n"
    "  gl_Position=mvp*vec4(pos,1.0); }\n";
static const char *kFrag =
    "#version 330 core\n"
    "in vec3 v_pos; in vec3 v_n; in vec4 v_c; in vec4 v_shadow;\n"
    "uniform vec3 cam_pos; uniform vec3 sun_dir;\n"
    "uniform float fog_density; uniform vec3 fog_color;\n"
    "uniform sampler2D shadow_map; uniform int use_shadow;\n"
    "uniform float time_s;\n"
    "out vec4 frag;\n"
    "float shadow_factor(){\n"
    "  if(use_shadow==0) return 1.0;\n"
    "  vec3 p=v_shadow.xyz/v_shadow.w*0.5+0.5;\n"
    "  if(p.z>1.0||p.x<0.0||p.x>1.0||p.y<0.0||p.y>1.0) return 1.0;\n"
    "  float cur=p.z-0.0015; float s=0.0;\n"
    "  for(int x=-1;x<=1;x++) for(int y=-1;y<=1;y++){\n"
    "    float d=texture(shadow_map,p.xy+vec2(x,y)/2048.0).r;\n"
    "    s += cur>d ? 0.0 : 1.0; }\n"
    "  return s/9.0; }\n"
    "void main(){\n"
    "  vec3 n=normalize(v_n);\n"
    "  vec3 view=normalize(cam_pos-v_pos);\n"
    "  float diff=max(dot(n,sun_dir),0.0);\n"
    "  float hemi=0.5+0.5*n.y;\n"
    "  vec3 ambient=mix(vec3(0.30,0.31,0.35),vec3(0.62,0.68,0.78),hemi);\n"
    "  float sh=shadow_factor();\n"
    "  vec3 col=v_c.rgb*(ambient+vec3(1.05,0.98,0.88)*diff*sh);\n"
    "  vec3 hv=normalize(view+sun_dir);\n"
    "  col+=vec3(0.35)*pow(max(dot(n,hv),0.0),48.0)*sh;\n"
    "  col+=v_c.rgb*v_c.a*2.2;\n"
    "  float dist=length(cam_pos-v_pos);\n"
    "  float f=1.0-exp(-fog_density*fog_density*dist*dist);\n"
    "  col=mix(col,fog_color,clamp(f,0.0,1.0));\n"
    "  col=col/(col+0.72)*1.45;\n"
    "  frag=vec4(pow(col,vec3(0.85)),1.0); }\n";
static const char *kDepthVert =
    "#version 330 core\n"
    "layout(location=0) in vec3 pos;\n"
    "uniform mat4 mvp;\n"
    "void main(){ gl_Position=mvp*vec4(pos,1.0); }\n";
static const char *kDepthFrag =
    "#version 330 core\nout vec4 frag;\nvoid main(){ frag=vec4(1.0); }\n";
static const char *kSkyVert =
    "#version 330 core\n"
    "layout(location=0) in vec2 p;\n"
    "out vec2 v_uv;\n"
    "void main(){ v_uv=p*0.5+0.5; gl_Position=vec4(p,0.999,1.0); }\n";
static const char *kSkyFrag =
    "#version 330 core\n"
    "in vec2 v_uv; uniform float pitch; out vec4 frag;\n"
    "void main(){\n"
    "  float t=clamp(v_uv.y+pitch*0.35,0.0,1.0);\n"
    "  vec3 horizon=vec3(0.78,0.82,0.88);\n"
    "  vec3 zenith=vec3(0.20,0.38,0.66);\n"
    "  vec3 col=mix(horizon,zenith,pow(t,0.75));\n"
    "  frag=vec4(col,1.0); }\n";

static SDL_GLContext g_ctx = NULL;
static SDL_Window *g_window = NULL;
static GLuint g_prog, g_depth_prog, g_sky_prog, g_vao, g_vbo;
static GLuint g_fbo, g_color_tex, g_depth_tex, g_shadow_fbo, g_shadow_tex;
static int g_fbo_w, g_fbo_h;
static char g_renderer[256] = "OpenGL (non inizializzato)";

static bool g_es = false;
void gl3d_set_es(bool es) { g_es = es; }
static GLuint compile_shader(GLenum type, const char *src)
{
    GLuint s = glCreateShader(type);
    char es_src[8192];
    if (g_es) {
        const char *body = strchr(src, '\n');
        snprintf(es_src, sizeof(es_src),
                 "#version 300 es\nprecision highp float;\n%s", body ? body + 1 : src);
        src = es_src;
    }
    glShaderSource(s, 1, &src, NULL);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[2048]; GLsizei n = 0;
        glGetShaderInfoLog(s, sizeof(log), &n, log);
        fprintf(stderr, "GL shader error: %s\n", log);
    }
    return s;
}
static GLuint make_program(const char *vs, const char *fs)
{
    GLuint v = compile_shader(GL_VERTEX_SHADER, vs);
    GLuint f = compile_shader(GL_FRAGMENT_SHADER, fs);
    GLuint p = glCreateProgram();
    glAttachShader(p, v); glAttachShader(p, f);
    glLinkProgram(p);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[2048]; GLsizei n = 0;
        glGetProgramInfoLog(p, sizeof(log), &n, log);
        fprintf(stderr, "GL link error: %s\n", log);
    }
    glDeleteShader(v); glDeleteShader(f);
    return p;
}

bool gl3d_init(SDL_Window *window)
{
    g_ctx = SDL_GL_CreateContext(window);
    if (!g_ctx) {
        fprintf(stderr, "SDL_GL_CreateContext: %s\n", SDL_GetError());
        return false;
    }
    g_window = window;
    SDL_GL_MakeCurrent(window, g_ctx);
    if (!load_gl()) return false;
    const unsigned char *ren = glGetString(GL_RENDERER);
    const unsigned char *ver = glGetString(GL_VERSION);
    snprintf(g_renderer, sizeof(g_renderer), "OpenGL 3.3 core - %s (%s)",
             ren ? (const char *)ren : "?", ver ? (const char *)ver : "?");
    g_prog = make_program(kVert, kFrag);
    g_depth_prog = make_program(kDepthVert, kDepthFrag);
    g_sky_prog = make_program(kSkyVert, kSkyFrag);
    glGenVertexArrays(1, &g_vao);
    glGenBuffers(1, &g_vbo);
    glBindVertexArray(g_vao);
    glBindBuffer(GL_ARRAY_BUFFER, g_vbo);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 40, (void *)0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 40, (void *)12);
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, 40, (void *)24);
    /* shadow map */
    glGenTextures(1, &g_shadow_tex);
    glBindTexture(GL_TEXTURE_2D, g_shadow_tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT32F, 2048, 2048, 0,
                 GL_DEPTH_COMPONENT, GL_FLOAT, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glGenFramebuffers(1, &g_shadow_fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, g_shadow_fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D,
                           g_shadow_tex, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    return true;
}
void gl3d_shutdown(void)
{
    if (g_ctx) SDL_GL_DestroyContext(g_ctx);
    g_ctx = NULL;
}
const char *gl3d_renderer_name(void) { return g_renderer; }

static bool ensure_fbo(int w, int h)
{
    if (g_fbo && g_fbo_w == w && g_fbo_h == h) return true;
    if (g_fbo) {
        glDeleteFramebuffers(1, &g_fbo);
        glDeleteTextures(1, &g_color_tex);
        glDeleteTextures(1, &g_depth_tex);
    }
    glGenTextures(1, &g_color_tex);
    glBindTexture(GL_TEXTURE_2D, g_color_tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glGenTextures(1, &g_depth_tex);
    glBindTexture(GL_TEXTURE_2D, g_depth_tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, w, h, 0,
                 GL_DEPTH_COMPONENT, 0x1405 /* GL_UNSIGNED_INT */, NULL);
    glGenFramebuffers(1, &g_fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, g_fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_color_tex, 0);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, g_depth_tex, 0);
    bool ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    g_fbo_w = w; g_fbo_h = h;
    return ok;
}

static void upload_mesh(Mesh *m)
{
    glBindVertexArray(g_vao);
    glBindBuffer(GL_ARRAY_BUFFER, g_vbo);
    glBufferData(GL_ARRAY_BUFFER, (long)m->count * (long)sizeof(float), m->v, GL_DYNAMIC_DRAW);
}

static SDL_Surface *readback(int w, int h)
{
    SDL_Surface *s = SDL_CreateSurface(w, h, SDL_PIXELFORMAT_RGBA32);
    if (!s) return NULL;
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    /* GL rows are bottom-up: read into temp then flip */
    unsigned char *tmp = malloc((size_t)w * h * 4);
    if (!tmp) { SDL_DestroySurface(s); return NULL; }
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, tmp);
    unsigned char *dst = (unsigned char *)s->pixels;
    for (int y = 0; y < h; y++)
        memcpy(dst + (size_t)y * s->pitch, tmp + (size_t)(h - 1 - y) * w * 4, (size_t)w * 4);
    free(tmp);
    return s;
}

static void draw_scene(Mesh *m, int w, int h, Mat4 vp, V3 eye, float sky_pitch,
                       bool shadows, bool fog, float time_s, V3 focus)
{
    V3 sun = vnorm(v3(0.55f, 0.85f, 0.35f));
    Mat4 light_vp = mat_identity();
    upload_mesh(m);
    if (shadows) {
        V3 light_eye = v3(focus.x + sun.x * 60, focus.y + sun.y * 60, focus.z + sun.z * 60);
        light_vp = mat_mul(mat_ortho(-34, 34, -34, 34, 1, 140),
                           mat_look(light_eye, focus, v3(0, 1, 0)));
        glBindFramebuffer(GL_FRAMEBUFFER, g_shadow_fbo);
        glViewport(0, 0, 2048, 2048);
        glClear(GL_DEPTH_BUFFER_BIT);
        glEnable(GL_DEPTH_TEST);
        glUseProgram(g_depth_prog);
        glUniformMatrix4fv(glGetUniformLocation(g_depth_prog, "mvp"), 1, GL_FALSE, light_vp.m);
        glBindVertexArray(g_vao);
        glDrawArrays(GL_TRIANGLES, 0, m->count / 10);
    }
    if (!ensure_fbo(w, h)) return;
    glBindFramebuffer(GL_FRAMEBUFFER, g_fbo);
    glViewport(0, 0, w, h);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glUseProgram(g_sky_prog);
    glUniform1f(glGetUniformLocation(g_sky_prog, "pitch"), sky_pitch);
    /* fullscreen triangle through the mesh VBO layout: use a tiny upload */
    {
        float tri[30] = { -1,-1,0, 0,0,1, 0,0,0,0,
                           3,-1,0, 0,0,1, 0,0,0,0,
                          -1, 3,0, 0,0,1, 0,0,0,0 };
        glBindBuffer(GL_ARRAY_BUFFER, g_vbo);
        glBufferData(GL_ARRAY_BUFFER, sizeof(tri), tri, GL_DYNAMIC_DRAW);
        glBindVertexArray(g_vao);
        glDrawArrays(GL_TRIANGLES, 0, 3);
    }
    upload_mesh(m);
    glDepthMask(GL_TRUE);
    glEnable(GL_DEPTH_TEST);
    glClear(GL_DEPTH_BUFFER_BIT);
    glUseProgram(g_prog);
    glUniformMatrix4fv(glGetUniformLocation(g_prog, "mvp"), 1, GL_FALSE, vp.m);
    glUniformMatrix4fv(glGetUniformLocation(g_prog, "light_mvp"), 1, GL_FALSE, light_vp.m);
    glUniform3f(glGetUniformLocation(g_prog, "cam_pos"), eye.x, eye.y, eye.z);
    glUniform3f(glGetUniformLocation(g_prog, "sun_dir"), sun.x, sun.y, sun.z);
    glUniform1f(glGetUniformLocation(g_prog, "fog_density"), fog ? 0.006f : 0.0f);
    glUniform3f(glGetUniformLocation(g_prog, "fog_color"), 0.72f, 0.78f, 0.85f);
    glUniform1i(glGetUniformLocation(g_prog, "use_shadow"), shadows ? 1 : 0);
    glUniform1f(glGetUniformLocation(g_prog, "time_s"), time_s);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, g_shadow_tex);
    glUniform1i(glGetUniformLocation(g_prog, "shadow_map"), 0);
    glBindVertexArray(g_vao);
    glDrawArrays(GL_TRIANGLES, 0, m->count / 10);
    glBindFramebuffer(GL_FRAMEBUFFER, g_fbo);
}

/* ---- procedural truck (original design, no SCS assets) ---- */
static void build_wheel(Mesh *m, V3 c, float steer, float rot, float yaw)
{
    /* tire + hub + spokes, axis X, steering yaw, rolling rot */
    mesh_cyl(m, c, 0.52f, 0.38f, 24, yaw + steer, 0, rot, 0.05f, 0.05f, 0.06f, 0);
    mesh_cyl(m, c, 0.30f, 0.40f, 18, yaw + steer, 0, rot, 0.55f, 0.57f, 0.60f, 0);
    mesh_cyl(m, c, 0.12f, 0.43f, 12, yaw + steer, 0, rot, 0.25f, 0.26f, 0.28f, 0);
    for (int i = 0; i < 6; i++) {
        float a = rot + i * (float)M_PI / 3.0f;
        V3 lug = xform(v3(0.21f, cosf(a) * 0.20f, sinf(a) * 0.20f), c, yaw + steer, 0, 0);
        mesh_box(m, lug, v3(0.05f, 0.07f, 0.07f), yaw + steer, 0, 0, 0.15f, 0.15f, 0.16f, 0);
        V3 lug2 = xform(v3(-0.21f, cosf(a) * 0.20f, sinf(a) * 0.20f), c, yaw + steer, 0, 0);
        mesh_box(m, lug2, v3(0.05f, 0.07f, 0.07f), yaw + steer, 0, 0, 0.15f, 0.15f, 0.16f, 0);
    }
}

static void build_truck(Mesh *m, const SceneParams *s)
{
    float yaw = s->truck_yaw;
    V3 base = v3(s->truck_x, 0, s->truck_z);
    float cr = s->cab_color[0], cg = s->cab_color[1], cb = s->cab_color[2];
    float tr = s->trailer_color[0], tg = s->trailer_color[1], tb = s->trailer_color[2];
#define L(px, py, pz) xform(v3(px, py, pz), base, yaw, 0, 0)
#define BOX(px, py, pz, sx, sy, sz, r, g, b, e) \
    mesh_box(m, L(px, py, pz), v3(sx, sy, sz), yaw, 0, 0, r, g, b, e)
    /* chassis + tanks + fifth wheel */
    BOX(-0.45f, 0.85f, 0.4f, 0.18f, 0.35f, 7.2f, 0.10f, 0.10f, 0.11f, 0);
    BOX( 0.45f, 0.85f, 0.4f, 0.18f, 0.35f, 7.2f, 0.10f, 0.10f, 0.11f, 0);
    mesh_cyl(m, L(-0.95f, 0.75f, 1.6f), 0.34f, 1.5f, 18, yaw + (float)M_PI/2, 0, 0,
             0.62f, 0.64f, 0.67f, 0);
    mesh_cyl(m, L(0.95f, 0.75f, 1.6f), 0.34f, 1.5f, 18, yaw + (float)M_PI/2, 0, 0,
             0.62f, 0.64f, 0.67f, 0);
    BOX(0, 1.12f, -0.4f, 1.5f, 0.14f, 1.6f, 0.16f, 0.16f, 0.17f, 0);
    /* cab: lower, upper, sloped windshield, roof, grille, bumper */
    BOX(0, 1.15f, 3.05f, 2.48f, 1.15f, 2.15f, cr, cg, cb, 0);
    BOX(0, 2.45f, 2.95f, 2.42f, 1.55f, 1.95f, cr, cg, cb, 0);
    mesh_box(m, L(0, 2.72f, 3.98f), v3(2.16f, 1.15f, 0.10f), yaw, -0.32f, 0,
             0.08f, 0.13f, 0.20f, 0.25f);
    BOX(-1.22f, 2.62f, 3.25f, 0.06f, 0.85f, 1.15f, 0.08f, 0.13f, 0.20f, 0.2f);
    BOX( 1.22f, 2.62f, 3.25f, 0.06f, 0.85f, 1.15f, 0.08f, 0.13f, 0.20f, 0.2f);
    BOX(0, 3.32f, 2.95f, 2.46f, 0.18f, 2.0f, cr*0.85f, cg*0.85f, cb*0.85f, 0);
    BOX(0, 1.18f, 4.16f, 1.85f, 0.85f, 0.10f, 0.12f, 0.12f, 0.13f, 0);
    for (int i = 0; i < 4; i++)
        BOX(0, 0.92f + i * 0.19f, 4.22f, 1.7f, 0.07f, 0.04f, 0.55f, 0.57f, 0.60f, 0);
    BOX(0, 0.48f, 4.18f, 2.52f, 0.42f, 0.28f, 0.14f, 0.14f, 0.15f, 0);
    float hl = s->headlights ? 1.6f : 0.35f;
    BOX(-0.88f, 1.05f, 4.20f, 0.52f, 0.30f, 0.08f, 1.0f, 0.95f, 0.80f, hl);
    BOX( 0.88f, 1.05f, 4.20f, 0.52f, 0.30f, 0.08f, 1.0f, 0.95f, 0.80f, hl);
    BOX(-0.88f, 0.72f, 4.20f, 0.52f, 0.14f, 0.08f, 1.0f, 0.55f, 0.10f, 0.5f);
    BOX( 0.88f, 0.72f, 4.20f, 0.52f, 0.14f, 0.08f, 1.0f, 0.55f, 0.10f, 0.5f);
    /* mirrors, steps, sun visor, stripe */
    BOX(-1.42f, 2.75f, 3.85f, 0.10f, 0.55f, 0.28f, 0.08f, 0.08f, 0.09f, 0);
    BOX( 1.42f, 2.75f, 3.85f, 0.10f, 0.55f, 0.28f, 0.08f, 0.08f, 0.09f, 0);
    BOX(-1.18f, 0.62f, 3.55f, 0.42f, 0.10f, 0.85f, 0.30f, 0.31f, 0.33f, 0);
    BOX( 1.18f, 0.62f, 3.55f, 0.42f, 0.10f, 0.85f, 0.30f, 0.31f, 0.33f, 0);
    BOX(-1.18f, 0.30f, 3.55f, 0.42f, 0.10f, 0.85f, 0.30f, 0.31f, 0.33f, 0);
    BOX( 1.18f, 0.30f, 3.55f, 0.42f, 0.10f, 0.85f, 0.30f, 0.31f, 0.33f, 0);
    mesh_box(m, L(0, 3.38f, 4.05f), v3(2.3f, 0.08f, 0.55f), yaw, 0.25f, 0,
             cr*0.8f, cg*0.8f, cb*0.8f, 0);
    BOX(-1.25f, 1.85f, 3.0f, 0.04f, 0.28f, 1.9f, 0.92f, 0.92f, 0.94f, 0);
    BOX( 1.25f, 1.85f, 3.0f, 0.04f, 0.28f, 1.9f, 0.92f, 0.92f, 0.94f, 0);
    if (s->spoiler)
        mesh_box(m, L(0, 3.85f, 2.55f), v3(2.35f, 0.10f, 1.15f), yaw, -0.42f, 0,
                 cr*0.9f, cg*0.9f, cb*0.9f, 0);
    if (s->bullbar) {
        BOX(0, 0.85f, 4.55f, 2.2f, 0.12f, 0.12f, 0.65f, 0.67f, 0.70f, 0);
        BOX(0, 1.35f, 4.55f, 2.2f, 0.12f, 0.12f, 0.65f, 0.67f, 0.70f, 0);
        BOX(-1.0f, 1.1f, 4.55f, 0.12f, 0.85f, 0.12f, 0.65f, 0.67f, 0.70f, 0);
        BOX( 1.0f, 1.1f, 4.55f, 0.12f, 0.85f, 0.12f, 0.65f, 0.67f, 0.70f, 0);
        BOX( 0.0f, 1.1f, 4.55f, 0.12f, 0.85f, 0.12f, 0.65f, 0.67f, 0.70f, 0);
    }
    if (s->roof_lights)
        for (int i = 0; i < 5; i++)
            BOX(-0.8f + i * 0.4f, 3.52f, 3.85f, 0.22f, 0.18f, 0.18f,
                1.0f, 0.85f, 0.55f, s->headlights ? 1.8f : 0.4f);
    if (s->side_skirts) {
        BOX(-1.22f, 0.55f, 0.2f, 0.08f, 0.75f, 3.4f, cr*0.85f, cg*0.85f, cb*0.85f, 0);
        BOX( 1.22f, 0.55f, 0.2f, 0.08f, 0.75f, 3.4f, cr*0.85f, cg*0.85f, cb*0.85f, 0);
    }
    if (s->exhaust_stack)
        mesh_cyl(m, L(1.18f, 2.3f, 1.85f), 0.11f, 3.4f, 12, yaw, 0, (float)M_PI/2,
                 0.60f, 0.62f, 0.65f, 0);
    /* trailer variants */
    if (s->trailer_type == 1) { /* tanker */
        mesh_cyl(m, L(0, 2.05f, -4.6f), 1.18f, 8.6f, 28, yaw + (float)M_PI/2, 0, 0,
                 tr, tg, tb, 0);
        BOX(0, 3.30f, -4.6f, 0.8f, 0.22f, 6.5f, 0.35f, 0.36f, 0.38f, 0);
        for (int i = 0; i < 4; i++)
            mesh_cyl(m, L(0, 2.05f, -1.6f - i * 2.0f), 1.21f, 0.16f, 28,
                     yaw + (float)M_PI/2, 0, 0, cr, cg, cb, 0);
    } else if (s->trailer_type == 2) { /* flatbed + crates */
        BOX(0, 1.35f, -4.6f, 2.55f, 0.22f, 9.2f, 0.22f, 0.22f, 0.24f, 0);
        for (int i = 0; i < 3; i++) {
            BOX(-0.6f, 2.15f, -2.2f - i * 2.4f, 1.1f, 1.4f, 2.0f,
                0.55f, 0.42f, 0.28f, 0);
            BOX(0.62f, 2.0f, -2.2f - i * 2.4f, 1.05f, 1.1f, 1.9f,
                0.35f, 0.45f, 0.55f, 0);
        }
        BOX(0, 2.2f, -0.25f, 2.55f, 1.9f, 0.12f, 0.30f, 0.31f, 0.33f, 0);
    } else { /* box / curtain */
        BOX(0, 2.55f, -4.6f, 2.58f, 2.75f, 9.2f, tr, tg, tb, 0);
        BOX(0, 3.98f, -4.6f, 2.62f, 0.14f, 9.25f, 0.85f, 0.86f, 0.88f, 0);
        BOX(-1.31f, 2.9f, -4.6f, 0.04f, 0.55f, 8.6f, cr, cg, cb, 0);
        BOX( 1.31f, 2.9f, -4.6f, 0.04f, 0.55f, 8.6f, cr, cg, cb, 0);
        if (s->trailer_type == 3)
            for (int i = 0; i < 12; i++) {
                BOX(-1.31f, 2.55f, -0.6f - i * 0.72f, 0.05f, 2.6f, 0.10f,
                    tr*0.82f, tg*0.82f, tb*0.82f, 0);
                BOX( 1.31f, 2.55f, -0.6f - i * 0.72f, 0.05f, 2.6f, 0.10f,
                    tr*0.82f, tg*0.82f, tb*0.82f, 0);
            }
        BOX(0, 2.55f, -9.24f, 2.4f, 2.6f, 0.08f, tr*0.92f, tg*0.92f, tb*0.92f, 0);
        BOX(0, 2.55f, -9.30f, 0.08f, 2.6f, 0.05f, 0.25f, 0.25f, 0.27f, 0);
    }
    BOX(0, 0.95f, -4.6f, 2.2f, 0.30f, 8.8f, 0.12f, 0.12f, 0.13f, 0);
    BOX(-0.95f, 0.85f, -9.25f, 0.45f, 0.28f, 0.08f, 0.85f, 0.08f, 0.06f, 0.8f);
    BOX( 0.95f, 0.85f, -9.25f, 0.45f, 0.28f, 0.08f, 0.85f, 0.08f, 0.06f, 0.8f);
    BOX(-1.05f, 0.45f, -0.9f, 0.12f, 0.9f, 0.12f, 0.30f, 0.31f, 0.33f, 0);
    BOX( 1.05f, 0.45f, -0.9f, 0.12f, 0.9f, 0.12f, 0.30f, 0.31f, 0.33f, 0);
    /* wheels: steer front, drive, trailer tandem */
    build_wheel(m, L(-1.08f, 0.52f, 3.15f), s->steer, s->wheel_rot, yaw);
    build_wheel(m, L( 1.08f, 0.52f, 3.15f), s->steer, s->wheel_rot, yaw);
    build_wheel(m, L(-1.08f, 0.52f, 0.15f), 0, s->wheel_rot, yaw);
    build_wheel(m, L( 1.08f, 0.52f, 0.15f), 0, s->wheel_rot, yaw);
    build_wheel(m, L(-1.08f, 0.52f, -6.9f), 0, s->wheel_rot, yaw);
    build_wheel(m, L( 1.08f, 0.52f, -6.9f), 0, s->wheel_rot, yaw);
    build_wheel(m, L(-1.08f, 0.52f, -8.25f), 0, s->wheel_rot, yaw);
    build_wheel(m, L( 1.08f, 0.52f, -8.25f), 0, s->wheel_rot, yaw);
#undef BOX
#undef L
}

static void build_environment(Mesh *m, const SceneParams *s)
{
    /* asphalt yard + road markings */
    mesh_quad(m, v3(-90,0,-90), v3(90,0,-90), v3(90,0,90), v3(-90,0,90),
              0.16f, 0.16f, 0.17f, 0);
    for (int i = -8; i <= 8; i++) {
        mesh_box(m, v3(0, 0.02f, i * 6.0f), v3(0.28f, 0.03f, 3.0f), 0,0,0,
                 0.92f, 0.92f, 0.90f, 0);
        mesh_box(m, v3(-7, 0.02f, i * 6.0f), v3(0.22f, 0.03f, 5.6f), 0,0,0,
                 0.85f, 0.70f, 0.15f, 0);
        mesh_box(m, v3(7, 0.02f, i * 6.0f), v3(0.22f, 0.03f, 5.6f), 0,0,0,
                 0.85f, 0.70f, 0.15f, 0);
    }
    /* workshop building */
    mesh_box(m, v3(-22, 4.5f, -8), v3(18, 9, 26), 0,0,0, 0.42f, 0.44f, 0.47f, 0);
    mesh_box(m, v3(-22, 9.4f, -8), v3(19, 0.8f, 27), 0,0,0, 0.20f, 0.20f, 0.22f, 0);
    for (int i = 0; i < 4; i++)
        mesh_box(m, v3(-12.9f, 2.6f, -17 + i * 6.0f), v3(0.15f, 5.2f, 4.6f), 0,0,0,
                 0.55f, 0.58f, 0.62f, 0);
    mesh_box(m, v3(-12.9f, 7.6f, -8), v3(0.15f, 1.4f, 20), 0,0,0,
             0.10f, 0.16f, 0.24f, 0.3f);
    /* containers, cones, lamps, barriers, trees, mountains, clouds */
    static const float cont[5][5] = {
        {16,-16,0.15f,0.35f,0.55f},{16,-9,0.55f,0.20f,0.15f},{16,-2,0.18f,0.45f,0.30f},
        {22,-12,0.45f,0.45f,0.48f},{-18,14,0.20f,0.30f,0.50f}};
    for (int i = 0; i < 5; i++) {
        mesh_box(m, v3(cont[i][0], 1.45f, cont[i][1]), v3(2.6f, 2.9f, 6.2f), 0,0,0,
                 cont[i][2], cont[i][3], cont[i][4], 0);
        for (int k = 0; k < 7; k++)
            mesh_box(m, v3(cont[i][0]-1.32f, 1.45f, cont[i][1]-2.7f+k*0.9f),
                     v3(0.06f, 2.7f, 0.28f), 0,0,0,
                     cont[i][2]*0.8f, cont[i][3]*0.8f, cont[i][4]*0.8f, 0);
    }
    for (int i = 0; i < 8; i++) {
        float x = -5.5f + (i % 2) * 11.0f, z = -18 + i * 5.0f;
        mesh_cone(m, v3(x, 0, z), 0.32f, 0.85f, 12, 0.90f, 0.38f, 0.08f, 0);
        mesh_box(m, v3(x, 0.42f, z), v3(0.42f, 0.16f, 0.42f), 0,0,0, 0.95f,0.95f,0.95f,0);
    }
    for (int i = 0; i < 4; i++) {
        float x = i % 2 ? 11 : -11, z = -20 + i * 13.0f;
        mesh_cyl(m, v3(x, 3.2f, z), 0.09f, 6.4f, 8, 0, 0, (float)M_PI/2,
                 0.30f, 0.31f, 0.33f, 0);
        mesh_box(m, v3(x, 6.5f, z), v3(0.9f, 0.18f, 0.4f), 0,0,0,
                 1.0f, 0.92f, 0.70f, s->headlights ? 1.2f : 0.25f);
    }
    for (int i = 0; i < 10; i++) {
        float x = -34 + i * 7.5f;
        mesh_cyl(m, v3(x, 1.1f, 26), 0.16f, 2.2f, 8, 0, 0, (float)M_PI/2,
                 0.35f, 0.24f, 0.15f, 0);
        mesh_cone(m, v3(x, 1.8f, 26), 1.7f, 4.6f, 10, 0.14f, 0.34f, 0.18f, 0);
        mesh_cone(m, v3(x, 3.6f, 26), 1.2f, 3.4f, 10, 0.17f, 0.40f, 0.21f, 0);
    }
    for (int i = 0; i < 7; i++)
        mesh_cone(m, v3(-75 + i * 25.0f, 0, -78), 20, 17 + (i % 3) * 6.0f, 7,
                  0.36f, 0.42f, 0.52f, 0);
    for (int i = 0; i < 6; i++) {
        float x = -55 + i * 21.0f + sinf(s->time_s * 0.05f + i) * 2.0f;
        mesh_box(m, v3(x, 30 + (i % 3) * 4.0f, -55 - (i % 2) * 18.0f),
                 v3(15, 2.2f, 6), 0,0,0, 0.96f, 0.97f, 0.99f, 0.15f);
    }
    /* turntable for user OBJ */
    mesh_cyl(m, v3(13, 0.18f, 9), 4.2f, 0.36f, 36, 0, 0, (float)M_PI/2,
             0.24f, 0.25f, 0.27f, 0);
}

SDL_Surface *gl3d_render_viewer(int w, int h, const SceneParams *s,
                                const CameraParams *cam)
{
    if (!g_ctx || w < 16 || h < 16) return NULL;
    SDL_GL_MakeCurrent(g_window, g_ctx);
    Mesh m = {0};
    build_environment(&m, s);
    build_truck(&m, s);
    if (s->obj_verts && s->obj_tris && s->obj_tri_count > 0) {
        float scale = 5.5f / (s->obj_radius > 0.01f ? s->obj_radius : 1.0f);
        float rot = s->time_s * 0.35f;
        for (int i = 0; i < s->obj_tri_count; i++) {
            V3 p[3];
            for (int k = 0; k < 3; k++) {
                int idx = s->obj_tris[i * 3 + k];
                if (idx < 0 || idx >= s->obj_vert_count) { p[k] = v3(13, 1, 9); continue; }
                V3 v = v3((s->obj_verts[idx*3]   - s->obj_center[0]) * scale,
                          (s->obj_verts[idx*3+1] - s->obj_center[1]) * scale,
                          (s->obj_verts[idx*3+2] - s->obj_center[2]) * scale);
                p[k] = xform(v, v3(13, 3.0f, 9), rot, 0, 0);
            }
            mesh_tri(&m, p[0], p[1], p[2], 0.72f, 0.76f, 0.82f, 0);
        }
    }
    V3 eye, at;
    float sky_pitch = cam->pitch;
    if (cam->mode == 2) { /* cab */
        V3 cab = xform(v3(0.0f, 2.65f, 3.55f), v3(s->truck_x, 0, s->truck_z),
                       s->truck_yaw, 0, 0);
        eye = cab;
        float fy = s->truck_yaw + cam->yaw;
        at = v3(eye.x + sinf(fy) * cosf(cam->pitch), eye.y + sinf(cam->pitch),
                eye.z + cosf(fy) * cosf(cam->pitch));
    } else if (cam->mode == 1) { /* chase */
        float back = cam->distance;
        eye = v3(s->truck_x - sinf(s->truck_yaw + cam->yaw) * back,
                 2.2f + cam->pitch * 7.0f,
                 s->truck_z - cosf(s->truck_yaw + cam->yaw) * back);
        at = v3(s->truck_x, 1.8f, s->truck_z);
    } else { /* orbit around truck */
        eye = v3(s->truck_x + sinf(cam->yaw) * cosf(cam->pitch) * cam->distance,
                 1.8f + sinf(cam->pitch) * cam->distance,
                 s->truck_z + cosf(cam->yaw) * cosf(cam->pitch) * cam->distance);
        at = v3(s->truck_x, 1.8f, s->truck_z);
    }
    Mat4 vp = mat_mul(mat_persp(0.95f, (float)w / h, 0.1f, 320.0f),
                      mat_look(eye, at, v3(0, 1, 0)));
    draw_scene(&m, w, h, vp, eye, sky_pitch, s->shadows, s->fog, s->time_s,
               v3(s->truck_x, 0, s->truck_z));
    free(m.v);
    SDL_Surface *surf = readback(w, h);
    /* restore state for SDL_Renderer sharing the GL context */
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glBindVertexArray(0);
    glUseProgram(0);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glViewport(0, 0, w, h);
    return surf;
}

/* ---- 3D Europe map visualizer (original stylized outline) ---- */
static V3 city_pos(double lat, double lon)
{
    return v3((float)(lon - 10.0) * 3.4f, 0, (float)(48.5 - lat) * 4.4f);
}
static void map_camera(const MapParams *map, V3 *eye, V3 *at)
{
    *at = v3(map->pan_x, 0, map->pan_z);
    *eye = v3(map->pan_x + sinf(map->yaw) * cosf(map->pitch) * map->distance,
              sinf(map->pitch) * map->distance,
              map->pan_z + cosf(map->yaw) * cosf(map->pitch) * map->distance);
}
bool gl3d_map_project(int w, int h, const MapParams *map, double lat, double lon,
                      float *out_x, float *out_y)
{
    V3 eye, at;
    map_camera(map, &eye, &at);
    Mat4 vp = mat_mul(mat_persp(0.9f, (float)w / h, 0.5f, 600.0f),
                      mat_look(eye, at, v3(0, 1, 0)));
    V3 p = city_pos(lat, lon);
    p.y = 2.2f;
    float x = vp.m[0]*p.x + vp.m[4]*p.y + vp.m[8]*p.z + vp.m[12];
    float y = vp.m[1]*p.x + vp.m[5]*p.y + vp.m[9]*p.z + vp.m[13];
    float ww = vp.m[3]*p.x + vp.m[7]*p.y + vp.m[11]*p.z + vp.m[15];
    if (ww <= 0.01f) return false;
    *out_x = (x / ww * 0.5f + 0.5f) * w;
    *out_y = (1.0f - (y / ww * 0.5f + 0.5f)) * h;
    return true;
}

SDL_Surface *gl3d_render_map(int w, int h, const MapCity *cities, int city_count,
                             const int (*routes)[2], int route_count,
                             const MapParams *map)
{
    if (!g_ctx || w < 16 || h < 16) return NULL;
    SDL_GL_MakeCurrent(g_window, g_ctx);
    Mesh m = {0};
    /* sea + stylized landmass polygon (original coarse outline) */
    mesh_quad(&m, v3(-130,-0.4f,-95), v3(130,-0.4f,-95), v3(130,-0.4f,95),
              v3(-130,-0.4f,95), 0.10f, 0.22f, 0.38f, 0);
    static const float land[][2] = {
        {-32,18},{-26,34},{-14,40},{-4,34},{2,44},{10,40},{16,48},{24,44},
        {34,50},{48,46},{58,38},{62,24},{54,12},{58,-2},{48,-14},{40,-30},
        {30,-38},{18,-30},{8,-38},{-2,-34},{-10,-44},{-20,-38},{-30,-46},
        {-40,-34},{-44,-18},{-38,-4},{-42,8}};
    int ln = (int)(sizeof(land) / sizeof(land[0]));
    for (int i = 1; i + 1 < ln; i++)
        mesh_tri(&m, v3(land[0][0],0,land[0][1]), v3(land[i][0],0,land[i][1]),
                 v3(land[i+1][0],0,land[i+1][1]), 0.22f, 0.34f, 0.24f, 0);
    for (int i = 0; i < ln; i++) {
        int j = (i + 1) % ln;
        mesh_quad(&m, v3(land[i][0],-0.4f,land[i][1]), v3(land[j][0],-0.4f,land[j][1]),
                  v3(land[j][0],0,land[j][1]), v3(land[i][0],0,land[i][1]),
                  0.16f, 0.26f, 0.18f, 0);
    }
    /* graticule */
    for (int lon = -10; lon <= 30; lon += 5) {
        V3 a = city_pos(35, lon), b = city_pos(62, lon);
        mesh_box(&m, v3(a.x, 0.03f, (a.z+b.z)/2), v3(0.07f, 0.05f, fabsf(b.z-a.z)),
                 0,0,0, 0.35f, 0.45f, 0.55f, 0);
    }
    for (int lat = 35; lat <= 60; lat += 5) {
        V3 a = city_pos(lat, -12), b = city_pos(lat, 32);
        mesh_box(&m, v3((a.x+b.x)/2, 0.03f, a.z), v3(fabsf(b.x-a.x), 0.05f, 0.07f),
                 0,0,0, 0.35f, 0.45f, 0.55f, 0);
    }
    /* routes as raised ribbons */
    for (int i = 0; i < route_count; i++) {
        int a = routes[i][0], b = routes[i][1];
        if (a < 0 || b < 0 || a >= city_count || b >= city_count) continue;
        V3 pa = city_pos(cities[a].lat, cities[a].lon);
        V3 pb = city_pos(cities[b].lat, cities[b].lon);
        bool sel = (a == map->from && b == map->to) || (a == map->to && b == map->from);
        V3 mid = v3((pa.x+pb.x)/2, 0.55f, (pa.z+pb.z)/2);
        float len = vlen(vsub(pb, pa));
        float yaw = atan2f(pb.x - pa.x, pb.z - pa.z);
        float lift = 0.12f + len * 0.02f;
        mesh_box(&m, v3(mid.x, lift, mid.z), v3(sel ? 0.55f : 0.30f, 0.12f, len),
                 yaw, 0, 0, sel ? 1.0f : 0.75f, sel ? 0.55f : 0.78f,
                 sel ? 0.10f : 0.82f, sel ? 0.9f : 0.05f);
    }
    /* cities: pillar + marker + glow ring */
    for (int i = 0; i < city_count; i++) {
        V3 p = city_pos(cities[i].lat, cities[i].lon);
        bool sel = i == map->from || i == map->to;
        float pulse = 1.0f + 0.18f * sinf(map->time_s * 3.0f + i);
        mesh_cyl(&m, v3(p.x, 0.8f, p.z), sel ? 0.55f : 0.38f, 1.6f, 14,
                 0, 0, (float)M_PI/2, sel ? 1.0f : 0.92f, sel ? 0.55f : 0.93f,
                 sel ? 0.10f : 0.95f, sel ? 0.8f : 0.15f);
        mesh_cone(&m, v3(p.x, 1.6f, p.z), (sel ? 0.85f : 0.6f) * pulse, 1.5f, 14,
                  sel ? 1.0f : 0.85f, sel ? 0.55f : 0.87f, sel ? 0.10f : 0.90f,
                  sel ? 0.9f : 0.1f);
        mesh_cyl(&m, v3(p.x, 0.08f, p.z), sel ? 1.5f : 1.0f, 0.14f, 24,
                 0, 0, (float)M_PI/2, 0.9f, 0.9f, 0.92f, sel ? 0.5f : 0.0f);
    }
    /* animated mini truck on selected route */
    if (map->from >= 0 && map->to >= 0 && map->from < city_count && map->to < city_count) {
        V3 pa = city_pos(cities[map->from].lat, cities[map->from].lon);
        V3 pb = city_pos(cities[map->to].lat, cities[map->to].lon);
        float t = map->anim_t;
        V3 p = v3(pa.x + (pb.x-pa.x)*t, 1.0f + sinf(t*(float)M_PI)*1.2f,
                  pa.z + (pb.z-pa.z)*t);
        float yaw = atan2f(pb.x-pa.x, pb.z-pa.z);
        SceneParams mini;
        memset(&mini, 0, sizeof(mini));
        mini.cab_color[0]=0.92f; mini.cab_color[1]=0.92f; mini.cab_color[2]=0.94f;
        mini.trailer_color[0]=0.15f; mini.trailer_color[1]=0.15f; mini.trailer_color[2]=0.17f;
        mini.truck_x = p.x; mini.truck_z = p.z; mini.truck_yaw = yaw;
        mini.headlights = true;
        /* scale down by building into temp mesh then transforming */
        Mesh tm = {0};
        build_truck(&tm, &mini);
        for (int i = 0; i < tm.count; i += 10) {
            V3 v = v3(tm.v[i], tm.v[i+1], tm.v[i+2]);
            v = v3(p.x + (v.x-p.x)*0.16f, 0.55f + v.y*0.16f, p.z + (v.z-p.z)*0.16f);
            mesh_push(&m, v, v3(tm.v[i+3], tm.v[i+4], tm.v[i+5]),
                      tm.v[i+6], tm.v[i+7], tm.v[i+8], tm.v[i+9]);
        }
        free(tm.v);
    }
    V3 eye, at;
    map_camera(map, &eye, &at);
    Mat4 vp = mat_mul(mat_persp(0.9f, (float)w / h, 0.5f, 600.0f),
                      mat_look(eye, at, v3(0, 1, 0)));
    draw_scene(&m, w, h, vp, eye, map->pitch - 0.6f, false, map->fog,
               map->time_s, at);
    free(m.v);
    SDL_Surface *surf = readback(w, h);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glBindVertexArray(0);
    glUseProgram(0);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glViewport(0, 0, w, h);
    return surf;
}
