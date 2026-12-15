import ctypes, math, struct
lib = ctypes.CDLL('libasound.so.2')
lib.snd_pcm_open.argtypes = [ctypes.POINTER(ctypes.c_void_p), ctypes.c_char_p, ctypes.c_int, ctypes.c_int]
lib.snd_pcm_open.restype = ctypes.c_int
lib.snd_pcm_set_params.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_int, ctypes.c_uint, ctypes.c_uint, ctypes.c_int, ctypes.c_uint]
lib.snd_pcm_set_params.restype = ctypes.c_int
lib.snd_pcm_writei.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_ulong]
lib.snd_pcm_writei.restype = ctypes.c_long
lib.snd_pcm_drain.argtypes = [ctypes.c_void_p]; lib.snd_pcm_drain.restype = ctypes.c_int
lib.snd_pcm_close.argtypes = [ctypes.c_void_p]; lib.snd_pcm_close.restype = ctypes.c_int
lib.snd_strerror.argtypes = [ctypes.c_int]; lib.snd_strerror.restype = ctypes.c_char_p
pcm = ctypes.c_void_p()
r = lib.snd_pcm_open(ctypes.byref(pcm), b'hw:1,0', 0, 0)
print('open', r, lib.snd_strerror(r))
if r == 0:
    r = lib.snd_pcm_set_params(pcm, 2, 3, 2, 48000, 1, 200000)
    print('params', r, lib.snd_strerror(r))
    n = 48000 * 2
    buf = b''.join(struct.pack('<hh', int(12000*math.sin(2*math.pi*440*i/48000)), int(12000*math.sin(2*math.pi*440*i/48000))) for i in range(n))
    c = ctypes.create_string_buffer(buf, len(buf))
    off = 0
    while off < n:
        w = lib.snd_pcm_writei(pcm, ctypes.addressof(c) + off*4, n-off)
        if w < 0:
            print('write err', w, lib.snd_strerror(w)); break
        off += w
    print('written', off)
    print('drain', lib.snd_pcm_drain(pcm), lib.snd_strerror(lib.snd_pcm_drain(pcm)))
    print('close', lib.snd_pcm_close(pcm))
