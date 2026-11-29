#!/usr/bin/env python3
"""Extract the RomFS (level-3 IVFC data) from a .3dsx or a raw romfs blob: romfs_extract.py in out"""
import struct, os, sys
src, out = sys.argv[1], sys.argv[2]
d = open(src,'rb').read()
if d[:4] == b'3DSX':   # accept a whole .3dsx: RomFS offset is in the extended header
    hs = struct.unpack('<H', d[4:6])[0]
    assert hs >= 44, '3DSX has no extended header / RomFS'
    d = d[struct.unpack('<I', d[40:44])[0]:]
h = struct.unpack('<10I', d[:40])
_, dho, dhs, dmo, dms, fho, fhs, fmo, fms, fdo = h
dm = d[dmo:dmo+dms]; fm = d[fmo:fmo+fms]
def dname(off):
    p,s,cd,cf,nh,nl = struct.unpack('<6I', dm[off:off+24])
    return p,s,cd,cf,dm[off+24:off+24+nl].decode('utf-16le')
def fent(off):
    p,s,do,ds,nh,nl = struct.unpack('<IIQQII', fm[off:off+32])
    return p,s,do,ds,fm[off+32:off+32+nl].decode('utf-16le')
count=0
def walk(doff, path):
    global count
    p,s,cd,cf,name = dname(doff)
    here = os.path.join(path, name) if doff else path
    os.makedirs(here, exist_ok=True)
    f = cf
    while f != 0xFFFFFFFF:
        _,fs,do,ds,fn = fent(f)
        open(os.path.join(here,fn),'wb').write(d[fdo+do:fdo+do+ds]); count+=1
        f = fs
    c = cd
    while c != 0xFFFFFFFF:
        walk(c, here)
        c = dname(c)[1]
walk(0, out)
print('files', count)
