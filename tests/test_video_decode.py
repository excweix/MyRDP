"""Exercise the exact bundled runtime with FreeRDP 3.35's own IDR fixtures."""
import ctypes as c
import re
import sys
import subprocess, time
from pathlib import Path

root = Path(__file__).resolve().parents[1]
runtime = Path(sys.argv[1]).resolve()
build = Path(sys.argv[2]) if len(sys.argv) > 2 and sys.argv[2] != '--gpu' else root / 'build' / 'runtime'
path = build / 'source/libfreerdp/codec/test/TestFreeRDPCodecH264.c'
source = path.read_text(encoding='utf8')
dll = c.CDLL(str(runtime / "freerdp3.dll"))
if hasattr(dll, "myrdp_decode_ticks"):
    dll.myrdp_decode_ticks.restype = c.c_longlong
dll.h264_context_new.restype = c.c_void_p

def test(hevc, hardware):
    key = 'solid_idr_64x64' + ('_hevc' if hevc else '')
    fixture = source.split(key + '[] = {')[1].split('};')[0]
    data = bytes(int(s, 16) for s in re.findall(r'0x([0-9A-Fa-f]{2})', fixture))
    ctx = c.c_void_p(dll.h264_context_new(0))
    assert ctx.value
    try:
        if hevc and not dll.h264_context_set_option(ctx, 6, 1):
            print('HEVC decoder unavailable')
            return
        assert dll.h264_context_set_option(ctx, 5, int(hardware))
        assert dll.h264_context_reset(ctx, 64, 64)
        rect = (c.c_uint16*4)(0,0,64,64)
        buffer = c.create_string_buffer(64*64*4)
        before = dll.myrdp_decode_ticks() if hasattr(dll, "myrdp_decode_ticks") else None
        rc = dll.avc420_decompress(ctx,data,len(data),buffer,0x20048888,256,64,64,rect,1)
        actual = dll.h264_context_get_option(ctx,5)
        print(key, 'requested HW', hardware, 'active', actual, 'result',rc, 'pixel',buffer.raw[:4].hex(),flush=True)
        assert rc >= 0
        if before is not None:
            assert dll.myrdp_decode_ticks() > before, "decoder timer did not advance"
        for offset in range(0, len(buffer.raw), 4):
            pixel = buffer[offset:offset+3]
            assert all(abs(a-b) <= 16 for a,b in zip(pixel, (204,102,51)))
        if '--gpu' in sys.argv and not hevc:
            for i in range(3):
                end = time.monotonic() + 0.85
                while time.monotonic() < end:
                    assert dll.avc420_decompress(ctx,data,len(data),buffer,0x20048888,256,64,64,rect,1) >= 0
                subprocess.run(['nvidia-smi','--query-gpu=utilization.decoder','--format=csv,noheader'])
            print('final HW flag',dll.h264_context_get_option(ctx,5),flush=True)
        assert hardware or not actual
    finally:
        dll.h264_context_free(ctx)

for hevc in [False,True]:
    for hardware in [False,True]:
        test(hevc, hardware)

def avc444(codec, hardware):
    def fixture(name):
        block = source.split(name + '[] = {')[1].split('};')[0]
        return bytes(int(s, 16) for s in re.findall(r'0x([0-9A-Fa-f]{2})', block))
    main, aux = fixture('avc444_idr'), fixture('avc444_p')
    ctx = c.c_void_p(dll.h264_context_new(0))
    assert ctx.value
    try:
        assert dll.h264_context_set_option(ctx, 5, int(hardware))
        assert dll.h264_context_reset(ctx, 64, 64)
        rect = (c.c_uint16 * 4)(0, 0, 64, 64)
        out = c.create_string_buffer(64 * 64 * 4)
        assert dll.avc444_decompress(ctx, 0, rect, 1, main, len(main), rect, 1, aux, len(aux),
                                     out, 0x20040888, 256, 64, 64, codec) == 0
        print('AVC444', codec, 'HW', dll.h264_context_get_option(ctx, 5), out.raw[:4].hex())
        assert any(out.raw)
        return out.raw
    finally:
        dll.h264_context_free(ctx)

for codec in [14,15]:
    software, accelerated = avc444(codec, False), avc444(codec, True)
    assert max(abs(a-b) for a,b in zip(software, accelerated)) <= 16
