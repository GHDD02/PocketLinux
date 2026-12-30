"""A separate test for clear/readback and VBO drawing on the virtual device."""
import ctypes as c
from draw import gl, draw, api

raw_draw = gl.glDrawArrays
called = False


def trace(*args):
    global called
    if called:
        return raw_draw(*args)
    called = True
    buf = (c.c_ubyte * (16 * 4))()
    api(gl, 'glClearColor', None, *([c.c_float] * 4))(0, 1, 1, 1)
    gl.glClear(0x4000)
    gl.glFinish()
    gl.glReadPixels(0, 0, 16, 1, 0x1908, 0x1401, buf)
    print("READ_CLEAR", gl.glGetError(), bytes(buf[:16]).hex(), flush=True)
    raw_draw(*args)
    gl.glFinish()
    for x, y in ((0, 0), (0, 1), (64, 128), (0, 255)):
        gl.glReadPixels(x, y, 16, 1, 0x1908, 0x1401, buf)
        print("READ_SHADER", x, y, gl.glGetError(), bytes(buf[:16]).hex(), flush=True)


gl.glDrawArrays = trace
draw()
