/* Minimal SDL2/GLES2 presenter for the first-run setup menu.
 *
 * It deliberately shares nothing with the game renderer: setup runs before
 * any converted asset exists, so it only uploads the 640x480 software surface
 * and rotates it onto the A30's portrait panel the same way the game does. */
#include <SDL2/SDL.h>
#include <GLES2/gl2.h>
#include <execinfo.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "rcr_setup_platform.h"

#define SURFACE_W 640
#define SURFACE_H 480

static SDL_Window *window;
static SDL_GLContext context;
static SDL_Joystick *stick;
static GLuint program, texture, vbo;
static GLint pos_attr, uv_attr, tex_uniform;
static int window_w = 480, window_h = 640;
static int portrait;
static unsigned previous_buttons;
static unsigned latched_buttons;
static int quit_seen;
static uint32_t presented_hash;
static int surface_presented;

static void setup_crash(int signal_number)
{
    void *frames[48];
    int count = backtrace(frames, 48);
    backtrace_symbols_fd(frames, count, 2);
    _exit(128 + signal_number);
}

static void install_crash_handler(void)
{
    struct sigaction action;
    memset(&action, 0, sizeof action);
    action.sa_handler = setup_crash;
    sigemptyset(&action.sa_mask);
    sigaction(SIGABRT, &action, NULL);
    sigaction(SIGSEGV, &action, NULL);
    sigaction(SIGBUS, &action, NULL);
}

static GLuint compile(GLenum type, const char *source)
{
    GLuint sh = glCreateShader(type);
    glShaderSource(sh, 1, &source, NULL);
    glCompileShader(sh);
    GLint ok = 0;
    glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024];
        GLsizei n = 0;
        glGetShaderInfoLog(sh, sizeof log, &n, log);
        fprintf(stderr, "[a30setup] shader failed: %.*s\n", (int)n, log);
        glDeleteShader(sh);
        return 0;
    }
    return sh;
}

int a30_ui_open(void)
{
    install_crash_handler();
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_JOYSTICK | SDL_INIT_TIMER) < 0) {
        fprintf(stderr, "[a30setup] SDL_Init: %s\n", SDL_GetError());
        return -1;
    }
    SDL_DisplayMode mode;
    if (SDL_GetCurrentDisplayMode(0, &mode) != 0) { mode.w = 480; mode.h = 640; }
    portrait = mode.h > mode.w;
    window_w = portrait ? 480 : 640;
    window_h = portrait ? 640 : 480;

    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    Uint32 flags = SDL_WINDOW_OPENGL | SDL_WINDOW_SHOWN;
    if (!getenv("A30_WINDOWED")) flags |= SDL_WINDOW_FULLSCREEN;
    window = SDL_CreateWindow("Retro City Rampage DX Setup", SDL_WINDOWPOS_UNDEFINED,
                              SDL_WINDOWPOS_UNDEFINED, window_w, window_h, flags);
    if (!window) {
        fprintf(stderr, "[a30setup] CreateWindow: %s\n", SDL_GetError());
        return -1;
    }
    context = SDL_GL_CreateContext(window);
    if (!context) {
        fprintf(stderr, "[a30setup] CreateContext: %s\n", SDL_GetError());
        return -1;
    }
    SDL_GL_SetSwapInterval(0);
    SDL_DisableScreenSaver();

    static const char *vs =
        "attribute vec2 a_pos;\n"
        "attribute vec2 a_uv;\n"
        "varying vec2 v_uv;\n"
        "void main(){ v_uv=a_uv; gl_Position=vec4(a_pos,0.0,1.0); }\n";
    static const char *fs =
        "precision mediump float;\n"
        "varying vec2 v_uv;\n"
        "uniform sampler2D u_tex;\n"
        "void main(){ gl_FragColor=texture2D(u_tex,v_uv); }\n";
    GLuint vert = compile(GL_VERTEX_SHADER, vs);
    GLuint frag = compile(GL_FRAGMENT_SHADER, fs);
    if (!vert || !frag) return -1;
    program = glCreateProgram();
    glAttachShader(program, vert);
    glAttachShader(program, frag);
    glBindAttribLocation(program, 0, "a_pos");
    glBindAttribLocation(program, 1, "a_uv");
    glLinkProgram(program);
    glDeleteShader(vert);
    glDeleteShader(frag);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) {
        char log[1024];
        GLsizei n = 0;
        glGetProgramInfoLog(program, sizeof log, &n, log);
        fprintf(stderr, "[a30setup] link: %.*s\n", (int)n, log);
        return -1;
    }
    pos_attr = glGetAttribLocation(program, "a_pos");
    uv_attr = glGetAttribLocation(program, "a_uv");
    tex_uniform = glGetUniformLocation(program, "u_tex");

    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, SURFACE_W, SURFACE_H, 0,
                 GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glGenBuffers(1, &vbo);
    stick = SDL_NumJoysticks() > 0 ? SDL_JoystickOpen(0) : NULL;
    if (stick) fprintf(stderr, "[a30setup] joystick: %s\n", SDL_JoystickName(stick));
    if (glGetError() != GL_NO_ERROR) {
        fprintf(stderr, "[a30setup] GL setup failed\n");
        return -1;
    }
    previous_buttons = 0;
    quit_seen = 0;
    return 0;
}

void a30_ui_present(const unsigned int *rgba)
{
    /* The game presents an OpenGL framebuffer whose texture origin is the
       bottom row; this software surface stores the top row first, so V is
       flipped to keep the panel orientation identical. */
    static const float uv_rotated[8] = { 0, 0, 0, 1, 1, 0, 1, 1 };
    static const float uv_normal[8] = { 0, 1, 1, 1, 0, 0, 1, 0 };
    static const float pos[8] = { -1, -1, 1, -1, -1, 1, 1, 1 };
    const float *uv = portrait ? uv_rotated : uv_normal;

    /* The menu only changes on input, file or percentage boundaries. Avoid
       re-uploading the 1.2 MB surface and swapping an identical frame: the
       panel keeps the last presented image. */
    uint32_t hash = 2166136261u;
    for (unsigned i = 0; i < SURFACE_W * SURFACE_H; i++) {
        hash ^= rgba[i];
        hash *= 16777619u;
    }
    if (surface_presented && hash == presented_hash) return;
    presented_hash = hash;
    surface_presented = 1;

    float verts[16];
    for (int i = 0; i < 4; i++) {
        verts[i * 4 + 0] = pos[i * 2];
        verts[i * 4 + 1] = pos[i * 2 + 1];
        verts[i * 4 + 2] = uv[i * 2];
        verts[i * 4 + 3] = uv[i * 2 + 1];
    }
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, SURFACE_W, SURFACE_H,
                    GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    glViewport(0, 0, window_w, window_h);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glClearColor(0.f, 0.f, 0.f, 1.f);
    glClear(GL_COLOR_BUFFER_BIT);
    glUseProgram(program);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, texture);
    glUniform1i(tex_uniform, 0);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof verts, verts, GL_STREAM_DRAW);
    glEnableVertexAttribArray((GLuint)pos_attr);
    glEnableVertexAttribArray((GLuint)uv_attr);
    glVertexAttribPointer((GLuint)pos_attr, 2, GL_FLOAT, GL_FALSE, 16, (void *)0);
    glVertexAttribPointer((GLuint)uv_attr, 2, GL_FLOAT, GL_FALSE, 16, (void *)8);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    SDL_GL_SwapWindow(window);
}

static unsigned held_buttons(void)
{
    SDL_Event event;
    unsigned buttons = 0;
    while (SDL_PollEvent(&event)) {
        if (event.type == SDL_QUIT) quit_seen = 1;
        if (event.type == SDL_KEYDOWN && !event.key.repeat) {
            switch (event.key.keysym.sym) {
            case SDLK_ESCAPE: quit_seen = 1; break;
            case SDLK_SPACE:
            case SDLK_RETURN:
            case SDLK_KP_ENTER: latched_buttons |= A30_INPUT_CONFIRM; break;
            case SDLK_BACKSPACE:
            case SDLK_LCTRL:
            case SDLK_RCTRL: latched_buttons |= A30_INPUT_CANCEL; break;
            case SDLK_UP: latched_buttons |= A30_INPUT_UP; break;
            case SDLK_DOWN: latched_buttons |= A30_INPUT_DOWN; break;
            default: break;
            }
        }
    }
    const Uint8 *k = SDL_GetKeyboardState(NULL);
    if (k[SDL_SCANCODE_SPACE] || k[SDL_SCANCODE_RETURN] ||
        k[SDL_SCANCODE_KP_ENTER]) buttons |= A30_INPUT_CONFIRM;
    if (k[SDL_SCANCODE_ESCAPE] || k[SDL_SCANCODE_BACKSPACE] ||
        k[SDL_SCANCODE_LCTRL] || k[SDL_SCANCODE_RCTRL]) buttons |= A30_INPUT_CANCEL;
    if (k[SDL_SCANCODE_UP]) buttons |= A30_INPUT_UP;
    if (k[SDL_SCANCODE_DOWN]) buttons |= A30_INPUT_DOWN;
    if (k[SDL_SCANCODE_LEFT]) buttons |= A30_INPUT_LEFT;
    if (k[SDL_SCANCODE_RIGHT]) buttons |= A30_INPUT_RIGHT;
    if (stick) {
        int nb = SDL_JoystickNumButtons(stick);
        /* Same mapping as the game: joystick button 1 is the A/Cross button,
           button 0 is B/Circle.  START also confirms. */
        if (nb > 0 && SDL_JoystickGetButton(stick, 0)) buttons |= A30_INPUT_CANCEL;
        if (nb > 1 && SDL_JoystickGetButton(stick, 1)) buttons |= A30_INPUT_CONFIRM;
        if (nb > 7 && SDL_JoystickGetButton(stick, 7)) buttons |= A30_INPUT_CONFIRM;
        if (nb > 11 && SDL_JoystickGetButton(stick, 11)) buttons |= A30_INPUT_UP;
        if (nb > 12 && SDL_JoystickGetButton(stick, 12)) buttons |= A30_INPUT_DOWN;
        if (nb > 13 && SDL_JoystickGetButton(stick, 13)) buttons |= A30_INPUT_LEFT;
        if (nb > 14 && SDL_JoystickGetButton(stick, 14)) buttons |= A30_INPUT_RIGHT;
        if (SDL_JoystickNumHats(stick) > 0) {
            Uint8 hat = SDL_JoystickGetHat(stick, 0);
            if (hat & SDL_HAT_UP) buttons |= A30_INPUT_UP;
            if (hat & SDL_HAT_DOWN) buttons |= A30_INPUT_DOWN;
            if (hat & SDL_HAT_LEFT) buttons |= A30_INPUT_LEFT;
            if (hat & SDL_HAT_RIGHT) buttons |= A30_INPUT_RIGHT;
        }
        if (SDL_JoystickNumAxes(stick) >= 2) {
            int x = SDL_JoystickGetAxis(stick, 0);
            int y = SDL_JoystickGetAxis(stick, 1);
            if (y < -20000) buttons |= A30_INPUT_UP;
            if (y > 20000) buttons |= A30_INPUT_DOWN;
            if (x < -20000) buttons |= A30_INPUT_LEFT;
            if (x > 20000) buttons |= A30_INPUT_RIGHT;
        }
    }
    return buttons;
}

unsigned a30_ui_input(void)
{
    unsigned now = held_buttons();
    unsigned pressed = (now & ~previous_buttons) | latched_buttons;
    latched_buttons = 0;
    previous_buttons = now;
    if (quit_seen) {
        quit_seen = 0;
        pressed |= A30_INPUT_QUIT;
    }
    return pressed;
}

void a30_ui_wait(int milliseconds)
{
    if (milliseconds > 0) SDL_Delay((Uint32)milliseconds);
}

unsigned long long a30_ui_millis(void)
{
    return (unsigned long long)SDL_GetTicks();
}

void a30_ui_close(void)
{
    if (stick) { SDL_JoystickClose(stick); stick = NULL; }
    if (texture) { glDeleteTextures(1, &texture); texture = 0; }
    if (vbo) { glDeleteBuffers(1, &vbo); vbo = 0; }
    if (program) { glDeleteProgram(program); program = 0; }
    if (context) { SDL_GL_DeleteContext(context); context = NULL; }
    if (window) { SDL_DestroyWindow(window); window = NULL; }
    SDL_Quit();
}
