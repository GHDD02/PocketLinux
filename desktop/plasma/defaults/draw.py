"""Render in the installed Debian Mesa, including fragment shader and readback."""
import ctypes as c
import os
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
    create = api(egl, "eglCreateContext", ptr, ptr, ptr, ptr, ptr)
    ctx = create(display, config, None, ints(0x3098, 3, 0x3038))
    if not ctx:
        print("DEBIAN_ES3_UNAVAILABLE", hex(egl.eglGetError()), flush=True)
        ctx = checked(create(display, config, None, ints(0x3098, 2, 0x3038)), "ES2 context")
    checked(api(egl, "eglMakeCurrent", u32, ptr, ptr, ptr, ptr)(display, surface, surface, ctx), "current")
    name = api(gl, "glGetString", text, u32)
    renderer = name(0x1F01).decode()
    print("DEBIAN_GL", renderer, name(0x1F02).decode(), flush=True)
    if os.getenv("GALLIUM_DRIVER") == "virpipe" and "virgl" not in renderer.lower():
        raise RuntimeError("Mesa did not select VirGL")
    if os.getenv("GALLIUM_DRIVER") == "zink" and "zink" not in renderer.lower():
        raise RuntimeError("Mesa did not select Zink")
    # Use an explicit RGBA target for readback. VirGL may expose an opaque
    # or BGRA default framebuffer, independently of the EGL config.
    texture, target = u32(), u32()
    gl.glGenTextures(1, c.byref(texture))
    gl.glBindTexture(0x0DE1, texture)
    gl.glTexParameteri(0x0DE1, 0x2801, 0x2600)
    gl.glTexImage2D(0x0DE1, 0, 0x1908, n, n, 0, 0x1908, 0x1401, None)
    gl.glGenFramebuffers(1, c.byref(target))
    gl.glBindFramebuffer(0x8D40, target)
    gl.glFramebufferTexture2D(0x8D40, 0x8CE0, 0x0DE1, texture, 0)
    checked(gl.glCheckFramebufferStatus(0x8D40) == 0x8CD5, "RGBA framebuffer")
    program = gl.glCreateProgram()
    # ES 2 compatible shaders also work on higher versions. Query the actual
    # context above and never force a version unsupported by the driver.
    gl.glAttachShader(program, shader(0x8B31, b"""
attribute vec2 point;
void main() { gl_Position = vec4(point, 0.0, 1.0); }
"""))
    gl.glAttachShader(program, shader(0x8B30, b"""
precision highp float;
uniform int phase;
void main() {
    vec2 p = floor(gl_FragCoord.xy);
    gl_FragColor = vec4(mod(p.x+float(phase),2.0),mod(p.y,2.0),mod(float(phase),2.0),1.0);
}"""))
    gl.glBindAttribLocation(program, 0, b"point")
    gl.glLinkProgram(program)
    ok = i32()
    gl.glGetProgramiv(program, 0x8B82, c.byref(ok))
    checked(ok.value, "link")
    gl.glUseProgram(program)
    vertices = (c.c_float * 6)(-1, -1, 3, -1, -1, 3)
    vbo = u32()
    gl.glGenBuffers(1, c.byref(vbo))
    gl.glBindBuffer(0x8892, vbo)
    api(gl, "glBufferData", None, u32, c.c_ssize_t, ptr, u32)(0x8892, c.sizeof(vertices), vertices, 0x88E4)
    gl.glVertexAttribPointer(0, 2, 0x1406, 0, 0, None)
    gl.glEnableVertexAttribArray(0)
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
        error = gl.glGetError()
        actual = bytes(result)
        if error or actual != expected:
            offset = next((i for i, (a, b) in enumerate(zip(actual, expected)) if a != b), 0)
            raise RuntimeError(f"phase {k} error={error:#x} byte={offset} "
                               f"actual={actual[offset:offset+16].hex()} expected={expected[offset:offset+16].hex()}")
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
