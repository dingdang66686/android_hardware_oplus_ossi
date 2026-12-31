#!/usr/bin/env python3
# Set the dynamic-symbol binding of the named symbols to STB_LOCAL (and
# visibility STV_HIDDEN) in an ELF64 shared object, in place. Used to stop a
# stock library from interposing its statically-linked AOSP internals onto the
# platform's newer libbinder/libutils.
import struct
import sys


def main():
    if len(sys.argv) != 4:
        sys.exit("usage: patch_dynsym.py <elf> <symbols-file> <out>")
    elf, syms_path, out = sys.argv[1], sys.argv[2], sys.argv[3]
    targets = {s for s in open(syms_path).read().split() if s}

    data = bytearray(open(elf, "rb").read())
    if data[:4] != b"\x7fELF" or data[4] != 2:
        sys.exit("not an ELF64 file")

    e_shoff = struct.unpack_from("<Q", data, 0x28)[0]
    e_shentsize = struct.unpack_from("<H", data, 0x3A)[0]
    e_shnum = struct.unpack_from("<H", data, 0x3C)[0]
    e_shstrndx = struct.unpack_from("<H", data, 0x3E)[0]

    secs = []
    for i in range(e_shnum):
        off = e_shoff + i * e_shentsize
        secs.append(struct.unpack_from("<IIQQQQIIQQ", data, off))

    shstr_off = secs[e_shstrndx][4]

    def sh_name(sh):
        start = shstr_off + sh[0]
        end = data.index(b"\0", start)
        return data[start:end].decode()

    dynsym = dynstr = None
    for sh in secs:
        n = sh_name(sh)
        if n == ".dynsym":
            dynsym = sh
        elif n == ".dynstr":
            dynstr = sh
    if dynsym is None or dynstr is None:
        sys.exit("missing .dynsym/.dynstr")

    sym_off, sym_size, sym_entsize = dynsym[4], dynsym[5], dynsym[9]
    str_off, str_size = dynstr[4], dynstr[5]
    strtab = bytes(data[str_off:str_off + str_size])

    patched = 0
    for i in range(sym_size // sym_entsize):
        off = sym_off + i * sym_entsize
        st_name = struct.unpack_from("<I", data, off)[0]
        if st_name == 0:
            continue
        end = strtab.index(b"\0", st_name)
        if strtab[st_name:end].decode() not in targets:
            continue
        st_info = data[off + 4]
        data[off + 4] = (0 << 4) | (st_info & 0x0F)  # STB_LOCAL, keep type
        data[off + 5] = 2                            # STV_HIDDEN
        patched += 1

    open(out, "wb").write(data)
    print(f"patched {patched}/{len(targets)} symbols -> {out}")


main()
