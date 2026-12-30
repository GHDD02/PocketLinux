package com.pocketlinux.app;

import android.opengl.EGLConfig;
import android.opengl.EGLContext;
import android.opengl.EGLDisplay;
import android.opengl.EGLSurface;
import android.view.Surface;
import java.nio.IntBuffer;
import static android.opengl.EGL14.*;
import static android.opengl.GLES30.*;

/** One persistent desktop texture. Only the presentation thread owns this EGL context. */
final class ScreenGl implements AutoCloseable {
    private EGLDisplay display = EGL_NO_DISPLAY;
    private EGLContext context = EGL_NO_CONTEXT;
    private EGLSurface surface = EGL_NO_SURFACE;
    private int program, texture, width, height, maxSize, exactLocation;
    private boolean smooth;
    String renderer;

    // The full-screen triangle covers every pixel centre. The shared memory
    // starts with the top row, and XRGB8888 is B,G,R,X on these little-endian CPUs.
    private static final String VERTEX =
            "#version 300 es\n" +
            "out highp vec2 uv;\n" +
            "void main(){ vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);\n" +
            "uv=vec2(p.x,1.0-p.y); gl_Position=vec4(p*2.0-1.0,0.0,1.0); }";
    private static final String PIXEL =
            "#version 300 es\n" +
            "precision highp float; precision highp int; in highp vec2 uv;\n" +
            "uniform highp sampler2D screenImage; uniform bool exact; out vec4 colour;\n" +
            "void main(){ vec4 pixel=exact ? texelFetch(screenImage,ivec2(uv*vec2(textureSize(screenImage,0))),0)" +
            " : texture(screenImage,uv); colour=vec4(pixel.bgr,1.0); }";

    private static void require(boolean passed, String op) {
        if (!passed) throw new IllegalStateException(op + " EGL 0x" + Integer.toHexString(eglGetError()));
    }

    private static void check() {
        int err = glGetError();
        if (err != GL_NO_ERROR) throw new IllegalStateException("GL 0x" + Integer.toHexString(err));
    }

    private int shader(int type, String src) {
        int id = glCreateShader(type);
        glShaderSource(id, src);
        glCompileShader(id);
        int[] ok = new int[1];
        glGetShaderiv(id, GL_COMPILE_STATUS, ok, 0);
        if (ok[0] == 0) throw new IllegalStateException(glGetShaderInfoLog(id));
        glAttachShader(program, id);
        return id;
    }

    // An off-screen pbuffer is used by instrumentation to verify exact output pixels.
    void open(Surface window, int w, int h) {
        display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
        require(display != EGL_NO_DISPLAY, "display");
        int[] v = new int[2];
        require(eglInitialize(display, v, 0, v, 1), "initialize");
        EGLConfig[] configs = new EGLConfig[1];
        int[] config = {EGL_RENDERABLE_TYPE, 0x40, /* EGL_OPENGL_ES3_BIT_KHR */
                EGL_SURFACE_TYPE, window == null ? EGL_PBUFFER_BIT : EGL_WINDOW_BIT,
                EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE};
        require(eglChooseConfig(display, config, 0, configs, 0, 1, v, 0) && v[0] > 0, "ES 3 config");
        context = eglCreateContext(display, configs[0], EGL_NO_CONTEXT,
                new int[]{EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE}, 0);
        require(context != EGL_NO_CONTEXT, "context");
        surface = window == null
                ? eglCreatePbufferSurface(display, configs[0], new int[]{EGL_WIDTH, w, EGL_HEIGHT, h, EGL_NONE}, 0)
                : eglCreateWindowSurface(display, configs[0], window, new int[]{EGL_NONE}, 0);
        require(surface != EGL_NO_SURFACE, "surface");
        require(eglMakeCurrent(display, surface, surface, context), "make current");
        renderer = glGetString(GL_RENDERER);
        glGetIntegerv(GL_MAX_TEXTURE_SIZE, v, 0);
        maxSize = v[0];
        glDisable(GL_DITHER);
        glDisable(GL_BLEND);
        glClearColor(0, 0, 0, 1);
        program = glCreateProgram();
        int vert = shader(GL_VERTEX_SHADER, VERTEX), frag = shader(GL_FRAGMENT_SHADER, PIXEL);
        glLinkProgram(program);
        glGetProgramiv(program, GL_LINK_STATUS, v, 0);
        if (v[0] == 0) throw new IllegalStateException(glGetProgramInfoLog(program));
        glDeleteShader(vert);
        glDeleteShader(frag);
        glUseProgram(program);
        exactLocation = glGetUniformLocation(program, "exact");
        glGenTextures(1, v, 0);
        texture = v[0];
        glBindTexture(GL_TEXTURE_2D, texture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        filter(false);
        check();
    }

    private void filter(boolean linear) {
        smooth = linear;
        int mode = linear ? GL_LINEAR : GL_NEAREST;
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, mode);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, mode);
    }

    void upload(IntBuffer pixels, int stride, int w, int h, int[] rects, int n) {
        if (w < 1 || h < 1 || w > maxSize || h > maxSize || stride < w ||
                (long)(h - 1) * stride + w > pixels.limit())
            throw new IllegalArgumentException("Invalid desktop texture");
        glPixelStorei(GL_UNPACK_ROW_LENGTH, stride);
        if (width != w || height != h) {
            width = w;
            height = h;
            pixels.position(0);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
        } else {
            for (int i = 0; i < n; i += 4) {
                int x = rects[i], y = rects[i + 1], rw = rects[i + 2], rh = rects[i + 3];
                if (x < 0 || y < 0 || rw < 1 || rh < 1 || rw > w - x || rh > h - y)
                    throw new IllegalArgumentException("Invalid update");
                pixels.position(y * stride + x);
                glTexSubImage2D(GL_TEXTURE_2D, 0, x, y, rw, rh, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
            }
        }
        check();
    }

    void draw(int surfaceHeight, int x, int y, int w, int h, boolean linear) {
        boolean exact = w == width && h == height;
        if (smooth != (linear && !exact)) filter(linear && !exact);
        glViewport(x, surfaceHeight - y - h, w, h);
        glClear(GL_COLOR_BUFFER_BIT);
        glUniform1i(exactLocation, exact ? 1 : 0);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        check();
    }

    void swap() {
        require(eglSwapBuffers(display, surface), "swap");
    }

    @Override public void close() {
        if (display == EGL_NO_DISPLAY) return;
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (surface != EGL_NO_SURFACE) eglDestroySurface(display, surface);
        if (context != EGL_NO_CONTEXT) eglDestroyContext(display, context);
        eglTerminate(display);
        eglReleaseThread();
        display = EGL_NO_DISPLAY;
    }
}
