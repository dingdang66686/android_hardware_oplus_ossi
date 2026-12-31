#!/usr/bin/env python3
"""Build the PEYM00 AIDL bridge and derive a matching ODM TFA routing file."""
import os
import subprocess
from hashlib import sha256
from pathlib import Path

root = Path(__file__).resolve().parents[4]
odm = root / 'los/lineage-24/vendor/oplus/ossi/proprietary/odm'
out = root / os.environ.get('OSSI_VIB_OUT', 'tmp/ossi-ack/stock-vib')


def checked(path, digest):
    data = (odm / path).read_bytes()
    if sha256(data).hexdigest() != digest:
        raise SystemExit(f'Unknown {path}, recheck its calibration offsets and audio ABI')
    return data


def build():
    checked('lib64/libtfavib.so', '6005536eda38fb32bad63b3a78d028c0ad461545654edabc1650598d0688f911')
    config = checked('etc/tfavib_platform.config',
                     'dabb528bb5e89fdc803aa6deddd38cc3781bfde587692f762999964cf952843b')

    # The AFE driver owns the routes. DL9 is now the speaker stream. The
    # original ALSA capture endpoint (UL5, device 14) stays unchanged.
    rows = config.splitlines(keepends=True)
    routed = b''.join(x for x in rows if not x.startswith((b'i2s_route_', b'ring_sync;')))
    routed = routed.replace(b'i2s_config;playback_device;9;', b'i2s_config;playback_device;1;')
    for row in rows:
        if row.startswith((b'waveforms;', b'waveforms_fcty;')):
            path = row.split(b';')[1].decode()
            if not (root / 'los/lineage-24/out/target/product/ossi' / path.lstrip('/')).is_file():
                raise SystemExit('Missing stock waveform ' + path)
    out.mkdir(parents=True, exist_ok=True)
    subprocess.run(['bash', Path(__file__).with_name('link.sh'), out], check=True)
    (out / 'tfavib_platform.config').write_bytes(routed)
    for name in ('vibrator', 'tfavib_platform.config'):
        print(sha256((out / name).read_bytes()).hexdigest(), out / name)


if __name__ == '__main__':
    build()
