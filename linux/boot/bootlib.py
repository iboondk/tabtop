import struct, gzip, io, os
def parse_boot(path):
    d = open(path,'rb').read()
    f = struct.unpack('<8s10I16s512s32s', d[:608])
    ks, ka, rs, ra, ss, sa, ta, ps, dts = f[1],f[2],f[3],f[4],f[5],f[6],f[7],f[8],f[9]
    pg = lambda x: (x + ps - 1)//ps*ps
    o = ps
    kernel = d[o:o+ks]; o += pg(ks)
    ramdisk = d[o:o+rs]; o += pg(rs)
    second = d[o:o+ss]; o += pg(ss)
    dt = d[o:o+dts]
    return dict(kernel=kernel, ramdisk=ramdisk, second=second, dt=dt, kernel_addr=ka, ramdisk_addr=ra,
                second_addr=sa, tags_addr=ta, page=ps, cmdline=f[12].rstrip(b'\0'), name=f[11].rstrip(b'\0'), os_ver=f[10])
def make_boot(b, path):
    ps = b['page']; pg = lambda x: (x + ps - 1)//ps*ps
    hdr = struct.pack('<8s10I16s512s32s', b'ANDROID!', len(b['kernel']), b['kernel_addr'], len(b['ramdisk']), b['ramdisk_addr'],
                      len(b['second']), b['second_addr'], b['tags_addr'], ps, len(b['dt']), b['os_ver'], b['name'], b['cmdline'], b'\0'*32)
    out = hdr.ljust(ps, b'\0')
    for part in (b['kernel'], b['ramdisk'], b['second'], b['dt']):
        out += part.ljust(pg(len(part)), b'\0')
    open(path,'wb').write(out)
def cpio_read(data):
    ents = []; o = 0
    while True:
        assert data[o:o+6] == b'070701', data[o:o+6]
        v = [int(data[o+6+8*i:o+14+8*i], 16) for i in range(13)]
        ino, mode, uid, gid, nlink, mtime, fsize, dmaj, dmin, rmaj, rmin, nsize, chk = v
        o += 110
        name = data[o:o+nsize-1].decode(); o += nsize; o = (o + 3)//4*4
        body = data[o:o+fsize]; o += fsize; o = (o + 3)//4*4
        if name == 'TRAILER!!!': break
        ents.append(dict(name=name, mode=mode, uid=uid, gid=gid, mtime=mtime, rmaj=rmaj, rmin=rmin, data=body))
    return ents
def cpio_write(ents):
    out = bytearray(); ino = 1
    for e in ents:
        name = e['name'].encode() + b'\0'; body = e['data']
        out += b'070701' + b''.join(b'%08x' % x for x in (ino, e['mode'], e.get('uid',0), e.get('gid',0), 1, e.get('mtime',0),
               len(body), 0, 0, e.get('rmaj',0), e.get('rmin',0), len(name), 0))
        out += name; out += b'\0' * ((4 - (110+len(name)) % 4) % 4)
        out += body; out += b'\0' * ((4 - len(body) % 4) % 4); ino += 1
    name = b'TRAILER!!!\0'
    out += b'070701' + b''.join(b'%08x' % x for x in (0,0,0,0,1,0,0,0,0,0,0,len(name),0)) + name
    out += b'\0' * ((4 - (110+len(name)) % 4) % 4)
    return bytes(out)
