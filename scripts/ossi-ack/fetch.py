#!/usr/bin/env python3
"""Obtain a subset of the Android CI manifest as pinned Gitiles source archives."""
import argparse
from pathlib import Path
import subprocess
import xml.etree.ElementTree as ET
import tempfile

base = Path(__file__).resolve().parents[2]
projects = {p.get('path'): p for p in ET.parse(Path(__file__).with_name('manifest_17288742.xml')).findall('project')}
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("project",choices=projects)
parser.add_argument("subdir", nargs="?", default="")
args = parser.parse_args()
p = projects[args.project]
revision = p.get('revision')
sub = args.subdir
if sub.startswith('/') or '..' in sub.split('/'):
    parser.error("Subdirectory must be relative")
directory = args.project + ('/' + sub if sub else '')
cache = base / 'tmp/ossi-ack' / (directory.replace('/', '_') + '-' + revision + '.tgz')
cache.parent.mkdir(parents=True,exist_ok=True)
dest = base / 'kernel_ossi_mainline' / directory
url = f'https://android.googlesource.com/{p.get("name")}/+archive/{revision}' + ('/' + sub if sub else '') + '.tar.gz'
if not cache.exists():
    print(url, flush=True)
    part = cache.with_suffix('.part')
    subprocess.run(['curl','-fsSL','--retry','2','--retry-all-errors','--connect-timeout','25','--speed-time','60','--speed-limit','1000','-o',part,url],check=True)
    subprocess.run(['gzip','-t',part],check=True)
    part.rename(cache)
dest.parent.mkdir(parents=True,exist_ok=True)
if dest.exists():
    raise SystemExit(f"Destination exists: {dest}")
with tempfile.TemporaryDirectory(dir=dest.parent) as stage:
    tree=Path(stage)/"source"
    tree.mkdir()
    subprocess.run(['tar','--no-same-owner','-xzf',cache,'-C',tree],check=True)
    tree.rename(dest)
print('Ready', dest)
