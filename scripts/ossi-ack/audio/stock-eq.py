#!/usr/bin/env python3
import sys
import hashlib

SHA256 = "d0a71223da41253a905060f352a3947122d1f024f23d058748b5db277862f041"
SIZE = 2649
HEADER = bytes.fromhex("008015")
CMD = bytes.fromhex("008200000000")


def s24(b):
    return int.from_bytes(b, "big", signed=True)


def parse(data):
    if len(data) != SIZE:
        raise ValueError("invalid file size")
    if data[:3] != HEADER:
        raise ValueError("invalid header")
    if hashlib.sha256(data).hexdigest() != SHA256:
        raise ValueError("invalid sha256")

    pos = 3
    payloads = []
    while True:
        if pos + 3 > len(data):
            raise ValueError("truncated block length")
        n = int.from_bytes(data[pos:pos + 3], "big")
        pos += 3
        if n == 0:
            if pos != len(data):
                raise ValueError("trailing data after terminator")
            break
        end = pos + 3 * n
        if end > len(data):
            raise ValueError("truncated block payload")
        payloads.append(data[pos:end])
        pos = end

    found = [p for p in payloads if p[:6] == CMD]
    if len(found) != 1:
        raise ValueError("008200 command is not unique")
    payload = found[0]
    if len(payload) != 6 + 36 * 18:
        raise ValueError("invalid 008200 payload length")

    records = []
    for i in range(36):
        off = 6 + i * 18
        v = [s24(payload[off + 3 * j:off + 3 * j + 3]) for j in range(6)]
        shift, a2, a1, b2, b1, b0 = v
        if v == [-1, 0, 0, 0, 0, 0]:
            records.append(None)
            continue
        if shift not in (0, 1):
            raise ValueError("invalid shift")
        scale = 1 << (23 - shift)
        a2 /= scale
        a1 /= scale
        b2 /= scale
        b1 /= scale
        b0 /= scale
        if not (abs(a2) < 1 and 1 - a1 - a2 > 0 and 1 + a1 - a2 > 0):
            raise ValueError("filter is not Jury stable")
        records.append([b0, b1, b2, a1, a2])

    if any(r is not None for r in records[30:]):
        raise ValueError("last 6 records must be bypass")

    banks = []
    for start in (0, 15):
        bank = [r for r in records[start:start + 15] if r is not None]
        if len(bank) != 12:
            raise ValueError("each filter bank must have 12 valid records")
        banks.append(bank)
    return banks


def main():
    if len(sys.argv) != 3:
        raise ValueError("usage: stock-eq.py music ringtone")
    with open(sys.argv[1], "rb") as f:
        music = f.read()
    with open(sys.argv[2], "rb") as f:
        ringtone = f.read()
    if music != ringtone:
        raise ValueError("music and ringtone files differ")

    banks = parse(music)
    out = ["/* SHA256: %s */" % SHA256]
    out.append("static const double ossi_eq[2][12][5] = {")
    for bi, bank in enumerate(banks):
        out.append("    {")
        for fi, coeff in enumerate(bank):
            vals = ", ".join(float(x).hex() for x in coeff)
            out.append("        {%s}%s" % (vals, "," if fi < 11 else ""))
        out.append("    }%s" % ("," if bi == 0 else ""))
    out.append("};")
    sys.stdout.write("\n".join(out) + "\n")


if __name__ == "__main__":
    try:
        main()
    except Exception as exc:
        sys.stderr.write("error: %s\n" % exc)
        sys.exit(1)
