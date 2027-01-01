#!/usr/bin/env python3
# SPDX-FileCopyrightText: The LineageOS Project
# SPDX-License-Identifier: Apache-2.0
"""Prepare PEYM00 source inputs before Soong starts, without reading Android out/."""
import argparse
from hashlib import file_digest, sha256
from pathlib import Path
import re
import subprocess
import sys
import tempfile
from zipfile import ZipFile, BadZipFile

AUDIO = Path(__file__).resolve().parent / "audio"
SYSTEMUI = "system_ext/priv-app/SystemUI/SystemUI.apk"
ICON = "res/drawable-nodpi-v4/kgd_onscreen_fingerprint_icon_pressed_linear_white.png"
FILES = {
    "hf_sensor_io.h": "e5c901651ba2d61c20bbc837265a01e8d3395a06abafb91910e0452619519f0b",
    "audio_hw.c": "e08e3fdbb9d4105bf0fb346fc2e6c5c6a9a46fa3c26f8bc2b4f486c495b6e024",
    "ossi-eq.h": "ddf7e0f957a9da532497b670cc3db2fd26a51bd003de7137686e6501cb5eb5d9",
    "voice-gains.h": "877e52e7049d2a0e596c39c868bf93cfa3527984154e1a5a9a7cd3a2fbe47a76",
    "ossi-dot.h": "d0ace875da6da67b3b784b1e7eba3c348e838dfc49fbf4d4a46a6dd538c11ecb",
    "tfavib_platform.config": "14626203abab31f4db1e6960a021b65943785a427f90ef8c4e8850e2b812391b",
}


def check(path, digest):
    if path.resolve() != path:
        raise ValueError(f"Unexpected symlink for {path}")
    with path.open("rb") as stream:
        if file_digest(stream, "sha256").hexdigest() != digest:
            raise ValueError(f"Hash mismatch for {path}")


def route(odm):
    check(odm / "etc/tfavib_platform.config", "dabb528bb5e89fdc803aa6deddd38cc3781bfde587692f762999964cf952843b")
    check(odm / "lib64/libtfavib.so", "6005536eda38fb32bad63b3a78d028c0ad461545654edabc1650598d0688f911")
    lines = (odm / "etc/tfavib_platform.config").read_bytes().splitlines(keepends=True)
    for row in lines:
        if row.startswith((b"waveforms;", b"waveforms_fcty;")):
            rel = Path(row.split(b";")[1].decode()).relative_to("/odm")
            if ".." in rel.parts or not (odm / rel).is_file():
                raise ValueError(f"Missing TFA waveform {rel}")
    data = b"".join(x for x in lines if not x.startswith((b"i2s_route_", b"ring_sync;")))
    return data.replace(b"i2s_config;playback_device;9;", b"i2s_config;playback_device;1;")


def prepare(top, stock, dest):
    board = top / "device/oplus/ossi"
    header = top.parents[1] / "kernel_ossi_mainline/ossi-7.3/modules/hub/core/hf_sensor_io.h"
    (dest / "hf_sensor_io.h").write_bytes(header.read_bytes())
    base = top / "hardware/libhardware/modules/audio/audio_hw.c"
    check(base, "a4fdc49616db72712c35a1299f02893cb6a156f0cb6aee963b2048ae37fbb641")
    audio = dest / "audio_hw.c"
    audio.write_bytes(base.read_bytes())
    for patch in ("primary", "stock-eq", "mic", "camcorder", "board-routes", "voice-hal"):
        subprocess.run(["patch", "--batch", "--fuzz=0", audio],
                       input=(AUDIO / (patch + ".patch")).read_bytes(), check=True)
    odm = stock / "odm"
    params = odm / "etc/audio"
    amp = params / "smartpa_param"
    for script, out, args in [
        ("stock-eq.py", "ossi-eq.h", [amp / f"tfa98xx_{n}.bin" for n in ("music", "ringtone")]),
        ("voice-gains.py", "voice-gains.h", [params / "audio_param"]),
    ]:
        (dest / out).write_bytes(subprocess.check_output([sys.executable, "-B", AUDIO / script, *args]))
    (dest / "tfavib_platform.config").write_bytes(route(odm))
    voice = stock / "vendor/lib/hw/audio.primary.mt6893.so"
    check(voice, "f080b9f3f607590b00aeca4a4a043eba4d594291bde287b20629ef35591db7fa")
    symbols = subprocess.check_output(["nm", "-D", voice])
    suffixes = re.findall(rb'^ *SYM\(.*"([^"]+)"\);', (board / "board/voice-hal.h").read_bytes(), re.M)
    if not suffixes or any(b"_ZN7android18SpeechDriverNormal" + suffix not in symbols for suffix in suffixes):
        raise ValueError("Unexpected MTK speech ABI")
    check(stock / SYSTEMUI, "97dca84a2b8c569e0d7ae1021bc4c8d4af6dc41d541469a6bc4ec27e48ef4769")
    with ZipFile(stock / SYSTEMUI) as z:
        png = z.read(ICON)
    if sha256(png).hexdigest() != "b9e5fb958c2153808d5bbd2a89ac352be800df463c24e44571e292d95f073fb2":
        raise ValueError("Unexpected SystemUI icon")
    pixels = subprocess.check_output(["convert", "png:-", "-depth", "8", "BGRA:-"], input=png)
    if len(pixels) != 190 * 190 * 4:
        raise ValueError("Unexpected fingerprint icon dimensions")
    text = subprocess.check_output(["xxd", "-i", "-n", "ossi_dot"], input=pixels)
    (dest / "ossi-dot.h").write_bytes(b"static const " + text.split(b"unsigned int ossi_dot_len")[0])


def run(top, stock, dry_run):
    output = top / "device/oplus/ossi/board/derived"
    if output.resolve() != output or not (output.parent / "Android.bp").is_file():
        raise ValueError("Install the board sources in the Android tree first")
    with tempfile.TemporaryDirectory() as temp:
        stage = Path(temp)
        if stock:
            prepare(top, stock, stage)
        for name, digest in FILES.items():
            if stock:
                check(stage / name, digest)
            path = output / name
            if not stock or path.exists() or path.is_symlink():
                check(path, digest)
        if stock and not dry_run:
            output.mkdir(exist_ok=True)
            for name in FILES:
                if not (output / name).exists():
                    with (output / name).open("xb") as out:
                        out.write((stage / name).read_bytes())
    print("Verified six board source and routing inputs")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("top", type=Path)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--stock", type=Path)
    mode.add_argument("--verify", action="store_true")
    parser.add_argument("--dry-run", action="store_true")
    args = parser.parse_args()
    try:
        run(args.top.resolve(), args.stock and args.stock.resolve(), args.dry_run)
    except (OSError, KeyError, ValueError, BadZipFile, subprocess.CalledProcessError) as error:
        raise SystemExit(str(error))
