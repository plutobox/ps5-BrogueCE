/* ps5main.c - PS5 entry point, display and DualSense input for Brogue CE.
 *
 * The native title (PS5_NATIVE, eboot.bin).  ps5-opengl's SDL2 has only an
 * OpenGL window: no window surface, and no render backend but the software
 * one.  Brogue's own tile renderer (src/platform/tiles.c) is kept as it is:
 * it asks SDL for a window and a renderer, and the calls below, bound with
 * --wrap, hand it the OpenGL window and a software renderer that draws into
 * an off-screen surface.  Each finished frame is uploaded and shown with
 * OpenGL, with a bar of button hints under the dungeon.
 *
 * The game's data is read-only at the title root, /app0 (assets/).  Saves,
 * recordings, scores and settings go under /download0/brogue (ps5_io.h
 * redirects Brogue's relative paths there).  A title may not exit, so exit()
 * asks the shell to close the title.
 */
#include <SDL.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GL/glcorearb.h>
#include <ps5_opengl_display_modes.h>
#include <SDL_image.h>
#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "ps5_io.h"

#define STORAGE "/download0/brogue"

extern int brogue_main(int argc, char **argv);

/* sdl2-platform.c: what the player is being asked for (enum padContexts in
 * Rogue.h: the map, the keyboard cursor, aiming, a menu of buttons, a
 * message to dismiss, a line of text, the death screen). */
extern int ps5HintContext(void);
extern unsigned padButtonLoopGeneration;
enum {
    CONTEXT_MAP, CONTEXT_CURSOR, CONTEXT_AIM, CONTEXT_BUTTONS,
    CONTEXT_ACKNOWLEDGE, CONTEXT_TEXT, CONTEXT_DEATH, CONTEXT_COUNT
};

/* Brogue's own key codes (Rogue.h), for the keys that are not characters. */
#define PAD_MENU_KEY 63290
#define PAD_HELP_KEY 63291
#define PAD_CONTROL_KEY(c) (63300 + (c)) /* control-<c> */

/* ---- Paths: relative file names go to the writable storage -------------- */

static const char *storage_path(const char *path, char *buffer, size_t size)
{
    int length;

    if (!path || path[0] == '/')
        return path;
    if (!strcmp(path, ".") || !strcmp(path, "./"))
        return STORAGE;
    length = snprintf(buffer, size, STORAGE "/%s", path);
    return (length > 0 && (size_t) length < size) ? buffer : path;
}

FILE *ps5io_fopen(const char *path, const char *mode)
{
    char buffer[1024];

    return (fopen)(storage_path(path, buffer, sizeof buffer), mode);
}

int ps5io_remove(const char *path)
{
    char buffer[1024];

    return (remove)(storage_path(path, buffer, sizeof buffer));
}

int ps5io_rename(const char *from, const char *to)
{
    char a[1024], b[1024];

    return (rename)(storage_path(from, a, sizeof a),
                    storage_path(to, b, sizeof b));
}

int ps5io_stat(const char *path, struct stat *sb)
{
    char buffer[1024];

    return (stat)(storage_path(path, buffer, sizeof buffer), sb);
}

DIR *ps5io_opendir(const char *path)
{
    char buffer[1024];

    return (opendir)(storage_path(path, buffer, sizeof buffer));
}

/* ---- Console services ---------------------------------------------------- */

int sceKernelUsleep(unsigned int microseconds);
int sceSystemServiceLoadExec(const char *path, const char *const *argv);
int sceUserServiceInitialize(void *params);
int sceUserServiceGetForegroundUser(int *user_id);

/* ---- The OpenGL presenter ----------------------------------------------- */

/* The display is EGL's, opened here at the chosen resolution: ps5-opengl's
 * SDL driver offers only 1080p.  SDL runs without its video subsystem, for
 * the pad, events and timers.  Brogue's window is a handle to nothing; the
 * window calls it makes are answered below. */
static char window_handle;
static SDL_Window *const window = (SDL_Window *) &window_handle;
static EGLDisplay egl_display = EGL_NO_DISPLAY;
static EGLSurface egl_surface = EGL_NO_SURFACE;
static EGLContext egl_context = EGL_NO_CONTEXT;
static int output_w, output_h;  /* the display mode */
static SDL_Surface *screen;     /* the whole frame: the dungeon, then the hints */
static SDL_Surface *game;       /* the top of `screen`, which Brogue draws in */
static SDL_Surface *compose;    /* `screen` with a wheel over it */
static SDL_Surface *canvas;     /* where the drawing helpers draw */
static SDL_Renderer *renderer;  /* a software renderer drawing into `game` */
static GLuint texture, program, vertex_array;
static GLint frame_size_uniform = -1, output_size_uniform = -1,
             output_origin_uniform = -1; /* the mapped-buffer presenter's */
static int hint_top;            /* first row of the hint bar */
static SDL_Rect game_dirty;     /* changed pixels since the last upload */

/* Timing: where a slow frame went (drawing, uploading, waiting for the
 * swap), and how long a button took to reach the screen.  Logged only by
 * debug builds: one line costs about 70 ms on /data (an unbuffered file),
 * which would itself be a stall. */
#ifdef PS5_SCREENSHOT
#define PERF_LOG 1
#else
#define PERF_LOG 0
#endif
static Uint64 perf_frame_start;     /* first draw call since the last present */
static Uint64 perf_upload;          /* ticks spent uploading, this frame */
static long perf_upload_px;
static Uint64 perf_input;           /* a button went down, not yet shown */
static int perf_input_button = -1;

static double perf_ms(Uint64 ticks)
{
    return ticks * 1000.0 / (double) SDL_GetPerformanceFrequency();
}

/* The pad is read only when SDL pumps events: a press and release inside
 * one gap between reads is never seen.  Long gaps are logged. */
static Uint64 last_pad_read;

static void note_pad_read(void)
{
    Uint64 now = SDL_GetPerformanceCounter();

    if (PERF_LOG && last_pad_read && perf_ms(now - last_pad_read) > 50)
        printf("perf: input not read for %.1f ms\n", perf_ms(now - last_pad_read));
    last_pad_read = now;
}

static PFNGLGENTEXTURESPROC gl_GenTextures;
static PFNGLBINDTEXTUREPROC gl_BindTexture;
static PFNGLTEXPARAMETERIPROC gl_TexParameteri;
static PFNGLTEXIMAGE2DPROC gl_TexImage2D;
static PFNGLTEXSUBIMAGE2DPROC gl_TexSubImage2D;
static PFNGLPIXELSTOREIPROC gl_PixelStorei;
static PFNGLCREATESHADERPROC gl_CreateShader;
static PFNGLSHADERSOURCEPROC gl_ShaderSource;
static PFNGLCOMPILESHADERPROC gl_CompileShader;
static PFNGLGETSHADERIVPROC gl_GetShaderiv;
static PFNGLGETSHADERINFOLOGPROC gl_GetShaderInfoLog;
static PFNGLCREATEPROGRAMPROC gl_CreateProgram;
static PFNGLATTACHSHADERPROC gl_AttachShader;
static PFNGLLINKPROGRAMPROC gl_LinkProgram;
static PFNGLGETPROGRAMIVPROC gl_GetProgramiv;
static PFNGLUSEPROGRAMPROC gl_UseProgram;
static PFNGLGETUNIFORMLOCATIONPROC gl_GetUniformLocation;
static PFNGLUNIFORM1IPROC gl_Uniform1i;
static PFNGLGENVERTEXARRAYSPROC gl_GenVertexArrays;
static PFNGLBINDVERTEXARRAYPROC gl_BindVertexArray;
static PFNGLDRAWARRAYSPROC gl_DrawArrays;
static PFNGLVIEWPORTPROC gl_Viewport;
static PFNGLACTIVETEXTUREPROC gl_ActiveTexture;
/* The mapped-buffer presenter (OpenGL 4.4): optional, see setup_frame_buffer. */
static PFNGLGENBUFFERSPROC gl_GenBuffers;
static PFNGLBINDBUFFERPROC gl_BindBuffer;
static PFNGLBINDBUFFERBASEPROC gl_BindBufferBase;
static PFNGLBUFFERSTORAGEPROC gl_BufferStorage;
static PFNGLMAPBUFFERRANGEPROC gl_MapBufferRange;
static PFNGLMEMORYBARRIERPROC gl_MemoryBarrier;
static PFNGLUNIFORM2IPROC gl_Uniform2i;
static PFNGLUNIFORM2FPROC gl_Uniform2f;
static PFNGLDELETEPROGRAMPROC gl_DeleteProgram;
static Uint8 *frame_pixels;     /* the frame, in GPU-visible memory; or NULL */

#define GL_LOAD(var, name) \
    ((var = (void *) eglGetProcAddress(name)) != NULL)
static PFNGLCLEARPROC gl_Clear;

/* A triangle covering the screen; row 0 of the surface is the top. */
static const char *vertex_source =
    "#version 330 core\n"
    "out vec2 uv;\n"
    "void main() {\n"
    "    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));\n"
    "    uv = vec2(p.x, 1.0 - p.y);\n"
    "    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);\n"
    "}\n";
static const char *fragment_source =
    "#version 330 core\n"
    "in vec2 uv;\n"
    "uniform sampler2D surface;\n"
    "out vec4 colour;\n"
    "void main() { colour = vec4(texture(surface, uv).rgb, 1.0); }\n";

/* The frame read straight from a buffer the CPU writes: no texture upload,
 * which ps5-opengl does on the CPU at about 13 ns a pixel (75 ms for every
 * full 1080p frame).  Filtered like GL_LINEAR with clamping, by hand. */
static const char *buffer_vertex_source =
    "#version 430 core\n"
    "void main() {\n"
    "    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));\n"
    "    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);\n"
    "}\n";
static const char *buffer_fragment_source =
    "#version 430 core\n"
    "layout(std430, binding = 0) readonly buffer Frame { uint pixels[]; };\n"
    "uniform ivec2 frame_size;\n"
    "uniform vec2 output_size;\n"
    "uniform vec2 output_origin;\n" /* the viewport's corner, bottom left */
    "out vec4 colour;\n"
    "vec3 texel(ivec2 p) {\n"
    "    p = clamp(p, ivec2(0), frame_size - 1);\n"
    "    return unpackUnorm4x8(pixels[p.y * frame_size.x + p.x]).rgb;\n"
    "}\n"
    "void main() {\n"
    "    vec2 f = vec2(gl_FragCoord.x - output_origin.x,\n"
    "                  output_origin.y + output_size.y - gl_FragCoord.y)\n"
    "             * vec2(frame_size) / output_size - 0.5;\n"
    "    ivec2 i = ivec2(floor(f));\n"
    "    vec2 t = f - vec2(i);\n"
    "    vec3 top = mix(texel(i), texel(i + ivec2(1, 0)), t.x);\n"
    "    vec3 bottom = mix(texel(i + ivec2(0, 1)), texel(i + ivec2(1, 1)), t.x);\n"
    "    colour = vec4(mix(top, bottom, t.y), 1.0);\n"
    "}\n";

static GLuint compile_shader(GLenum type, const char *source)
{
    GLuint shader = gl_CreateShader(type);
    GLint ok = 0;

    gl_ShaderSource(shader, 1, &source, NULL);
    gl_CompileShader(shader);
    gl_GetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512] = "";

        gl_GetShaderInfoLog(shader, sizeof log, NULL, log);
        printf("brogue: shader compile failed: %s\n", log);
        return 0;
    }
    return shader;
}

/* Present from a persistently mapped buffer the shader reads (OpenGL 4.4
 * buffer storage, 4.3 storage buffers): 0 on success.  On any failure the
 * texture presenter set up before stays in use. */
static int setup_frame_buffer(void)
{
    GLuint buffer, vs, fs, buffer_program;
    GLint linked = 0;
    GLsizeiptr size = (GLsizeiptr) screen->pitch * screen->h;
    const GLbitfield flags = GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT
                             | GL_MAP_COHERENT_BIT;

    if (screen->pitch != screen->w * 4)
        return -1;
    if (!GL_LOAD(gl_GenBuffers, "glGenBuffers")
        || !GL_LOAD(gl_BindBuffer, "glBindBuffer")
        || !GL_LOAD(gl_BindBufferBase, "glBindBufferBase")
        || !GL_LOAD(gl_BufferStorage, "glBufferStorage")
        || !GL_LOAD(gl_MapBufferRange, "glMapBufferRange")
        || !GL_LOAD(gl_MemoryBarrier, "glMemoryBarrier")
        || !GL_LOAD(gl_Uniform2i, "glUniform2i")
        || !GL_LOAD(gl_Uniform2f, "glUniform2f")
        || !GL_LOAD(gl_DeleteProgram, "glDeleteProgram"))
        return -1;
    if (!(vs = compile_shader(GL_VERTEX_SHADER, buffer_vertex_source))
        || !(fs = compile_shader(GL_FRAGMENT_SHADER, buffer_fragment_source)))
        return -1;
    buffer_program = gl_CreateProgram();
    gl_AttachShader(buffer_program, vs);
    gl_AttachShader(buffer_program, fs);
    gl_LinkProgram(buffer_program);
    gl_GetProgramiv(buffer_program, GL_LINK_STATUS, &linked);
    if (!linked) {
        gl_DeleteProgram(buffer_program);
        return -1;
    }
    gl_GenBuffers(1, &buffer);
    gl_BindBuffer(GL_SHADER_STORAGE_BUFFER, buffer);
    gl_BufferStorage(GL_SHADER_STORAGE_BUFFER, size, screen->pixels, flags);
    frame_pixels = gl_MapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, size, flags);
    if (!frame_pixels) {
        gl_DeleteProgram(buffer_program);
        return -1;
    }
    gl_BindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, buffer);
    gl_UseProgram(buffer_program);
    frame_size_uniform = gl_GetUniformLocation(buffer_program, "frame_size");
    output_size_uniform = gl_GetUniformLocation(buffer_program, "output_size");
    output_origin_uniform = gl_GetUniformLocation(buffer_program, "output_origin");
    gl_Uniform2i(frame_size_uniform, screen->w, screen->h);
    program = buffer_program;
    return 0;
}

/* ---- Display settings: resolution and zoom ------------------------------ */

/* Chosen on the title screen (Display), kept in STORAGE.  The resolution is
 * the display mode EGL opens with, so a change restarts the title; the zoom
 * is how much of the screen the picture fills, and applies at once. */
#define DISPLAY_SETTINGS STORAGE "/ps5-display.txt"
#define ZOOM_MIN 70
#define ZOOM_MAX 100
#define ZOOM_STEP 5
static int display_height = 1080; /* 1080, 1440 or 2160: what is saved */
static int display_zoom = ZOOM_MAX;

static int mode_width(int height)
{
    return height == 2160 ? 3840 : height == 1440 ? 2560 : 1920;
}

static void load_display_settings(void)
{
    FILE *f = fopen(DISPLAY_SETTINGS, "r");
    int height = 0, zoom = 0;

    if (!f)
        return;
    if (fscanf(f, "height=%d zoom=%d", &height, &zoom) == 2) {
        if (height == 1080 || height == 1440 || height == 2160)
            display_height = height;
        if (zoom >= ZOOM_MIN && zoom <= ZOOM_MAX)
            display_zoom = zoom;
    }
    fclose(f);
}

static void save_display_settings(void)
{
    FILE *f = fopen(DISPLAY_SETTINGS ".tmp", "w");

    if (!f)
        return;
    fprintf(f, "height=%d zoom=%d\n", display_height, display_zoom);
    if (fclose(f) == 0)
        rename(DISPLAY_SETTINGS ".tmp", DISPLAY_SETTINGS);
}

/* The picture fills display_zoom percent of the screen, centred; the rest
 * is cleared to black when it is shown. */
static void apply_zoom(void)
{
    int w = output_w * display_zoom / 100, h = output_h * display_zoom / 100;
    int x = (output_w - w) / 2, y = (output_h - h) / 2;

    gl_Viewport(x, y, w, h);
    if (output_size_uniform >= 0)
        gl_Uniform2f(output_size_uniform, (float) w, (float) h);
    if (output_origin_uniform >= 0)
        gl_Uniform2f(output_origin_uniform, (float) x, (float) y);
}

/* EGL at the chosen mode, an OpenGL 4.6 core context (3.3 if not), synced
 * to the display.  0 on success. */
static int open_display(void)
{
    static const EGLint config_attributes[] = {
        EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8,
        EGL_ALPHA_SIZE, 8, EGL_NONE
    };
    static const int versions[][2] = { { 4, 6 }, { 3, 3 } };
    EGLConfig config;
    EGLint count = 0;
    size_t i;

    egl_display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (egl_display == EGL_NO_DISPLAY)
        return -1;
    if (!eglSetDisplayModePS5(egl_display, mode_width(display_height),
                              display_height)) {
        printf("brogue: display mode %dx%d refused (EGL error %#x); 1080p\n",
               mode_width(display_height), display_height, eglGetError());
        display_height = 1080;
        eglSetDisplayModePS5(egl_display, 1920, 1080);
    }
    if (!eglInitialize(egl_display, NULL, NULL) || !eglBindAPI(EGL_OPENGL_API))
        return -1;
    if (!eglChooseConfig(egl_display, config_attributes, &config, 1, &count)
        || count != 1)
        return -1;
    egl_surface = eglCreateWindowSurface(egl_display, config,
                                         (EGLNativeWindowType) 0, NULL);
    if (egl_surface == EGL_NO_SURFACE)
        return -1;
    for (i = 0; i < SDL_arraysize(versions) && egl_context == EGL_NO_CONTEXT; i++) {
        const EGLint context_attributes[] = {
            EGL_CONTEXT_MAJOR_VERSION_KHR, versions[i][0],
            EGL_CONTEXT_MINOR_VERSION_KHR, versions[i][1],
            EGL_CONTEXT_OPENGL_PROFILE_MASK_KHR,
            EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT_KHR, EGL_NONE
        };

        egl_context = eglCreateContext(egl_display, config, EGL_NO_CONTEXT,
                                       context_attributes);
        if (egl_context == EGL_NO_CONTEXT)
            printf("brogue: no OpenGL %d.%d context (EGL error %#x)\n",
                   versions[i][0], versions[i][1], eglGetError());
    }
    if (egl_context == EGL_NO_CONTEXT
        || !eglMakeCurrent(egl_display, egl_surface, egl_surface, egl_context))
        return -1;
    eglSwapInterval(egl_display, 1);
    if (!eglQuerySurface(egl_display, egl_surface, EGL_WIDTH, &count))
        return -1;
    output_w = count;
    if (!eglQuerySurface(egl_display, egl_surface, EGL_HEIGHT, &count))
        return -1;
    output_h = count;
    printf("brogue: display %dx%d, zoom %d%%\n", output_w, output_h, display_zoom);
    return 0;
}

/* The hint bar's height: 56 pixels on a 1080-line screen. */
#define HINT_BAR_HEIGHT(h) (((h) * 56 + 540) / 1080)

static int setup_presenter(void)
{
    GLint linked = 0;
    int width, height;

    if (open_display() != 0) {
        SDL_SetError("EGL display setup failed (EGL error %#x)", eglGetError());
        return -1;
    }

    if (!GL_LOAD(gl_GenTextures, "glGenTextures")
        || !GL_LOAD(gl_BindTexture, "glBindTexture")
        || !GL_LOAD(gl_TexParameteri, "glTexParameteri")
        || !GL_LOAD(gl_TexImage2D, "glTexImage2D")
        || !GL_LOAD(gl_TexSubImage2D, "glTexSubImage2D")
        || !GL_LOAD(gl_PixelStorei, "glPixelStorei")
        || !GL_LOAD(gl_CreateShader, "glCreateShader")
        || !GL_LOAD(gl_ShaderSource, "glShaderSource")
        || !GL_LOAD(gl_CompileShader, "glCompileShader")
        || !GL_LOAD(gl_GetShaderiv, "glGetShaderiv")
        || !GL_LOAD(gl_GetShaderInfoLog, "glGetShaderInfoLog")
        || !GL_LOAD(gl_CreateProgram, "glCreateProgram")
        || !GL_LOAD(gl_AttachShader, "glAttachShader")
        || !GL_LOAD(gl_LinkProgram, "glLinkProgram")
        || !GL_LOAD(gl_GetProgramiv, "glGetProgramiv")
        || !GL_LOAD(gl_UseProgram, "glUseProgram")
        || !GL_LOAD(gl_GetUniformLocation, "glGetUniformLocation")
        || !GL_LOAD(gl_Uniform1i, "glUniform1i")
        || !GL_LOAD(gl_GenVertexArrays, "glGenVertexArrays")
        || !GL_LOAD(gl_BindVertexArray, "glBindVertexArray")
        || !GL_LOAD(gl_DrawArrays, "glDrawArrays")
        || !GL_LOAD(gl_Viewport, "glViewport")
        || !GL_LOAD(gl_ActiveTexture, "glActiveTexture")
        || !GL_LOAD(gl_Clear, "glClear")) {
        SDL_SetError("missing OpenGL function");
        return -1;
    }

    /* Brogue is drawn at the display's own size. */
    width = output_w;
    height = output_h;
    /* Bytes R, G, B, A in memory: uploaded as GL_RGBA without conversion. */
    screen = SDL_CreateRGBSurfaceWithFormat(0, width, height, 32,
                                            SDL_PIXELFORMAT_ABGR8888);
    if (!screen)
        return -1;
    SDL_FillRect(screen, NULL, SDL_MapRGB(screen->format, 0, 0, 0));
    hint_top = height - HINT_BAR_HEIGHT(height);
    game = SDL_CreateRGBSurfaceWithFormatFrom(screen->pixels, width, hint_top,
                                              32, screen->pitch,
                                              SDL_PIXELFORMAT_ABGR8888);
    if (!game)
        return -1;
    compose = SDL_CreateRGBSurfaceWithFormat(0, width, height, 32,
                                             SDL_PIXELFORMAT_ABGR8888);
    if (!compose || compose->pitch != screen->pitch)
        return -1;
    canvas = screen;

    gl_GenTextures(1, &texture);
    gl_ActiveTexture(GL_TEXTURE0);
    gl_BindTexture(GL_TEXTURE_2D, texture);
    gl_TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    gl_TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    gl_TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    gl_TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    gl_PixelStorei(GL_UNPACK_ALIGNMENT, 4);
    gl_PixelStorei(GL_UNPACK_ROW_LENGTH, screen->pitch / 4);
    gl_TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, screen->w, screen->h, 0,
                  GL_RGBA, GL_UNSIGNED_BYTE, screen->pixels);

    program = gl_CreateProgram();
    gl_AttachShader(program, compile_shader(GL_VERTEX_SHADER, vertex_source));
    gl_AttachShader(program,
                    compile_shader(GL_FRAGMENT_SHADER, fragment_source));
    gl_LinkProgram(program);
    gl_GetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) {
        SDL_SetError("shader program failed to link");
        return -1;
    }
    gl_UseProgram(program);
    gl_Uniform1i(gl_GetUniformLocation(program, "surface"), 0);
    gl_GenVertexArrays(1, &vertex_array);
    gl_BindVertexArray(vertex_array);
    if (setup_frame_buffer() == 0)
        printf("brogue: presenting from a mapped buffer (%dx%d)\n",
               screen->w, screen->h);
    else
        printf("brogue: presenting from a texture\n");
    apply_zoom();
    return 0;
}

/* A rectangle of a surface the size of `screen` into the texture. */
static void upload_from(SDL_Surface *surface, const SDL_Rect *r)
{
    Uint64 t0 = SDL_GetPerformanceCounter();

    if (frame_pixels) {
        size_t row = (size_t) screen->pitch, offset;
        int y;

        for (y = r->y; y < r->y + r->h; y++) {
            offset = (size_t) y * row + (size_t) r->x * 4;
            memcpy(frame_pixels + offset, (Uint8 *) surface->pixels + offset,
                   (size_t) r->w * 4);
        }
        perf_upload += SDL_GetPerformanceCounter() - t0;
        perf_upload_px += (long) r->w * r->h;
        return;
    }
    gl_PixelStorei(GL_UNPACK_SKIP_PIXELS, r->x);
    gl_PixelStorei(GL_UNPACK_SKIP_ROWS, r->y);
    gl_TexSubImage2D(GL_TEXTURE_2D, 0, r->x, r->y, r->w, r->h, GL_RGBA,
                     GL_UNSIGNED_BYTE, surface->pixels);
    perf_upload += SDL_GetPerformanceCounter() - t0;
    perf_upload_px += (long) r->w * r->h;
}

/* ---- Text and symbols for the hint bar ---------------------------------- */

/* The bar's letters are Brogue's own: the text glyphs of its tile sheet
 * (assets/tiles.png, 128x232 pixels each, white on black), averaged down to
 * the size of a cell.  Read before the game loads the sheet itself, then
 * dropped. */
#define SHEET_TILE_W 128
#define SHEET_TILE_H 232
#define SHEET_COLS 16
#define FIRST_GLYPH 32
#define LAST_GLYPH 126

/* Everything drawn here is laid out for a 1080-line screen and scaled with
 * the display: 2x at 4K, so it keeps its size on the TV.  S(n) is n pixels
 * at 1080p. */
static float ui_scale = 1;
#define S(n) ((int) ((n) * ui_scale + 0.5f))
static int cell_w = 15, cell_h = 27; /* a letter of the hint bar */
static unsigned char *glyph_cover;   /* [glyph][cell_h][cell_w] */
#define COVER(c, y, x) glyph_cover[((size_t) (c) * cell_h + (y)) * cell_w + (x)]

static int load_glyphs(void)
{
    SDL_Surface *image, *sheet;
    int c, x, y;

    ui_scale = screen->h / 1080.0f;
    cell_w = S(15);
    cell_h = S(27);
    free(glyph_cover);
    glyph_cover = calloc((size_t) (LAST_GLYPH + 1) * cell_h * cell_w, 1);
    if (!glyph_cover)
        return -1;
    image = IMG_Load("/app0/assets/tiles.png");
    if (!image)
        return -1;
    sheet = SDL_ConvertSurfaceFormat(image, SDL_PIXELFORMAT_ARGB8888, 0);
    SDL_FreeSurface(image);
    if (!sheet)
        return -1;
    for (c = FIRST_GLYPH; c <= LAST_GLYPH; c++) {
        int column = c % SHEET_COLS, row = c / SHEET_COLS;

        for (y = 0; y < cell_h; y++) {
            for (x = 0; x < cell_w; x++) {
                /* the source pixels that fall in this cell */
                int x0 = x * SHEET_TILE_W / cell_w;
                int x1 = (x + 1) * SHEET_TILE_W / cell_w;
                int y0 = y * SHEET_TILE_H / cell_h;
                int y1 = (y + 1) * SHEET_TILE_H / cell_h;
                unsigned sum = 0, count = 0;
                int sx, sy;

                for (sy = y0; sy < y1; sy++) {
                    const Uint32 *line = (const Uint32 *) ((Uint8 *) sheet->pixels
                        + (row * SHEET_TILE_H + sy) * sheet->pitch);

                    for (sx = x0; sx < x1; sx++, count++)
                        sum += (line[column * SHEET_TILE_W + sx] >> 8) & 0xff;
                }
                COVER(c, y, x) = count ? (unsigned char) (sum / count) : 0;
            }
        }
    }
    SDL_FreeSurface(sheet);
    return 0;
}

typedef struct { unsigned char r, g, b; } rgb;

static const rgb bar_background = { 12, 14, 24 };
static const rgb bar_text = { 220, 220, 230 };
static const rgb bar_dim = { 150, 150, 165 };

static void blend_pixel(int x, int y, rgb colour, float alpha)
{
    Uint8 *p;
    float a;

    if (x < 0 || y < 0 || x >= canvas->w || y >= canvas->h || alpha <= 0)
        return;
    a = alpha > 1 ? 1 : alpha;
    p = (Uint8 *) canvas->pixels + y * canvas->pitch + x * 4;
    p[0] = (Uint8) (p[0] + (colour.r - p[0]) * a);
    p[1] = (Uint8) (p[1] + (colour.g - p[1]) * a);
    p[2] = (Uint8) (p[2] + (colour.b - p[2]) * a);
    p[3] = 255;
}

static int draw_glyph(int x, int y, unsigned char c, rgb colour)
{
    int dx, dy;

    if (c < FIRST_GLYPH || c > LAST_GLYPH || !glyph_cover)
        return x + cell_w;
    for (dy = 0; dy < cell_h; dy++)
        for (dx = 0; dx < cell_w; dx++)
            blend_pixel(x + dx, y + dy, colour, COVER(c, dy, dx) / 255.0f);
    return x + cell_w;
}

static int text_width(const char *s)
{
    return (int) strlen(s) * cell_w;
}

static int draw_text(int x, int y, const char *s, rgb colour)
{
    while (*s)
        x = draw_glyph(x, y, (unsigned char) *s++, colour);
    return x;
}

/* The DualSense's face buttons, drawn as outlines in their PlayStation
 * colours inside a square box of cell_h pixels. */
enum symbol { S_CROSS, S_CIRCLE, S_SQUARE, S_TRIANGLE };

static float clampf(float v, float lo, float hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

static float segment_distance(float px, float py, float ax, float ay,
                              float bx, float by)
{
    float vx = bx - ax, vy = by - ay;
    float t = clampf(((px - ax) * vx + (py - ay) * vy) / (vx * vx + vy * vy),
                     0, 1);
    float dx = px - (ax + vx * t), dy = py - (ay + vy * t);

    return sqrtf(dx * dx + dy * dy);
}

static void draw_symbol(int x, int y, enum symbol symbol, rgb colour)
{
    const float size = (float) cell_h, centre = size / 2, stroke = 2.6f * ui_scale;
    const float r = size * 0.36f;
    int px, py, sx, sy;

    for (py = 0; py < cell_h; py++) {
        for (px = 0; px < cell_h; px++) {
            float cover = 0;

            /* 3x3 samples per pixel for smooth edges */
            for (sy = 0; sy < 3; sy++) {
                for (sx = 0; sx < 3; sx++) {
                    float fx = px + (sx + 0.5f) / 3 - centre;
                    float fy = py + (sy + 0.5f) / 3 - centre;
                    float d;

                    switch (symbol) {
                    case S_CIRCLE:
                        d = fabsf(sqrtf(fx * fx + fy * fy) - r);
                        break;
                    case S_SQUARE: {
                        float qx = fabsf(fx) - r * 0.92f;
                        float qy = fabsf(fy) - r * 0.92f;
                        float ox = qx > 0 ? qx : 0, oy = qy > 0 ? qy : 0;
                        float inside = qx > qy ? qx : qy;

                        d = fabsf(sqrtf(ox * ox + oy * oy)
                                  + (inside < 0 ? inside : 0));
                        break;
                    }
                    case S_TRIANGLE: {
                        /* an upward triangle: three segments */
                        float top = -r * 1.05f, base = r * 0.78f, half = r * 1.05f;
                        float d1 = segment_distance(fx, fy, 0, top, -half, base);
                        float d2 = segment_distance(fx, fy, 0, top, half, base);
                        float d3 = segment_distance(fx, fy, -half, base, half, base);

                        d = d1 < d2 ? d1 : d2;
                        d = d < d3 ? d : d3;
                        break;
                    }
                    default: { /* S_CROSS */
                        float d1 = segment_distance(fx, fy, -r, -r, r, r);
                        float d2 = segment_distance(fx, fy, -r, r, r, -r);

                        d = d1 < d2 ? d1 : d2;
                        break;
                    }
                    }
                    if (d < stroke / 2)
                        cover += 1;
                }
            }
            blend_pixel(x + px, y + py, colour, cover / 9.0f);
        }
    }
}

/* A button named in words (L1, D-pad, Options): a rounded outline round it,
 * 2 pixels wide at the sides and 1 at the top and bottom at 1080p. */
static int draw_badge(int x, int y, const char *label, rgb colour)
{
    int w = text_width(label) + S(14), h = cell_h + S(2);
    float side = 2 * ui_scale, edge = ui_scale, radius = 3 * ui_scale;
    float hx = w / 2.0f, hy = h / 2.0f;
    int px, py;

    y -= S(1);
    for (py = 0; py < h; py++) {
        for (px = 0; px < w; px++) {
            /* distance inside the rounded box, and the stroke there */
            float fx = fabsf(px + 0.5f - hx), fy = fabsf(py + 0.5f - hy);
            float qx = fx - (hx - radius), qy = fy - (hy - radius);
            float ox = qx > 0 ? qx : 0, oy = qy > 0 ? qy : 0;
            float d = sqrtf(ox * ox + oy * oy) + SDL_min(SDL_max(qx, qy), 0) - radius;
            float stroke = hx - fx < hy - fy ? side : edge; /* the nearer edge's */
            float cover = clampf(SDL_min(0.5f - d, stroke + d + 0.5f), 0, 1);

            blend_pixel(x + px, y + py, colour, cover * 0.9f);
        }
    }
    draw_text(x + S(7), y + S(2), label, colour);
    return x + w;
}

/* ---- The controls: one table ----------------------------------------------- */

/* DualSense button indices from SDL's PS5 joystick driver (btn_map in
 * src/joystick/ps5/SDL_ps5joystick.c); its axes are the two sticks, then
 * the triggers. */
enum {
    B_CROSS = 0, B_CIRCLE, B_SQUARE, B_TRIANGLE, B_TOUCHPAD, B_SHARE,
    B_OPTIONS, B_L3, B_R3, B_L1, B_R1, B_UP, B_DOWN, B_LEFT, B_RIGHT,
    B_L2, B_R2, B_COUNT
};
enum { AXIS_LX, AXIS_LY, AXIS_RX, AXIS_RY };

static const char *const button_names[B_COUNT] = {
    "Cross", "Circle", "Square", "Triangle", "Touchpad", "Create", "Options",
    "L3", "R3", "L1", "R1", "Up", "Down", "Left", "Right", "L2", "R2",
};

/* A wheel: held on its button, a slice is pointed at with a stick and done
 * when the button is let go.  Slices go clockwise from the top. */
struct slice { const char *name; SDL_Keycode key; };
struct wheel { const char *title; int count; struct slice slices[8]; };

/* What can be done with an item; each then asks which one.  The inventory
 * is at the top (naming an item is in its details there); pairs sit side by
 * side: throw and re-throw, remove and equip.  Eight slices, one for each
 * way a stick points. */
static const struct wheel item_wheel = { "Items", 8, {
    { "Inventory", 'i' }, { "Apply", 'a' }, { "Throw", 't' },
    { "Re-throw", 'T' }, { "Drop", 'd' }, { "Swap gear", 'w' },
    { "Remove", 'r' }, { "Equip", 'e' },
} };
/* Letting time pass.  A side slice has room for about eleven characters
 * between the hub and the rim; longer names reach into the hub. */
static const struct wheel rest_wheel = { "Rest", 4, {
    { "Rest a turn", 'z' }, { "Search x5", PAD_CONTROL_KEY('s') },
    { "Rest until better", 'Z' }, { "Autopilot", 'A' },
} };

#define IN(context) (1u << (context))
#define C_MAP IN(CONTEXT_MAP)
#define C_CURSOR IN(CONTEXT_CURSOR)
#define C_AIM IN(CONTEXT_AIM)
#define C_POINT (C_CURSOR | C_AIM)
#define C_BUTTONS IN(CONTEXT_BUTTONS)
#define C_ACK IN(CONTEXT_ACKNOWLEDGE)
#define C_TEXT IN(CONTEXT_TEXT)
#define C_DEATH IN(CONTEXT_DEATH)
#define C_ANY (~0u)

/* What a button does, for what Brogue is asking.  The first row with the
 * button and the context is the one: the button sends `key` (on a tap, if
 * the row has a wheel), the hint bar shows `hint` (under `badge`, or the
 * button's name), and the controls page (R3) shows `help` for the dungeon's
 * rows.  The bar lists a context's hints in the order of this table. */
struct binding {
    int button;
    unsigned contexts;
    SDL_Keycode key;
    const char *hint;
    const char *help;
    const struct wheel *wheel;
    const char *badge;
};

static const struct binding bindings[] = {
    /* The dungeon.  Face buttons act on the world around you; L2 is your
     * items, R2 time passing, L1 and R1 the stairs, Options the game. */
    { B_CROSS,    C_MAP, SDLK_RETURN, "Look",
      "look at a place; again to travel there" },
    { B_SQUARE,   C_MAP, 'x', "Explore", "explore until something comes up" },
    { B_TRIANGLE, C_MAP, 's', "Search", "search for secrets (hold: keep on)" },
    { B_L2,       C_MAP, 'i', "Inventory", "the item wheel; let go: your inventory",
      &item_wheel },
    { B_R2,       C_MAP, 'z', "Rest", "rest a turn; hold: the rest wheel",
      &rest_wheel },
    { B_L1,       C_MAP, '<', "Stairs", "stairs up; hold: lock the stick to diagonals",
      NULL, "L1 R1" },
    { B_R1,       C_MAP, '>', NULL, "travel to the stairs down" },
    { B_OPTIONS,  C_MAP, PAD_MENU_KEY, "Menu",
      "the game: save, quit, settings, feats" },
    { B_TOUCHPAD, C_MAP, 'M', NULL, "the messages so far" },
    { B_R3,       C_MAP | C_CURSOR, PAD_HELP_KEY, "Help", "these controls" },
    { B_CIRCLE,   C_MAP, SDLK_ESCAPE, NULL, "stop; clear a message" },
    /* Looking and aiming: the stick or the d-pad moves the cursor. */
    { B_UP,       C_CURSOR, SDLK_UP, "Move cursor", NULL, NULL, "D-pad" },
    { B_UP,       C_AIM, SDLK_UP, "Aim", NULL, NULL, "D-pad" },
    { B_CROSS,    C_CURSOR, SDLK_RETURN, "Go here" },
    { B_CROSS,    C_AIM, SDLK_RETURN, "Confirm" },
    { B_TRIANGLE, C_CURSOR, SDLK_TAB, "Next thing" },
    { B_TRIANGLE, C_AIM, SDLK_TAB, "Next target" },
    { B_CIRCLE,   C_POINT, SDLK_ESCAPE, "Cancel" },
    { B_L1,       C_POINT, '<' },
    { B_R1,       C_POINT, '>' },
    /* Menus and dialogs. */
    { B_UP,       C_BUTTONS, SDLK_UP, "Choose", NULL, NULL, "D-pad" },
    { B_CROSS,    C_BUTTONS, SDLK_RETURN, "Select" },
    { B_CIRCLE,   C_BUTTONS, SDLK_ESCAPE, "Back" },
    /* A message to dismiss; a line of text typed without the keyboard. */
    { B_CROSS,    C_ACK, SDLK_RETURN, "Continue" },
    { B_CROSS,    C_TEXT, SDLK_RETURN, "Done" },
    /* "You die...": the pack once more, then on. */
    { B_TRIANGLE, C_DEATH, 'i', "Inventory" },
    { B_CROSS,    C_DEATH, ' ', "Continue" },
    { B_CIRCLE,   C_TEXT, SDLK_ESCAPE, "Cancel" },
    /* The d-pad moves whatever there is to move; Cross and Circle are
     * Return and Escape everywhere else. */
    { B_UP,       C_MAP | C_POINT | C_BUTTONS, SDLK_UP },
    { B_DOWN,     C_MAP | C_POINT | C_BUTTONS, SDLK_DOWN },
    { B_LEFT,     C_MAP | C_POINT | C_BUTTONS, SDLK_LEFT },
    { B_RIGHT,    C_MAP | C_POINT | C_BUTTONS, SDLK_RIGHT },
    { B_CROSS,    C_ANY, SDLK_RETURN },
    { B_CIRCLE,   C_ANY, SDLK_ESCAPE },
};

/* The row for a button, for what Brogue is asking; NULL if it does nothing. */
static const struct binding *find_binding(int button, int context)
{
    size_t i;

    if (context < 0 || context >= CONTEXT_COUNT)
        return NULL;
    for (i = 0; i < SDL_arraysize(bindings); i++)
        if (bindings[i].button == button
            && (bindings[i].contexts & IN(context)))
            return &bindings[i];
    return NULL;
}

/* The controls page (R3), for printHelpScreen() (IO.c): one line per
 * command, "<button>  ****<what it does>", the **** becoming a colour. */
static int help_line(char *lines, int size, int max, int n,
                     const char *button, const char *text)
{
    if (n < max)
        snprintf(lines + (size_t) n * size, size, "%16s  ****%s", button, text);
    return n + 1;
}

int ps5ControllerHelp(char *lines, int lineSize, int maxLines)
{
    static const struct wheel *const wheels[] = { &item_wheel, &rest_wheel };
    size_t i;
    int n = 0, s;

    n = help_line(lines, lineSize, maxLines, n, "Left stick", "move or attack, diagonals too");
    n = help_line(lines, lineSize, maxLines, n, "L1 + left stick",
                  "diagonals only: hold L1, then push toward a corner");
    n = help_line(lines, lineSize, maxLines, n, "D-pad", "move or attack");
    for (i = 0; i < SDL_arraysize(bindings); i++) {
        const struct binding *b = &bindings[i];

        if (b->help && (b->contexts & C_MAP))
            n = help_line(lines, lineSize, maxLines, n,
                          button_names[b->button], b->help);
    }
    n = help_line(lines, lineSize, maxLines, n, "", "");
    for (i = 0; i < SDL_arraysize(wheels); i++) {
        char list[160] = "", name[32];
        size_t j;

        for (j = 0; j < SDL_arraysize(bindings); j++)
            if (bindings[j].wheel == wheels[i])
                break;
        snprintf(name, sizeof name, "%s wheel",
                 j < SDL_arraysize(bindings) ? button_names[bindings[j].button]
                                              : wheels[i]->title);
        for (s = 0; s < wheels[i]->count; s++) {
            if (s && s == wheels[i]->count / 2) {
                n = help_line(lines, lineSize, maxLines, n, name, list);
                list[0] = name[0] = '\0';
            }
            if (list[0])
                strncat(list, ", ", sizeof list - strlen(list) - 1);
            strncat(list, wheels[i]->slices[s].name, sizeof list - strlen(list) - 1);
        }
        n = help_line(lines, lineSize, maxLines, n, name, list);
    }
    n = help_line(lines, lineSize, maxLines, n, "",
                  "hold, choose with a stick or D-pad, release to use");
    n = help_line(lines, lineSize, maxLines, n, "",
                  "nothing chosen: L2 inventory, R2 rest; Circle cancels");
    n = help_line(lines, lineSize, maxLines, n, "", "");
    n = help_line(lines, lineSize, maxLines, n, "Looking, aiming",
                  "Cross goes there, Triangle the next thing");
    n = help_line(lines, lineSize, maxLines, n, "Menus",
                  "D-pad chooses, Cross selects, Circle goes back");
    return n < maxLines ? n : maxLines;
}

/* ---- The button hint bar ------------------------------------------------- */

struct hint {
    int symbol;             /* an enum symbol, or -1 for a named button */
    const char *button;     /* the named button */
    const char *action;
};

static const rgb symbol_colour[] = {
    [S_CROSS] = { 120, 160, 255 }, [S_CIRCLE] = { 255, 110, 110 },
    [S_SQUARE] = { 240, 130, 210 }, [S_TRIANGLE] = { 70, 220, 180 },
};
static const rgb named_colour = { 190, 190, 205 };

/* The hint bar's own context, while a wheel is shown. */
#define CONTEXT_WHEEL CONTEXT_COUNT

static int symbol_of(int button)
{
    switch (button) {
    case B_CROSS:    return S_CROSS;
    case B_CIRCLE:   return S_CIRCLE;
    case B_SQUARE:   return S_SQUARE;
    case B_TRIANGLE: return S_TRIANGLE;
    default:         return -1;
    }
}

/* The hints for a context, from the table. */
static int collect_hints(int context, struct hint *out, int max)
{
    static const struct hint wheel_hints[] = {
        { -1, "Stick/D-pad", "Choose" }, { -1, "Release", "Use" },
        { S_CIRCLE, NULL, "Cancel" },
    };
    size_t i;
    int n = 0;

    if (context == CONTEXT_WHEEL) {
        for (i = 0; i < SDL_arraysize(wheel_hints) && n < max; i++)
            out[n++] = wheel_hints[i];
        return n;
    }
    if (context < 0 || context >= CONTEXT_COUNT)
        return 0;
    for (i = 0; i < SDL_arraysize(bindings) && n < max; i++) {
        const struct binding *b = &bindings[i];

        if (!b->hint || !(b->contexts & IN(context)))
            continue;
        out[n].symbol = b->badge ? -1 : symbol_of(b->button);
        out[n].button = b->badge ? b->badge : button_names[b->button];
        out[n].action = b->hint;
        n++;
    }
    return n;
}

static int hint_context = -1;

static int hint_width(const struct hint *h)
{
    int w = h->symbol >= 0 ? cell_h : text_width(h->button) + S(14);

    return w + S(12) + text_width(h->action);
}

static void fill_rect(int x, int y, int w, int h, rgb colour)
{
    SDL_Rect r = { x, y, w, h };

    SDL_FillRect(canvas, &r, SDL_MapRGB(canvas->format, colour.r, colour.g,
                                        colour.b));
}

/* The bar for what is being asked, centred, with a rule above it. */
static void draw_hints(int context)
{
    struct hint set[16];
    const rgb rule = { 52, 58, 88 };
    int bar_height = screen->h - hint_top;
    int count = collect_hints(context, set, (int) SDL_arraysize(set));
    int gap = S(44), total = 0, i;
    int x, y = hint_top + (bar_height - cell_h) / 2 + S(1);

    fill_rect(0, hint_top, screen->w, bar_height, bar_background);
    fill_rect(0, hint_top, screen->w, S(2), rule);
    for (i = 0; i < count; i++)
        total += hint_width(&set[i]);
    if (count > 1 && total + gap * (count - 1) > screen->w - S(64))
        gap = SDL_max(S(14), (screen->w - S(64) - total) / (count - 1));
    if (count > 1)
        total += gap * (count - 1);
    x = (screen->w - total) / 2;
    for (i = 0; i < count; i++) {
        const struct hint *h = &set[i];

        if (i)
            x += gap;
        if (h->symbol >= 0) {
            draw_symbol(x, y, (enum symbol) h->symbol, symbol_colour[h->symbol]);
            x += cell_h;
        } else {
            x = draw_badge(x, y, h->button, named_colour);
        }
        x = draw_text(x + S(12), y, h->action, bar_text);
    }
}

/* ---- The wheel ------------------------------------------------------------ */

static const struct binding *held;  /* a button with a wheel, held down */
static Uint32 held_since;
static int wheel_open;              /* the wheel is up (held long enough) */
static int wheel_choice = -1;       /* the slice pointed at, or -1 */
static int wheel_redraw;            /* it changed since it was drawn */
static int wheel_shown;             /* it is on the screen */

static SDL_Rect wheel_bounds;
static int wheel_drawn_choice = -1;

/* Fill horizontal spans, so opening the wheel needs only one square root per row. */
static void fill_disc(int cx, int cy, int radius, rgb colour)
{
    for (int y = -radius; y <= radius; y++) {
        int half = (int) sqrtf((float) (radius * radius - y * y));
        fill_rect(cx - half, cy + y, 2 * half + 1, 1, colour);
    }
}

static SDL_Rect draw_wheel_slice(const struct wheel *w, int i, int selected)
{
    const rgb slice_colour = { 30, 34, 54 }, chosen_colour = { 66, 88, 178 };
    int cx = wheel_bounds.x + wheel_bounds.w / 2;
    int cy = wheel_bounds.y + wheel_bounds.h / 2;
    int radius = wheel_bounds.w / 2;
    float angle = (float) (2 * M_PI * i / w->count);
    float dx = sinf(angle), dy = cosf(angle);
    int bw = text_width(w->slices[i].name) + S(28), bh = cell_h + S(18);
    float reach = radius * 0.88f - (fabsf(dx) * bw + fabsf(dy) * bh) / 2;
    SDL_Rect badge = { cx + (int) (dx * reach) - bw / 2,
                       cy - (int) (dy * reach) - bh / 2, bw, bh };

    fill_rect(badge.x, badge.y, badge.w, badge.h, selected ? chosen_colour : slice_colour);
    draw_text(badge.x + S(14), badge.y + S(9), w->slices[i].name, selected ? bar_text : bar_dim);
    return badge;
}

/* Compose just the part of the frame covered by the wheel. */
static void draw_wheel(const struct binding *b, int choice)
{
    const struct wheel *w = b->wheel;
    const rgb rim = { 70, 78, 120 };
    int cx = screen->w / 2, cy = hint_top / 2;
    int radius = SDL_min(SDL_min(cx, cy) - S(16), S(340));
    int hub = radius * 3 / 10;

    wheel_bounds = (SDL_Rect) {cx - radius, cy - radius, 2 * radius + 1, 2 * radius + 1};
    for (int y = wheel_bounds.y; y < wheel_bounds.y + wheel_bounds.h; y++) {
        size_t offset = (size_t) y * screen->pitch + wheel_bounds.x * 4;
        memcpy((Uint8 *) compose->pixels + offset, (Uint8 *) screen->pixels + offset,
               (size_t) wheel_bounds.w * 4);
    }
    fill_disc(cx, cy, radius, rim);
    fill_disc(cx, cy, radius - S(2), bar_background);
    fill_disc(cx, cy, hub, rim);
    fill_disc(cx, cy, hub - S(2), bar_background);
    for (int i = 0; i < w->count; i++)
        draw_wheel_slice(w, i, i == choice);
    draw_text(cx - text_width(w->title) / 2, cy - cell_h, w->title, bar_text);
    draw_text(cx - text_width(button_names[b->button]) / 2, cy + S(4),
              button_names[b->button], bar_dim);
}

/* The slice a stick points at, or -1 near the middle. */
#define WHEEL_DEADZONE 18000
static int wheel_slice(int x, int y, int count)
{
    double angle;

    if ((double) x * x + (double) y * y < (double) WHEEL_DEADZONE * WHEEL_DEADZONE)
        return -1;
    angle = atan2((double) x, (double) -y); /* 0 up, clockwise */
    if (angle < 0)
        angle += 2 * M_PI;
    return (int) floor(angle / (2 * M_PI / count) + 0.5) % count;
}

/* ---- Showing frames ------------------------------------------------------- */

#ifdef PS5_SCREENSHOT
/* Debug builds: the last frame shown, readable over FTP; written whole and
 * renamed, so a reader never sees half a file.  A save takes about half a
 * second, so at most every three seconds while frames keep coming, a wheel
 * as it appears, and a frame left pending once the screen goes quiet. */
static int screenshot_pending;

static void save_screenshot(int idle)
{
    static Uint32 saved;
    static int saved_wheel;

    if (!screenshot_pending)
        return;
    if (!(idle ? !saved || SDL_TICKS_PASSED(SDL_GetTicks(), saved + 1000)
               : !saved || SDL_TICKS_PASSED(SDL_GetTicks(), saved + 3000)
                 || (wheel_shown && !saved_wheel)))
        return;
    {
        SDL_Surface *snapshot = screen;

        if (wheel_shown) {
            snapshot = SDL_ConvertSurface(screen, screen->format, 0);
            if (snapshot) {
                SDL_Rect destination = wheel_bounds;

                SDL_BlitSurface(compose, &wheel_bounds, snapshot, &destination);
            }
        }
        if (snapshot && SDL_SaveBMP(snapshot, "/data/brogue-screen.tmp") == 0)
            rename("/data/brogue-screen.tmp", "/data/brogue-screen.bmp");
        if (snapshot != screen)
            SDL_FreeSurface(snapshot);
        saved = SDL_GetTicks();
        saved_wheel = wheel_shown;
        screenshot_pending = 0;
        last_pad_read = 0; /* the save's own half second is not a gap */
    }
}
#endif

static void present(void)
{
    Uint64 t0 = SDL_GetPerformanceCounter(), t1;
    double draw = perf_frame_start ? perf_ms(t0 - perf_frame_start) : 0;

    if (frame_pixels)
        gl_MemoryBarrier(GL_CLIENT_MAPPED_BUFFER_BARRIER_BIT);
    if (display_zoom < ZOOM_MAX)
        gl_Clear(GL_COLOR_BUFFER_BIT); /* the border round the picture */
    gl_DrawArrays(GL_TRIANGLES, 0, 3);
    eglSwapBuffers(egl_display, egl_surface);
    t1 = SDL_GetPerformanceCounter();
    /* Draw time includes the uploads; logged when slow, or after a press. */
    if (PERF_LOG && (perf_input || draw + perf_ms(t1 - t0) > 25)) {
        printf("perf: frame %.1f ms (draw+upload %.1f, upload %.1f of %ld px, "
               "swap %.1f)",
               draw + perf_ms(t1 - t0), draw, perf_ms(perf_upload),
               perf_upload_px, perf_ms(t1 - t0));
        if (perf_input)
            printf(" button %d shown after %.1f ms", perf_input_button,
                   perf_ms(t1 - perf_input));
        printf("\n");
        /* the line's own write is not a gap in reading the pad */
        if (last_pad_read)
            last_pad_read += SDL_GetPerformanceCounter() - t1;
    }
    perf_input = 0;
    perf_frame_start = 0;
    perf_upload = 0;
    perf_upload_px = 0;
#ifdef PS5_SCREENSHOT
    screenshot_pending = 1;
    save_screenshot(0);
#endif
}

/* Redraw the hint bar if what is being asked has changed; true if it did. */
static int refresh_hints(void)
{
    int context = wheel_shown ? CONTEXT_WHEEL : ps5HintContext();
    SDL_Rect bar;

    if (context == hint_context)
        return 0;
    hint_context = context;
    draw_hints(context);
    bar.x = 0, bar.y = hint_top, bar.w = screen->w, bar.h = screen->h - hint_top;
    upload_from(screen, &bar);
    return 1;
}

static void show_wheel(const struct binding *b, int choice, int redraw)
{
    refresh_hints();
    canvas = compose;
    if (redraw) {
        draw_wheel(b, choice);
        upload_from(compose, &wheel_bounds);
    } else {
        if (wheel_drawn_choice >= 0) {
            SDL_Rect old = draw_wheel_slice(b->wheel, wheel_drawn_choice, 0);

            upload_from(compose, &old);
        }
        if (choice >= 0) {
            SDL_Rect next = draw_wheel_slice(b->wheel, choice, 1);

            upload_from(compose, &next);
        }
    }
    canvas = screen;
    wheel_drawn_choice = choice;
    present();
}

static void hide_wheel(void)
{
    wheel_shown = 0;
    upload_from(screen, &wheel_bounds);
    refresh_hints();
}

/* Bring the screen in step with the wheel: up, changed, or gone. */
static void sync_wheel(void);

/* ---- Brogue's SDL calls, bound here with --wrap --------------------------- */

/* tiles.c asks for a window of its own: the OpenGL one is its only one. */
SDL_Window *__wrap_SDL_CreateWindow(const char *title, int x, int y, int w,
                                    int h, Uint32 flags)
{
    (void) title, (void) x, (void) y, (void) w, (void) h, (void) flags;
    return window;
}

/* ...and a renderer for it.  ps5-opengl's SDL is built without a render
 * subsystem ("SDL not built with rendering support", even for the software
 * renderer), so the few calls tiles.c makes are answered here: a renderer is
 * just `game`, a texture a surface with a colour tint, and RenderCopy blends
 * it in. */
struct fake_texture {
    SDL_Surface *surface;       /* ARGB8888 */
    Uint8 r, g, b;              /* colour modulation */
};

static Uint8 draw_r, draw_g, draw_b;

SDL_Renderer *__wrap_SDL_CreateRenderer(SDL_Window *w, int index, Uint32 flags)
{
    (void) w, (void) index, (void) flags;
    renderer = (SDL_Renderer *) game;
    return renderer;
}

SDL_Renderer *__wrap_SDL_GetRenderer(SDL_Window *w)
{
    (void) w;
    return renderer;
}

int __wrap_SDL_SetRenderDrawBlendMode(SDL_Renderer *r, SDL_BlendMode mode)
{
    (void) r, (void) mode;
    return 0;
}

int __wrap_SDL_GetRendererInfo(SDL_Renderer *r, SDL_RendererInfo *info)
{
    (void) r;
    memset(info, 0, sizeof *info);
    info->name = "software"; /* tiles.c retains unchanged cells for this renderer. */
    info->flags = SDL_RENDERER_SOFTWARE;
    return 0;
}

int __wrap_SDL_GetRendererOutputSize(SDL_Renderer *r, int *w, int *h)
{
    (void) r;
    if (w)
        *w = game->w;
    if (h)
        *h = game->h;
    return 0;
}

int __wrap_SDL_SetRenderDrawColor(SDL_Renderer *r, Uint8 red, Uint8 green,
                                  Uint8 blue, Uint8 alpha)
{
    (void) r, (void) alpha;
    draw_r = red, draw_g = green, draw_b = blue;
    return 0;
}

static void mark_game_dirty(const SDL_Rect *rect)
{
    SDL_Rect bounds = { 0, 0, game->w, game->h };
    SDL_Rect clipped;

    if (!perf_frame_start)
        perf_frame_start = SDL_GetPerformanceCounter();

    if (!rect)
        game_dirty = bounds;
    else if (SDL_IntersectRect(rect, &bounds, &clipped))
        SDL_UnionRect(&game_dirty, &clipped, &game_dirty);
}

int __wrap_SDL_RenderClear(SDL_Renderer *r)
{
    (void) r;
    mark_game_dirty(NULL);
    return SDL_FillRect(game, NULL,
                        SDL_MapRGB(game->format, draw_r, draw_g, draw_b));
}

int __wrap_SDL_RenderFillRect(SDL_Renderer *r, const SDL_Rect *rect)
{
    (void) r;
    mark_game_dirty(rect);
    return SDL_FillRect(game, rect,
                        SDL_MapRGB(game->format, draw_r, draw_g, draw_b));
}

SDL_Texture *__wrap_SDL_CreateTextureFromSurface(SDL_Renderer *r,
                                                 SDL_Surface *surface)
{
    struct fake_texture *t = calloc(1, sizeof *t);

    (void) r;
    if (!t)
        return NULL;
    t->surface = SDL_ConvertSurfaceFormat(surface, SDL_PIXELFORMAT_ARGB8888, 0);
    if (!t->surface) {
        free(t);
        return NULL;
    }
    t->r = t->g = t->b = 255;
    return (SDL_Texture *) t;
}

int __wrap_SDL_SetTextureBlendMode(SDL_Texture *texture, SDL_BlendMode mode)
{
    (void) texture, (void) mode;
    return 0;
}

int __wrap_SDL_SetTextureColorMod(SDL_Texture *texture, Uint8 red, Uint8 green,
                                  Uint8 blue)
{
    struct fake_texture *t = (struct fake_texture *) texture;

    t->r = red, t->g = green, t->b = blue;
    return 0;
}

void __wrap_SDL_DestroyTexture(SDL_Texture *texture)
{
    struct fake_texture *t = (struct fake_texture *) texture;

    if (t) {
        SDL_FreeSurface(t->surface);
        free(t);
    }
}

/* BEGIN tinted_blend (test/ps5-blend.c checks it against the plain
 * per-pixel version, byte for byte). */
/* Blend rectangle `s` of an ARGB8888 image, tinted by (tr, tg, tb), over
 * rectangle `d` of an RGBA (bytes R, G, B, A) image, scaling by nearest
 * texel.  Pixels outside either image are skipped. */
static void tinted_blend(Uint8 *to_pixels, int to_pitch, int to_w, int to_h,
                         const Uint8 *from_pixels, int from_pitch, int from_w,
                         int from_h, Uint8 tr, Uint8 tg, Uint8 tb,
                         SDL_Rect s, SDL_Rect d)
{
    Uint8 lut_r[256], lut_g[256], lut_b[256];
    int x, y, x0, x1;

    for (x = 0; x < 256; x++) {
        lut_r[x] = (Uint8) ((unsigned) x * tr / 255);
        lut_g[x] = (Uint8) ((unsigned) x * tg / 255);
        lut_b[x] = (Uint8) ((unsigned) x * tb / 255);
    }
    /* The columns inside the destination image. */
    x0 = d.x < 0 ? -d.x : 0;
    x1 = d.x + d.w > to_w ? to_w - d.x : d.w;
    for (y = 0; y < d.h; y++) {
        int dy = d.y + y, sy = s.y + y * s.h / d.h;
        const Uint32 *from;
        Uint8 *to;

        if (dy < 0 || dy >= to_h || sy < 0 || sy >= from_h)
            continue;
        from = (const Uint32 *) (from_pixels + (size_t) sy * from_pitch);
        to = to_pixels + (size_t) dy * to_pitch + (size_t) d.x * 4;
        for (x = x0; x < x1; x++) {
            int sx = s.w == d.w ? s.x + x : s.x + x * s.w / d.w;
            Uint32 p;
            unsigned a;
            Uint8 *o;
            int c;

            if (sx < 0 || sx >= from_w)
                continue;
            p = from[sx];
            a = p >> 24;
            if (!a)
                continue;
            o = to + x * 4;
            if (a == 255) {     /* opaque: the tinted texel itself */
                o[0] = lut_r[(p >> 16) & 255];
                o[1] = lut_g[(p >> 8) & 255];
                o[2] = lut_b[p & 255];
            } else {
                c = lut_r[(p >> 16) & 255];
                o[0] = (Uint8) (o[0] + (c - o[0]) * (int) a / 255);
                c = lut_g[(p >> 8) & 255];
                o[1] = (Uint8) (o[1] + (c - o[1]) * (int) a / 255);
                c = lut_b[p & 255];
                o[2] = (Uint8) (o[2] + (c - o[2]) * (int) a / 255);
            }
            o[3] = 255;
        }
    }
}
/* END tinted_blend */

/* Blend the source rectangle of a texture, tinted, over `game`. */
int __wrap_SDL_RenderCopy(SDL_Renderer *r, SDL_Texture *texture,
                          const SDL_Rect *src, const SDL_Rect *dst)
{
    struct fake_texture *t = (struct fake_texture *) texture;
    SDL_Rect s = { 0, 0, t->surface->w, t->surface->h };
    SDL_Rect d = { 0, 0, game->w, game->h };

    (void) r;
    if (src)
        s = *src;
    if (dst)
        d = *dst;
    if (s.w <= 0 || s.h <= 0 || d.w <= 0 || d.h <= 0)
        return 0;
    mark_game_dirty(&d);
    tinted_blend(game->pixels, game->pitch, game->w, game->h,
                 t->surface->pixels, t->surface->pitch, t->surface->w,
                 t->surface->h, t->r, t->g, t->b, s, d);
    return 0;
}

/* Screenshots: the frame as ARGB8888. */
int __wrap_SDL_RenderReadPixels(SDL_Renderer *r, const SDL_Rect *rect,
                                Uint32 format, void *pixels, int pitch)
{
    int x, y;

    (void) r, (void) rect, (void) format;
    for (y = 0; y < game->h; y++) {
        const Uint8 *from = (const Uint8 *) game->pixels + y * game->pitch;
        Uint32 *to = (Uint32 *) ((Uint8 *) pixels + y * pitch);

        for (x = 0; x < game->w; x++)
            to[x] = 0xff000000u | (from[x * 4] << 16) | (from[x * 4 + 1] << 8)
                    | from[x * 4 + 2];
    }
    return 0;
}

/* The window is the display: fixed, full screen and without an icon. */
int __wrap_SDL_SetWindowFullscreen(SDL_Window *w, Uint32 flags)
{
    (void) w, (void) flags;
    return 0;
}

Uint32 __wrap_SDL_GetWindowFlags(SDL_Window *w)
{
    (void) w;
    return SDL_WINDOW_OPENGL | SDL_WINDOW_SHOWN | SDL_WINDOW_FULLSCREEN_DESKTOP;
}

void __wrap_SDL_GetWindowSize(SDL_Window *w, int *width, int *height)
{
    (void) w;
    if (width)
        *width = screen->w;
    if (height)
        *height = screen->h;
}

int __wrap_SDL_GetCurrentDisplayMode(int index, SDL_DisplayMode *mode)
{
    (void) index;
    memset(mode, 0, sizeof *mode);
    mode->format = SDL_PIXELFORMAT_ABGR8888;
    mode->w = screen->w;
    mode->h = screen->h;
    mode->refresh_rate = 60;
    return 0;
}

/* SDL without its video subsystem: the display is EGL's (open_display). */
int __real_SDL_Init(Uint32 flags);
int __wrap_SDL_Init(Uint32 flags)
{
    if (flags & SDL_INIT_VIDEO)
        flags = (flags & ~SDL_INIT_VIDEO) | SDL_INIT_EVENTS;
    return __real_SDL_Init(flags);
}

void __wrap_SDL_SetWindowSize(SDL_Window *w, int width, int height)
{
    (void) w, (void) width, (void) height;
}

void __wrap_SDL_RestoreWindow(SDL_Window *w)
{
    (void) w;
}

void __wrap_SDL_SetWindowIcon(SDL_Window *w, SDL_Surface *icon)
{
    (void) w, (void) icon;
}

/* The frame is finished: show it, with the hints under it. */
void __wrap_SDL_RenderPresent(SDL_Renderer *r)
{
    int hints_changed;

    (void) r;
    if (wheel_shown && held) {
        if (game_dirty.w) {
            upload_from(screen, &game_dirty);
            game_dirty = (SDL_Rect) {0};
            show_wheel(held, wheel_choice, 1);
        }
        return;
    }
    if (wheel_shown) {
        hide_wheel();
        hints_changed = 1;
    } else {
        hints_changed = refresh_hints();
    }
    if (!game_dirty.w && !hints_changed)
        return;
    if (game_dirty.w) {
        upload_from(screen, &game_dirty);
        game_dirty = (SDL_Rect) {0};
    }
    present();
}

/* ---- Typing: the system's on-screen keyboard (IME dialog) ---------------- */

/* As ps5-payload-dev's SDL port declares them (src/video/ps5/
 * SDL_ps5keyboard.c).  The text is UTF-16: the PS5's wchar_t is 16 bits. */
typedef struct {
    int userId;
    int type;                   /* 1: basic Latin */
    uint64_t supportedLanguages;
    int enterLabel;             /* 0: default */
    int inputMethod;            /* 0: default */
    void *filter;
    uint32_t option;
    uint32_t maxTextLength;
    uint16_t *inputTextBuffer;
    float posx, posy;
    int halign, valign;         /* 1, 1: centred */
    const uint16_t *placeholder;
    const uint16_t *title;
    int8_t reserved[16];
} ime_dialog_param;

typedef struct {
    int outcome;                /* 0 OK, 1 cancelled, 2 aborted */
    int8_t reserved[12];
} ime_dialog_result;

enum { IME_STATUS_NONE, IME_STATUS_RUNNING, IME_STATUS_FINISHED };

/* A title is not given libSceImeDialog at start, and sceKernelDlsym finds
 * none of its functions once it is loaded (0x80020003).  Instead they are
 * linked as ordinary imports, through the SDK's libSceImeDialog.so stub, and
 * the module is loaded before the first call: the console binds an import
 * at its first call, from the modules loaded by then.  Until then its
 * address reads 0, so it is called directly, never through a pointer taken
 * early (as NetHack's ps5main.c does). */
int sceKernelLoadStartModule(const char *path, size_t argc, const void *argv,
                             uint32_t flags, void *option, int *result);
/* A title's sandbox shows the system libraries under /<random word>/ */
const char *sceKernelGetFsSandboxRandomWord(void);

int sceImeDialogInit(const ime_dialog_param *param, void *extended);
int sceImeDialogGetStatus(void);
int sceImeDialogGetResult(ime_dialog_result *result);
int sceImeDialogTerm(void);

static int ime_load(void)
{
    static int state; /* 0 not tried, 1 loaded, -1 unavailable */
    const char *word = sceKernelGetFsSandboxRandomWord();
    char path[128];
    int handle;

    if (state)
        return state > 0;
    state = -1;
    snprintf(path, sizeof path, "/%s/common/lib/libSceImeDialog.sprx",
             word ? word : "system");
    handle = sceKernelLoadStartModule(path, 0, NULL, 0, NULL, NULL);
    if (handle < 0) {
        printf("brogue: cannot load the on-screen keyboard from %s "
               "(0x%08x)\n", path, (unsigned) handle);
        return 0;
    }
    printf("brogue: on-screen keyboard module loaded (0x%08x)\n",
           (unsigned) handle);
    state = 1;
    return 1;
}

/* Ask for a line of text with the on-screen keyboard, the prompt as its
 * title, for getInputTextString() (IO.c).  Returns 1 with the text in
 * answer, 0 if cancelled, -1 if the keyboard cannot open. */
int ps5TextInput(const char *prompt, const char *initial, char *answer,
                 int size)
{
    static uint16_t title[128], text[256];
    ime_dialog_param param;
    ime_dialog_result result;
    int user = -1, status, rc, i;

    if (size < 2 || !screen || !ime_load())
        return -1;
    for (i = 0; prompt[i] && i < (int) SDL_arraysize(title) - 1; i++)
        title[i] = (unsigned char) prompt[i];
    title[i] = 0;
    memset(text, 0, sizeof text);
    for (i = 0; initial && initial[i] && i < size - 1
                && i < (int) SDL_arraysize(text) - 1; i++)
        text[i] = (unsigned char) initial[i];

    memset(&param, 0, sizeof param);
    sceUserServiceGetForegroundUser(&user);
    param.userId = user;
    param.type = 1; /* basic Latin: Brogue's text is ASCII */
    param.maxTextLength = (uint32_t) SDL_min(size - 1,
                                             (int) SDL_arraysize(text) - 1);
    param.inputTextBuffer = text;
    param.posx = screen->w / 2.0f;
    param.posy = screen->h / 2.0f;
    param.halign = param.valign = 1;
    param.title = title;

    rc = sceImeDialogInit(&param, NULL);
    if (rc < 0) {
        printf("brogue: on-screen keyboard unavailable (0x%08x)\n",
               (unsigned) rc);
        return -1;
    }
    printf("brogue: on-screen keyboard open: %s\n", prompt);
    /* the system draws the keyboard over the title; keep showing the game
     * underneath until it closes */
    while ((status = sceImeDialogGetStatus()) == IME_STATUS_RUNNING) {
        present();
        sceKernelUsleep(16000);
    }
    memset(&result, 0, sizeof result);
    rc = status == IME_STATUS_FINISHED ? sceImeDialogGetResult(&result) : -1;
    sceImeDialogTerm();
    printf("brogue: on-screen keyboard closed (status %d, result 0x%08x, "
           "outcome %d)\n", status, (unsigned) rc, result.outcome);
    if (rc < 0 || result.outcome != 0)
        return 0;
    for (i = 0; text[i] && i < size - 1; i++)
        answer[i] = text[i] < 128 ? (char) text[i] : '?';
    answer[i] = '\0';
    return 1;
}

/* ---- The controller ------------------------------------------------------- */

#define STICK_DEADZONE 16000    /* pushed this far, the stick points */
#define STICK_RELEASE 13000     /* back under this, it is centred again */
#define STICK_HYSTERESIS 0.14   /* radians (8 degrees) past a slice's edge */
/* A new stick direction is sent once the stick has stayed on it this long:
 * pushed to a diagonal, one axis gets there first, and without the wait a
 * straight step (or attack) would go out before the diagonal one. */
#define STICK_SETTLE_MS 50
#define REPEAT_DELAY_MS 350
#define REPEAT_RATE_MS 110
#define MENU_REPEAT_DELAY_MS 200
#define MENU_REPEAT_RATE_MS 75
/* Held this long, a wheel button shows its wheel.  L2 and R2 are triggers:
 * an ordinary pull takes 150-250 ms, so a shorter hold would open the wheel
 * on what was meant as a tap. */
#define WHEEL_HOLD_MS 250

static SDL_mutex *rep_lock;
static SDL_Keycode rep_key;     /* key currently auto-repeating, or 0 */
static Uint32 rep_next;         /* SDL_GetTicks() of next repeat */
static int rep_source;          /* button index, or REPEAT_STICK */
static int rep_context;
static unsigned rep_button_loop;
enum { REPEAT_STICK = -1 };
static int left_x, left_y, right_x, right_y;
static SDL_Keycode stick_key;   /* the stick's key, sent and repeating */
static int stick_target = -1;   /* the direction it points (0-7), or -1 */
static int stick_waiting;       /* stick_target is to be sent... */
static Uint32 stick_send_at;    /* ...at this SDL_GetTicks() */
static int diagonal_lock;       /* L1 held: diagonal moves only */
static int diagonal_lock_used;  /* the stick moved with it: not a tap */

/* Printable characters go to Brogue as text, the rest as key presses. */
static void push_key(SDL_Keycode sym)
{
    SDL_Event e;

    memset(&e, 0, sizeof e);
    if (sym >= ' ' && sym < 127) {
        e.type = SDL_TEXTINPUT;
        e.text.text[0] = (char) sym;
        SDL_PushEvent(&e);
    } else {
        e.type = SDL_KEYDOWN;
        e.key.state = SDL_PRESSED;
        e.key.keysym.sym = sym;
        e.key.keysym.scancode = SDL_GetScancodeFromKey(sym);
        SDL_PushEvent(&e);
        e.type = SDL_KEYUP;
        e.key.state = SDL_RELEASED;
        SDL_PushEvent(&e);
    }
}

/* Held, these repeat: walking, moving the cursor or the focus, and
 * searching. */
static int repeats(SDL_Keycode k)
{
    switch (k) {
    case SDLK_UP: case SDLK_DOWN: case SDLK_LEFT: case SDLK_RIGHT:
    case 'y': case 'u': case 'b': case 'n': case 's':
        return 1;
    default:
        return 0;
    }
}

/* Where the stick moves the hero or a cursor, and so takes diagonals. */
static int eight_way(int context)
{
    return context == CONTEXT_MAP || context == CONTEXT_CURSOR
        || context == CONTEXT_AIM;
}

/* Stick directions, clockwise from up as the wheel's slices are. */
static const SDL_Keycode direction_keys[8] = {
    SDLK_UP, 'u', SDLK_RIGHT, 'n', SDLK_DOWN, 'b', SDLK_LEFT, 'y',
};

/* The direction (0-7) the left stick points, or -1 when it is centred.  It
 * goes by angle, in eight 45-degree slices where Brogue takes diagonals and
 * four 90-degree ones in menus (the letters are hotkeys there).  With L1
 * held (`diagonals`) it is four 90-degree slices around the diagonals: a
 * straight step cannot happen.  `current` is the direction it is on: it
 * stays until the stick is a few degrees past its slice's edge, or nearly
 * back in the middle, so a stick resting on an edge does not flicker. */
static int stick_direction(int x, int y, int current, int context, int diagonals)
{
    double magnitude = sqrt((double) x * x + (double) y * y);
    double angle, width, offset;
    int count, step, slice;

    if (magnitude < (current >= 0 ? STICK_RELEASE : STICK_DEADZONE))
        return -1;
    if (diagonals && eight_way(context))
        count = 4, step = 2, offset = M_PI / 4;
    else if (eight_way(context))
        count = 8, step = 1, offset = 0;
    else
        count = 4, step = 2, offset = 0;
    width = 2 * M_PI / count;
    angle = atan2((double) x, (double) -y) - offset; /* 0 up, clockwise */
    if (current >= 0 && (current - (step == 2 && offset > 0)) % step == 0) {
        double centre = (current / step) * width;
        double off = fabs(remainder(angle - centre, 2 * M_PI));

        if (off <= width / 2 + STICK_HYSTERESIS)
            return current;
    }
    angle = fmod(angle + 4 * M_PI, 2 * M_PI);
    slice = (int) floor(angle / width + 0.5) % count;
    return slice * step + (offset > 0);
}

static void stop_all_repeats(void)
{
    SDL_LockMutex(rep_lock);
    rep_key = 0;
    SDL_UnlockMutex(rep_lock);
}

/* Let go of everything, as when the controller goes away with a button
 * held: otherwise the hero would walk on forever. */
static void cancel_repeat(void)
{
    stop_all_repeats();
    left_x = left_y = right_x = right_y = 0;
    stick_key = 0;
    stick_target = -1;
    stick_waiting = 0;
    diagonal_lock = 0;
    held = NULL;
    wheel_open = 0;
}

static void start_repeat(SDL_Keycode k, int source)
{
    if (!repeats(k))
        return;

    SDL_LockMutex(rep_lock);
    rep_key = k;
    rep_source = source;
    rep_context = ps5HintContext();
    rep_button_loop = padButtonLoopGeneration;
    rep_next = SDL_GetTicks() + (rep_context == CONTEXT_BUTTONS
                                ? MENU_REPEAT_DELAY_MS : REPEAT_DELAY_MS);
    SDL_UnlockMutex(rep_lock);
}

static void stop_repeat(int source)
{
    SDL_LockMutex(rep_lock);
    if (rep_source == source)
        rep_key = 0;
    SDL_UnlockMutex(rep_lock);
}

/* Let go of the stick's key, sent or waiting. */
static void stick_stop(void)
{
    if (stick_key)
        stop_repeat(REPEAT_STICK);
    stick_key = 0;
    stick_target = -1;
    stick_waiting = 0;
}

/* The left stick moved, or L1 changed what it means: a new direction
 * waits STICK_SETTLE_MS (stick_due sends it), centred stops. */
static void stick_update(void)
{
    int direction = stick_direction(left_x, left_y, stick_target,
                                    ps5HintContext(), diagonal_lock);

    if (direction == stick_target)
        return;
    stick_stop();
    if (direction < 0)
        return;
    stick_target = direction;
    stick_waiting = 1;
    stick_send_at = SDL_GetTicks() + STICK_SETTLE_MS;
    if (diagonal_lock)
        diagonal_lock_used = 1;
}

/* Sends the stick's direction once it has settled; 1 if it did. */
static int stick_due(void)
{
    SDL_Keycode k;

    if (!stick_waiting || !SDL_TICKS_PASSED(SDL_GetTicks(), stick_send_at))
        return 0;
    stick_waiting = 0;
    k = direction_keys[stick_target];
    if (stick_target % 2 && !eight_way(ps5HintContext()))
        return 0; /* a menu came up meanwhile: no letters as hotkeys */
    stick_key = k;
    push_key(k);
    start_repeat(k, REPEAT_STICK);
    return 1;
}

/* Re-sends a held key so you can walk by holding; 1 if it did. */
static int repeat_due(void)
{
    int sent = 0;

    SDL_LockMutex(rep_lock);
    if (rep_context != ps5HintContext() || rep_button_loop != padButtonLoopGeneration)
        rep_key = 0;
    if (rep_key && SDL_TICKS_PASSED(SDL_GetTicks(), rep_next)) {
        push_key(rep_key);
        rep_next = SDL_GetTicks() + (rep_context == CONTEXT_BUTTONS
                                    ? MENU_REPEAT_RATE_MS : REPEAT_RATE_MS);
        sent = 1;
    }
    SDL_UnlockMutex(rep_lock);
    return sent;
}

/* A held wheel button: up once held long enough or a stick is pushed; the
 * slice follows the right stick, or the left one.  The choice stays when
 * the stick springs back, so letting go of both does the last one. */
static void wheel_update(int stick_moved)
{
    const struct binding *b = held;
    int choice;

    if (!b)
        return;
    if (!wheel_open) {
        if (!SDL_TICKS_PASSED(SDL_GetTicks(), held_since + WHEEL_HOLD_MS)
            && wheel_slice(right_x, right_y, 8) < 0
            && wheel_slice(left_x, left_y, 8) < 0)
            return;
        wheel_open = 1;
        wheel_choice = -1;
        wheel_redraw = 1;
    } else if (!stick_moved) {
        return;
    }
    choice = wheel_slice(right_x, right_y, b->wheel->count);
    if (choice < 0)
        choice = wheel_slice(left_x, left_y, b->wheel->count);
    if (choice >= 0 && choice != wheel_choice) {
        wheel_choice = choice;
        wheel_redraw = 1;
    }
}

static void sync_wheel(void)
{
    const struct binding *b;

    wheel_update(0);
    b = held;
    if (wheel_open && b) {
        if (wheel_redraw || !wheel_shown) {
            int opening = !wheel_shown;

            wheel_shown = 1;
            wheel_redraw = 0;
            show_wheel(b, wheel_choice, opening);
        }
    } else if (wheel_shown) {
        hide_wheel();
        present();
    }
}

/* Repeating is done from Brogue's own polling (SDL_PollEvent is wrapped at
 * link time): only after the controller's pending events have been read, so
 * a released button is never taken for a held one.  A timer thread would
 * repeat whenever a slow frame kept the release unread, and one press moved
 * twice.  An idle poll also keeps the hints and the wheel in step. */
#ifdef PS5_SCREENSHOT
static Uint32 remote_type;          /* a pad event typed over FTP */
static int SDLCALL input_filter(void *unused, SDL_Event *e);
#endif

int __real_SDL_PollEvent(SDL_Event *e);
int __wrap_SDL_PollEvent(SDL_Event *e)
{
    note_pad_read();
    while (__real_SDL_PollEvent(e)) {
#ifdef PS5_SCREENSHOT
        /* handled here, on the thread that draws, as the pad's own are */
        if (remote_type && e->type == remote_type) {
            SDL_Event pad = *(SDL_Event *) e->user.data1;

            free(e->user.data1);
            input_filter(NULL, &pad);
            continue;
        }
#endif
        return 1;
    }
    sync_wheel();
    if (stick_due() | repeat_due())
        return __real_SDL_PollEvent(e);
    if (refresh_hints())
        present();
#ifdef PS5_SCREENSHOT
    save_screenshot(1);
#endif
    return 0;
}

/* Called by Brogue's waits (sdl2-platform.c, delayUpTo) every few
 * milliseconds: read the pad, so a short press is never missed between two
 * polls, and keep the wheel, the repeat and the hints in step.  True when
 * there is input to act on, which ends the wait early. */
int ps5PumpInput(void)
{
    note_pad_read();
    SDL_PumpEvents();
    sync_wheel();
    stick_due();
    repeat_due();
    if (refresh_hints())
        present();
#ifdef PS5_SCREENSHOT
    if (remote_type
        && SDL_PeepEvents(NULL, 0, SDL_PEEKEVENT, remote_type, remote_type) > 0)
        return 1;
#endif
    return SDL_PeepEvents(NULL, 0, SDL_PEEKEVENT, SDL_KEYDOWN, SDL_TEXTINPUT) > 0;
}

static void button_down(int button)
{
    const struct binding *b;

    if (!perf_input) {
        perf_input = SDL_GetPerformanceCounter();
        perf_input_button = button;
    }

    if (held) {
        /* A wheel is held: D-pad steps through it, Circle cancels it,
         * and R3 cancels it and opens the controls. */
        if (button == B_CIRCLE || button == B_R3) {
            held = NULL;
            wheel_open = 0;
            if (button == B_CIRCLE)
                return;
        } else {
            if (button >= B_UP && button <= B_RIGHT) {
                int count = held->wheel->count;
                int step = button == B_UP || button == B_LEFT ? -1 : 1;

                wheel_open = 1;
                wheel_choice = wheel_choice < 0 ? 0 : (wheel_choice + step + count) % count;
                wheel_redraw = 1;
            }
            return;
        }
    }
    if (button == B_L1 && eight_way(ps5HintContext())) {
        /* Held, L1 locks the stick to diagonals; a tap is still the
         * stairs up, sent when it is let go. */
        diagonal_lock = 1;
        diagonal_lock_used = stick_target >= 0;
        stick_update();
        return;
    }
    b = find_binding(button, ps5HintContext());
    if (!b)
        return;
    if (b->wheel) {
        stop_all_repeats();
        stick_stop();
        held = b;
        held_since = SDL_GetTicks();
        wheel_open = 0;
        wheel_choice = -1;
        return;
    }
    push_key(b->key);
    start_repeat(b->key, button);
}

static void button_up(int button)
{
    if (held && button == held->button) {
        const struct binding *b = held;

        held = NULL;
        /* A trigger pulled slowly opens the wheel: let go with nothing
         * chosen, it is a tap after all (Circle cancels instead). */
        if (wheel_open && wheel_choice >= 0)
            push_key(b->wheel->slices[wheel_choice].key);
        else
            push_key(b->key);
        wheel_open = 0;
        return;
    }
    if (button == B_L1 && diagonal_lock) {
        const struct binding *b = find_binding(B_L1, ps5HintContext());

        diagonal_lock = 0;
        if (!diagonal_lock_used && b)
            push_key(b->key);
        stick_update();
        return;
    }
    stop_repeat(button);
}

static int SDLCALL input_filter(void *unused, SDL_Event *e)
{
    (void) unused;
    switch (e->type) {
    case SDL_JOYDEVICEADDED:
        SDL_JoystickOpen(e->jdevice.which);
        return 0;
    case SDL_JOYBUTTONDOWN:
        if (e->jbutton.button < B_COUNT)
            button_down(e->jbutton.button);
        return 0;
    case SDL_JOYBUTTONUP:
        if (e->jbutton.button < B_COUNT)
            button_up(e->jbutton.button);
        return 0;
    case SDL_JOYAXISMOTION:
        switch (e->jaxis.axis) {
        case AXIS_LX: left_x = e->jaxis.value; break;
        case AXIS_LY: left_y = e->jaxis.value; break;
        case AXIS_RX: right_x = e->jaxis.value; break;
        case AXIS_RY: right_y = e->jaxis.value; break;
        default: return 0; /* the triggers come as buttons too */
        }
        if (held) {
            /* the sticks point into the wheel: the hero stays put */
            stick_stop();
            wheel_update(1);
            return 0;
        }
        if (e->jaxis.axis == AXIS_LX || e->jaxis.axis == AXIS_LY)
            stick_update();
        return 0;
    case SDL_JOYDEVICEREMOVED:
        /* switched off or out of charge: let go of what it was holding.
         * (Not closed here: the filter can run while SDL is still walking
         * its list of joysticks.) */
        cancel_repeat();
        return 0;
    case SDL_JOYHATMOTION:
    case SDL_JOYBALLMOTION:
        return 0; /* d-pad arrives as buttons too; ignore the hat */
    default:
        return 1;
    }
}

#ifdef PS5_SCREENSHOT
/* Debug builds: type the contents of /data/brogue-input.txt, then remove
 * it, so the game can be driven over FTP.  "\n" is Return, and ^ escapes
 * the controller: ^[ Circle, ^X Cross, ^S Square, ^T Triangle, ^O Options,
 * ^P the touchpad, ^U ^D ^L ^R the d-pad, ^1 ^2 L1 and R1, ^3 ^4 L2 and R2
 * (a tap), ^5 ^6 L3 and R3; ^( ^) hold and let go of L2, ^{ ^} of R2, and
 * ^@<1-9> the right stick as a numpad direction (5: centred). */
static void remote_event(Uint32 type, int index, int value)
{
    SDL_Event e, wrapper;

    memset(&e, 0, sizeof e);
    e.type = type;
    if (type == SDL_JOYAXISMOTION) {
        e.jaxis.axis = (Uint8) index;
        e.jaxis.value = (Sint16) value;
    } else {
        e.jbutton.button = (Uint8) index;
        e.jbutton.state = type == SDL_JOYBUTTONDOWN ? SDL_PRESSED : SDL_RELEASED;
    }
    /* carried to the main thread (SDL_PollEvent), not filtered here */
    memset(&wrapper, 0, sizeof wrapper);
    wrapper.type = remote_type;
    wrapper.user.data1 = malloc(sizeof e);
    if (!wrapper.user.data1)
        return;
    memcpy(wrapper.user.data1, &e, sizeof e);
    SDL_PushEvent(&wrapper);
}

static Uint32 remote_keys(Uint32 interval, void *unused)
{
    static const struct { char code; int button; } escapes[] = {
        { '[', B_CIRCLE }, { 'X', B_CROSS }, { 'S', B_SQUARE },
        { 'T', B_TRIANGLE }, { 'O', B_OPTIONS },
        { 'P', B_TOUCHPAD }, { 'U', B_UP }, { 'D', B_DOWN },
        { 'L', B_LEFT }, { 'R', B_RIGHT }, { '1', B_L1 }, { '2', B_R1 },
        { '3', B_L2 }, { '4', B_R2 }, { '5', B_L3 }, { '6', B_R3 },
    };
    FILE *fp = fopen("/data/brogue-input.txt", "r");
    char keys[256];
    size_t n, i, e;

    (void) unused;
    if (!fp)
        return interval;
    n = fread(keys, 1, sizeof keys - 1, fp);
    fclose(fp);
    remove("/data/brogue-input.txt");
    for (i = 0; i < n; i++) {
        if (keys[i] == '^' && i + 1 < n) {
            char c = keys[++i];

            if (c == '(' || c == ')')
                remote_event(c == '(' ? SDL_JOYBUTTONDOWN : SDL_JOYBUTTONUP, B_L2, 0);
            else if (c == '{' || c == '}')
                remote_event(c == '{' ? SDL_JOYBUTTONDOWN : SDL_JOYBUTTONUP, B_R2, 0);
            else if (c == '@' && i + 1 < n && keys[i + 1] >= '1' && keys[i + 1] <= '9') {
                int d = keys[++i] - '1'; /* numpad: 0 is down-left */

                remote_event(SDL_JOYAXISMOTION, AXIS_RX, (d % 3 - 1) * 30000);
                remote_event(SDL_JOYAXISMOTION, AXIS_RY, (1 - d / 3) * 30000);
            } else
                for (e = 0; e < SDL_arraysize(escapes); e++)
                    if (escapes[e].code == c) {
                        /* the pad's own path: pressed, then released */
                        remote_event(SDL_JOYBUTTONDOWN, escapes[e].button, 0);
                        remote_event(SDL_JOYBUTTONUP, escapes[e].button, 0);
                    }
        } else if (keys[i] == '\n') {
            push_key(SDLK_RETURN);
        } else {
            push_key((unsigned char) keys[i]);
        }
    }
    return interval;
}
#endif

/* ---- Leaving --------------------------------------------------------------- */

/* Brogue has saved or ended the game: say goodbye before the title closes. */
static void farewell(int status)
{
    const char *headline = status == 0 ? "Until next time."
                                       : "Brogue has stopped.";
    SDL_Rect all;

    if (!screen)
        return;
    all.x = all.y = 0;
    all.w = screen->w;
    all.h = screen->h;
    fill_rect(0, 0, screen->w, screen->h, bar_background);
    draw_text((screen->w - text_width(headline)) / 2, screen->h / 2 - S(16),
              headline, bar_text);
    upload_from(screen, &all);
    hint_context = -2; /* no hint bar over the message */
    present();
}

/* ---- The title screen's Display menu (MainMenu.c) ------------------------ */

int ps5DisplayZoom(void)
{
    return display_zoom;
}

/* Grow or shrink the picture by `steps` of ZOOM_STEP percent; shown at once. */
int ps5ChangeDisplayZoom(int steps)
{
    int zoom = SDL_max(ZOOM_MIN, SDL_min(ZOOM_MAX, display_zoom + steps * ZOOM_STEP));

    if (zoom != display_zoom) {
        display_zoom = zoom;
        save_display_settings();
        apply_zoom();
        present();
    }
    return display_zoom;
}

/* The resolution the display runs at (its lines: 1080, 1440 or 2160). */
int ps5DisplayResolution(void)
{
    return output_h;
}

extern void writeSettingsToConfig(void);
static int brogue_started; /* its settings are loaded: safe to write them back */

/* The display mode is chosen when EGL starts, so a new resolution restarts
 * the title (about 0.6 s on the console).  Returns only if it could not. */
void ps5SetDisplayResolution(int height)
{
    static const char *const no_arguments[] = { NULL };
    int rc;

    if (height != 1080 && height != 1440 && height != 2160)
        return;
    display_height = height;
    save_display_settings();
    if (height == output_h)
        return;
    if (brogue_started)
        writeSettingsToConfig();
    printf("brogue: restarting at %dx%d\n", mode_width(height), height);
    fflush(NULL);
    rc = sceSystemServiceLoadExec("/app0/eboot.bin", no_arguments);
    printf("brogue: restart refused (rc %#x); the new resolution applies at the "
           "next start\n", rc);
}

/* Brogue calls SDL_Quit() just before exit() (sdl2-platform.c).  Doing so
 * would close the display that farewell() draws on, and the shell releases
 * everything when it closes the title: do nothing. */
void __wrap_SDL_Quit(void)
{
}

/* A native title may not exit: exit() raises SIGSYS, and returning from
 * _start faults.  The only clean ending is to ask the shell to close the
 * title, which brings the home screen back.
 *
 * Brogue reaches exit() after it has saved or ended the game.  Save the
 * settings (Brogue does so with atexit, which this does not reach), flush
 * the log, say goodbye, and ask to be closed. */
void __wrap_exit(int status)
{
    int rc;

    printf("brogue: exited (status %d) from %p; brogue_main is at %p\n",
           status, __builtin_return_address(0), (void *) brogue_main);
    if (brogue_started)
        writeSettingsToConfig();
    fflush(NULL);
    farewell(status);
    sceKernelUsleep(1500000); /* long enough to read it */
    rc = sceSystemServiceLoadExec("exit", NULL);
    printf("brogue: asked the shell to close the title (rc %#x)\n", rc);
    fflush(NULL);
    for (;;) /* the shell closes the title asynchronously */
        sceKernelUsleep(100000);
}

int main(int argc, char **argv)
{
    static char *brogue_argv[8];
    int brogue_argc = 0, i;

    /* A title has no console: Brogue's output goes to a file that can be
     * read back over FTP.  Unbuffered, so a crash loses nothing. */
    if (freopen("/data/brogue-ps5.log", "w", stdout)) {
        setvbuf(stdout, NULL, _IONBF, 0);
        dup2(fileno(stdout), fileno(stderr));
    }
    /* Brogue's error messages go to stderr: make sure they land in the log. */
    if (freopen("/data/brogue-ps5.log", "a", stderr))
        setvbuf(stderr, NULL, _IONBF, 0);
    printf("Brogue starting\n");

    SDL_SetMainReady();
    mkdir(STORAGE, 0755);
    load_display_settings();
    /* No SDL window has the focus (there is none): let the pad's events through. */
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    if (SDL_Init(SDL_INIT_EVENTS | SDL_INIT_JOYSTICK | SDL_INIT_TIMER) != 0
        || setup_presenter() != 0) {
        printf("brogue: display setup failed: %s\n", SDL_GetError());
        __wrap_exit(1);
    }
    if (load_glyphs() != 0)
        printf("brogue: no hint font: %s\n", IMG_GetError());
    rep_lock = SDL_CreateMutex();
    SDL_SetEventFilter(input_filter, NULL);
    for (i = 0; i < SDL_NumJoysticks(); i++)
        SDL_JoystickOpen(i);
#ifdef PS5_SCREENSHOT
    remote_type = SDL_RegisterEvents(1);
    if (remote_type == (Uint32) -1)
        remote_type = 0;
    SDL_AddTimer(500, remote_keys, NULL);
#endif

    brogue_argv[brogue_argc++] = "/app0/eboot.bin";
    brogue_argv[brogue_argc++] = "--full-screen";
    for (i = 1; i < argc && brogue_argc < 7; i++)
        brogue_argv[brogue_argc++] = argv[i];
    brogue_argv[brogue_argc] = NULL;
    brogue_started = 1;
    brogue_main(brogue_argc, brogue_argv);
    __wrap_exit(0);
    return 0;
}
