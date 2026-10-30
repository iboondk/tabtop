# mk-desk4.py: boot-desk4.img = boot-desk3.img (stock kernel + TWRP-derived desk ramdisk) with sbin/hw.sh and
# sbin/desk.sh replaced by the files in this folder. Header (kernel, cmdline, addresses, page size) is unchanged.
# Run from this folder: python3 -I mk-desk4.py
import gzip, sys, os, hashlib
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bootlib
b = bootlib.parse_boot('boot-desk3.img')
ents = bootlib.cpio_read(gzip.decompress(b['ramdisk']))
repl = {'sbin/hw.sh': 'hw.sh', 'sbin/desk.sh': 'desk.sh'}
for e in ents:
    if e['name'] in repl:
        new = open(repl[e['name']], 'rb').read()
        print(e['name'], len(e['data']), '->', len(new), 'changed' if new != e['data'] else 'same')
        e['data'] = new
b['ramdisk'] = gzip.compress(bootlib.cpio_write(ents), 9, mtime=0)
bootlib.make_boot(b, 'boot-desk4.img')
c = bootlib.parse_boot('boot-desk4.img')
assert c['kernel'] == b['kernel'] and c['cmdline'] == b['cmdline']
chk = {e['name']: e['data'] for e in bootlib.cpio_read(gzip.decompress(c['ramdisk']))}
assert chk['sbin/hw.sh'] == open('hw.sh', 'rb').read() and chk['sbin/desk.sh'] == open('desk.sh', 'rb').read()
print('boot-desk4.img', os.path.getsize('boot-desk4.img'), 'ramdisk', len(c['ramdisk']), 'entries', len(chk),
      'sha256', hashlib.sha256(open('boot-desk4.img', 'rb').read()).hexdigest())
