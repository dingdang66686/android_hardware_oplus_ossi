#!/usr/bin/env python3
"""PEYM00 ODM SpeechVol presets for default VoLTE receiver and handsfree."""
import sys
from pathlib import Path
from xml.etree import ElementTree as ET
base = Path(sys.argv[1])
def parse(name):
    root = ET.parse(base / (name+'_AudioParam.xml'))
    tree = {e.get('path'):e.get('param_id') for e in root.findall('ParamTree/Param')}
    return {k:{p.get('name'):p.get('value') for p in root.find('ParamUnitPool/ParamUnit[@param_id="%s"]'%v)}
            for k,v in tree.items()}
speech = parse('SpeechVol')
rows = []
for profile in ['RCV','SPK']:
    item = speech['WB,'+profile+',VoLTE']
    assert item == speech['SWB,'+profile+',VoLTE']
    gains = list(map(int,item['dl_gain'].split(',')))
    assert gains == [22,19,16,13,10,7,4]
    rows.append([int(item['ul_gain']),gains])
assert [x[0] for x in rows] == [23,27]
print('static const short voice_dl[2][7] = {')
for _,gains in rows:
    print('   {'+', '.join(str(-4*d) for d in gains)+'},')
print('};')
# Analog mic gain consists of separate codec and MD terms. The initial
# board path leaves PGA1 at 12 dB, the receiver preset, including in speaker mode.
ul = parse('VolumeGainMapUL')
assert ul['RCV']==ul['SPK_NO_ANA']
table=list(map(int,ul['RCV']['swagc_gain_map'].split(',')))
gains=[4*table[45-g] for g,_ in rows]
assert gains==[60,52]
print('static const short voice_ul[2] = {'+', '.join(map(str,gains))+'};')
