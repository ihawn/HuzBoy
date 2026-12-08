#!/usr/bin/env python3
"""Pack every .gb (Game Boy), .min (Pokemon Mini) and .nes (NES, iNES format) in a folder into one PicoBoy ROM pack image.

A 4 KB .min is taken as the Pokemon Mini BIOS (optional: without it the free BIOS is used).

Layout (little endian), must match src/storage.h:
  header  32 bytes  magic "PBPK", u16 version=1, u16 count, u32 total_size, u32 table_crc, 16 reserved
  table   64 bytes per game (sorted by title)
  data    each ROM, 256-byte aligned
An empty folder gives a valid pack with zero games.
"""
import argparse, os, struct, sys, zlib

PACK_MAX = 0x340000          # 0x10080000 - 0x103BFFFF
SYS_GB, SYS_PM, SYS_PM_BIOS, SYS_NES = 0, 1, 2, 3
# NES mappers compiled into the firmware (src/nes_mappers.cpp)
NES_MAPPERS = (0, 1, 2, 3, 4, 7, 9, 10, 11, 66, 71)
ALIGN = 256
RAM_SIZES = {0: 0, 1: 0x800, 2: 0x2000, 3: 0x8000, 4: 0x20000, 5: 0x10000}
MBC2_TYPES = (0x05, 0x06)


def cart_title(d):
    raw = d[0x134:0x143] if d[0x143] in (0x80, 0xC0) else d[0x134:0x144]
    raw = raw.split(b'\0')[0]
    return ''.join(chr(c) if 32 <= c < 127 else '?' for c in raw).strip()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('roms_dir')
    ap.add_argument('out')
    a = ap.parse_args()

    files = sorted(f for f in os.listdir(a.roms_dir) if f.lower().endswith(('.gb', '.gbc', '.min', '.nes'))) if os.path.isdir(a.roms_dir) else []
    games = []
    for f in files:
        if f.lower().endswith('.nes'):
            d = open(os.path.join(a.roms_dir, f), 'rb').read()
            stem = os.path.splitext(f)[0]
            if len(d) < 16 or d[0:4] != b'NES\x1a':
                print('WARNING: skipping %s: no iNES header' % f)
                continue
            # same rule as InfoNES_Reset(): the high nibble counts only if header bytes 12-15 are zero
            mapper = d[6] >> 4
            if not any(d[12:16]):
                mapper |= d[7] & 0xF0
            if mapper not in NES_MAPPERS:
                print('WARNING: skipping %s: NES mapper %d is not supported (have %s)' % (f, mapper, NES_MAPPERS))
                continue
            crc = zlib.crc32(d) & 0xFFFFFFFF
            games.append(dict(file=f, data=d, title=stem[:16], gchk=crc & 0xFFFF, hchk=(crc >> 16) & 0xFF,
                              type=mapper, romc=d[4], ramc=d[5], cgb=d[6], ram=8192 if d[6] & 2 else 0,
                              sys=SYS_NES, name=stem[:26]))
            continue
        if f.lower().endswith('.min'):
            d = open(os.path.join(a.roms_dir, f), 'rb').read()
            stem = os.path.splitext(f)[0]
            if len(d) == 4096:
                games.append(dict(file=f, data=d, title='PM BIOS', gchk=0, hchk=0, type=0, romc=12, ramc=0, cgb=0,
                                  ram=0, sys=SYS_PM_BIOS, name='PM BIOS'))
                continue
            if len(d) < 0x2200 or d[0x2100:0x2102] != b'MN':
                print('WARNING: skipping %s: no Pokemon Mini header ("MN" at 0x2100)' % f)
                continue
            romc = max(13, (len(d) - 1).bit_length())
            crc = zlib.crc32(d) & 0xFFFFFFFF
            games.append(dict(file=f, data=d, title=stem[:16], gchk=crc & 0xFFFF, hchk=(crc >> 16) & 0xFF, type=0,
                              romc=romc, ramc=0, cgb=0, ram=8192, sys=SYS_PM, name=stem[:26]))
            continue
        d = open(os.path.join(a.roms_dir, f), 'rb').read()
        if len(d) < 0x150:
            print('WARNING: skipping %s: too small to be a Game Boy ROM' % f)
            continue
        if d[0x143] == 0xC0:
            print('WARNING: skipping %s: Game Boy Color only (header 0x143 = 0xC0)' % f)
            continue
        hchk = 0
        for i in range(0x134, 0x14D):
            hchk = (hchk - d[i] - 1) & 0xFF
        if hchk != d[0x14D]:
            print('WARNING: skipping %s: bad header checksum (the emulator would refuse it)' % f)
            continue
        title = cart_title(d) or os.path.splitext(f)[0][:16]
        ram = 0x200 if d[0x147] in MBC2_TYPES else RAM_SIZES.get(d[0x149], 0)
        games.append(dict(file=f, data=d, title=title[:16], gchk=(d[0x14E] << 8) | d[0x14F], hchk=d[0x14D],
                          type=d[0x147], romc=d[0x148], ramc=d[0x149], cgb=d[0x143], ram=ram,
                          name=os.path.splitext(f)[0][:26], sys=SYS_GB))
    games.sort(key=lambda g: g['title'].upper())

    table_len = 64 * len(games)
    off = 32 + table_len
    off = (off + ALIGN - 1) // ALIGN * ALIGN
    for g in games:
        g['offset'] = off
        off += len(g['data'])
        off = (off + ALIGN - 1) // ALIGN * ALIGN
    total = max(off, 32)
    if total > PACK_MAX:
        print('ERROR: games total %d KB, the ROM pack area holds %d KB. Remove some from %s.'
              % (total // 1024, PACK_MAX // 1024, a.roms_dir))
        sys.exit(1)

    table = b''.join(struct.pack('<IIIHBBBBBB17s27s', g['offset'], len(g['data']), g['ram'], g['gchk'], g['hchk'],
                                 g['type'], g['romc'], g['ramc'], g['cgb'], g['sys'],
                                 g['title'].encode('ascii'), g['name'].encode('ascii', 'replace'))
                     for g in games)
    hdr = struct.pack('<4sHHII16s', b'PBPK', 1, len(games), total, zlib.crc32(table) & 0xFFFFFFFF, b'')
    img = bytearray(b'\xFF' * total)
    img[0:32] = hdr
    img[32:32 + table_len] = table
    for g in games:
        img[g['offset']:g['offset'] + len(g['data'])] = g['data']
    # round up to a whole 4 KB sector so picotool writes clean sectors
    pad = (-len(img)) % 4096
    img += b'\xFF' * pad
    os.makedirs(os.path.dirname(os.path.abspath(a.out)), exist_ok=True)
    open(a.out, 'wb').write(img)
    for g in games:
        print('  %-3s %-16s %5d KB  RAM %6d  %s' % (('GB', 'PM', '--', 'NES')[g['sys']], g['title'], len(g['data']) // 1024, g['ram'], g['file']))
    print('pack: %d game(s), %d KB of %d KB used, %d KB free -> %s'
          % (len(games), total // 1024, PACK_MAX // 1024, (PACK_MAX - total) // 1024, a.out))


if __name__ == '__main__':
    main()
