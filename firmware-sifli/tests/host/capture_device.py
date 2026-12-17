# Capture a complete BC601 uishot from a Windows COM port, without third-party modules.
import argparse
import re
import struct
import time
import zlib
import ctypes
from ctypes import wintypes

class DCB(ctypes.Structure):
    _fields_ = [('length',wintypes.DWORD),('baud',wintypes.DWORD),('flags',wintypes.DWORD),
                ('reserved',wintypes.WORD),('xon_limit',wintypes.WORD),('xoff_limit',wintypes.WORD),
                ('byte_size',ctypes.c_ubyte),('parity',ctypes.c_ubyte),('stop_bits',ctypes.c_ubyte),
                ('xon_char',ctypes.c_char),('xoff_char',ctypes.c_char),('error_char',ctypes.c_char),
                ('eof_char',ctypes.c_char),('event_char',ctypes.c_char),('reserved2',wintypes.WORD)]
class Timeouts(ctypes.Structure):
    _fields_ = [(name,wintypes.DWORD) for name in ('interval','mult','constant','write_mult','write_constant')]
k = ctypes.WinDLL('kernel32',use_last_error=True)
k.CreateFileW.argtypes=[wintypes.LPCWSTR,wintypes.DWORD,wintypes.DWORD,ctypes.c_void_p,wintypes.DWORD,wintypes.DWORD,wintypes.HANDLE]
k.CreateFileW.restype=wintypes.HANDLE
k.GetCommState.argtypes=[wintypes.HANDLE,ctypes.POINTER(DCB)]
k.SetCommState.argtypes=[wintypes.HANDLE,ctypes.POINTER(DCB)]
k.SetCommTimeouts.argtypes=[wintypes.HANDLE,ctypes.POINTER(Timeouts)]
k.ReadFile.argtypes=[wintypes.HANDLE,ctypes.c_void_p,wintypes.DWORD,ctypes.POINTER(wintypes.DWORD),ctypes.c_void_p]
k.WriteFile.argtypes=[wintypes.HANDLE,ctypes.c_void_p,wintypes.DWORD,ctypes.POINTER(wintypes.DWORD),ctypes.c_void_p]
k.CloseHandle.argtypes=[wintypes.HANDLE]

def capture(port):
    h=k.CreateFileW('\\\\.\\'+port,0xC0000000,0,None,3,0,None)
    if h == wintypes.HANDLE(-1).value: raise ctypes.WinError(ctypes.get_last_error())
    try:
        d=DCB(); d.length=ctypes.sizeof(d)
        if not k.GetCommState(h,ctypes.byref(d)): raise ctypes.WinError(ctypes.get_last_error())
        d.baud=1000000; d.flags=1; d.byte_size=8; d.parity=0; d.stop_bits=0
        if not k.SetCommState(h,ctypes.byref(d)): raise ctypes.WinError(ctypes.get_last_error())
        t=Timeouts(0xffffffff,0,200,0,1000)
        if not k.SetCommTimeouts(h,ctypes.byref(t)): raise ctypes.WinError(ctypes.get_last_error())
        cmd=ctypes.create_string_buffer(b'uishot\r'); done=wintypes.DWORD()
        if not k.WriteFile(h,cmd,7,ctypes.byref(done),None) or done.value!=7: raise ctypes.WinError(ctypes.get_last_error())
        data=bytearray(); buf=ctypes.create_string_buffer(65536); deadline=time.monotonic()+120
        while time.monotonic()<deadline and b'FBDUMP END' not in data:
            got=wintypes.DWORD()
            if not k.ReadFile(h,buf,len(buf),ctypes.byref(got),None): raise ctypes.WinError(ctypes.get_last_error())
            data.extend(buf.raw[:got.value])
        return data
    finally:
        k.CloseHandle(h)

p = argparse.ArgumentParser()
p.add_argument('port')
p.add_argument('output')
a = p.parse_args()
data = capture(a.port)
if b'FBDUMP END' not in data:
    raise SystemExit('framebuffer capture timed out')
fb = bytearray(1024 * 758 // 2)
seen = bytearray(len(fb))
for m in re.finditer(rb'FB([0-9A-F]{6}):([0-9A-F]+)', data):
    off = int(m.group(1), 16)
    block = bytes.fromhex(m.group(2).decode('ascii'))
    if off + len(block) > len(fb):
        raise SystemExit('invalid framebuffer offset')
    fb[off:off+len(block)] = block
    seen[off:off+len(block)] = b'\1' * len(block)
if sum(seen) != len(fb):
    raise SystemExit('incomplete framebuffer: %d/%d' % (sum(seen), len(fb)))
raw = bytearray()
for y in range(1024):
    raw.append(0)
    for x in range(758):
        v = fb[(757-x)*512+y//2]
        raw.append(((v >> 4) if y & 1 else (v & 15)) * 17)
def chunk(kind, content):
    return struct.pack('>I',len(content)) + kind + content + struct.pack('>I',zlib.crc32(kind+content)&0xffffffff)
png = b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB',758,1024,8,0,0,0,0)) + chunk(b'IDAT',zlib.compress(raw,6)) + chunk(b'IEND',b'')
with open(a.output,'xb') as f: f.write(png)
print('captured %d bytes -> %s' % (len(fb),a.output))
