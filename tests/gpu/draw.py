"""Render in the installed Debian Mesa, including fragment shader and readback."""
import ctypes as c
import os
import sys
import time

egl = c.CDLL("libEGL.so.1")
gl = c.CDLL("libGLESv2.so.2")
ptr, i32, u32, text = c.c_void_p, c.c_int, c.c_uint, c.c_char_p


def api(lib, name, result, *args):
    f = getattr(lib, name)
    f.restype, f.argtypes = result, args
    return f


def checked(value, step):
    if not value:
        raise RuntimeError(f"{step} EGL={egl.eglGetError():#x} GL={gl.glGetError():#x}")
    return value


def ints(*values):
    return (i32 * len(values))(*values)


def shader(kind, code):
    obj = checked(gl.glCreateShader(kind), "create shader")
    api(gl, "glShaderSource", None, u32, i32, ptr, ptr)(obj, 1, c.byref(text(code)), None)
    gl.glCompileShader(obj)
    ok = i32()
    gl.glGetShaderiv(obj, 0x8B81, c.byref(ok))
    checked(ok.value, "compile")
    return obj


def draw():
    n = 256
    display = checked(api(egl, "eglGetDisplay", ptr, ptr)(None), "display")
    checked(api(egl, "eglInitialize", u32, ptr, ptr, ptr)(display, None, None), "initialize")
    config, count = ptr(), i32()
    attrib = ints(0x3033, 1, 0x3040, 4, 0x3024, 8, 0x3023, 8, 0x3022, 8, 0x3021, 8, 0x3038)
    checked(api(egl, "eglChooseConfig", u32, ptr, ptr, ptr, i32, ptr)(
        display, attrib, c.byref(config), 1, c.byref(count)) and count.value, "choose config")
    surface = checked(api(egl, "eglCreatePbufferSurface", ptr, ptr, ptr, ptr)(
        display, config, ints(0x3057, n, 0x3056, n, 0x3038)), "surface")
    ctx = checked(api(egl, "eglCreateContext", ptr, ptr, ptr, ptr, ptr)(
        display, config, None, ints(0x3098, 3, 0x3038)), "ES3 context")
    checked(api(egl, "eglMakeCurrent", u32, ptr, ptr, ptr, ptr)(display, surface, surface, ctx), "current")
    name = api(gl, "glGetString", text, u32)
    renderer = name(0x1F01).decode()
    print("DEBIAN_GL", renderer, name(0x1F02).decode(), flush=True)
    if os.getenv("GALLIUM_DRIVER") == "virpipe" and "virgl" not in renderer.lower():
        raise RuntimeError("Mesa did not select VirGL")
    if os.getenv("GALLIUM_DRIVER") == "zink" and "zink" not in renderer.lower():
        raise RuntimeError("Mesa did not select Zink")
    program = gl.glCreateProgram()
    gl.glAttachShader(program, shader(0x8B31, b"""#version 300 es
void main() {
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}"""))
    gl.glAttachShader(program, shader(0x8B30, b"""#version 300 es
precision highp float;
uniform int phase;
out vec4 color;
void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    color = vec4(float((p.x ^ phase) & 1),float(p.y & 1),float(phase & 1),1.0);
}"""))
    gl.glLinkProgram(program)
    ok = i32()
    gl.glGetProgramiv(program, 0x8B82, c.byref(ok))
    checked(ok.value, "link")
    gl.glUseProgram(program)
    gl.glViewport(0, 0, n, n)
    phase = api(gl, "glGetUniformLocation", i32, u32, text)(program, b"phase")
    if phase < 0:
        raise RuntimeError("inactive phase")
    result = (c.c_ubyte * (n * n * 4))()
    for k in (0, 1):
        gl.glUniform1i(phase, k)
        gl.glDrawArrays(4, 0, 3)
        gl.glReadPixels(0, 0, n, n, 0x1908, 0x1401, result)
        expected = bytes(255 * v for y in range(2) for x in range(n)
                         for v in ((x ^ k) & 1, y, k, 1)) * (n // 2)
        if gl.glGetError() or bytes(result) != expected:
            raise RuntimeError(f"pixel mismatch in phase {k}")
    start = time.monotonic()
    for k in range(100):
        gl.glUniform1i(phase, k)
        gl.glDrawArrays(4, 0, 3)
    gl.glFinish()
    if gl.glGetError():
        raise RuntimeError("GL submission failed")
    print("DEBIAN_DRAW_PASS", 2*n*n, "pixels, 100 draws ms", round((time.monotonic()-start)*1000, 1), flush=True)
    egl.eglMakeCurrent(display, None, None, None)
    api(egl, "eglDestroyContext", u32, ptr, ptr)(display, ctx)
    api(egl, "eglDestroySurface", u32, ptr, ptr)(display, surface)
    api(egl, "eglTerminate", u32, ptr)(display)


if __name__ == "__main__":
    draw()
