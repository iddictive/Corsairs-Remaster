#!/usr/bin/env python3
"""Regenerate designed fictional sea-battle samples and delivery digests."""
import hashlib
import json
import math
import random
import struct
import wave
from pathlib import Path

ASSETS = Path(__file__).resolve().parents[1] / "src/assets/audio"
RATE = 24000


def render(kind, take):
    rng = random.Random(f"sea-battle-v1/{kind}/{take}")
    phase = dict(low=0.0, middle=0.0)
    fn = math.exp
    sin = math.sin
    tau = math.tau
    hz = 1.0 + rng.uniform(-0.075, 0.075)
    duration = 1.2 if kind.startswith('motor') else .66 if kind == 'separation' else .41
    length = round(duration * RATE)
    noise = [rng.uniform(-1, 1) for _ in range(length)]
    # Periodic noise histories eliminate an audible seam in circulating motors.
    for n in range(RATE // 8):
        white = noise[n - RATE // 8]
        phase['low'] += .021 * (white - phase['low'])
        phase['middle'] += .18 * (white - phase['middle'])
    out = []
    for index, white in enumerate(noise):
        t = index / RATE
        w = t / duration
        if kind.startswith('motor'):
            blend = 0.5 - 0.5 * math.cos(tau * min(1.0, (1.0-w)*12.0))
            if w > .91667:
                white = blend * white + (1-blend) * noise[0]
        phase['low'] += .021 * (white - phase['low'])
        phase['middle'] += .18 * (white - phase['middle'])
        low, mid = phase['low'], phase['middle']
        treble = white - mid
        if kind.startswith('motor'):
            heavy = kind == 'motor-heavy'
            # All steady oscillators use integral cycles per loop; the little
            # modulation is part of the recording, not tied to weapon physics.
            root = (45 + take if heavy else 83 + 2*take) * w
            chatter = (27 + 4*take if heavy else 47 + 7*take) * w
            pulse = .7 + .18 * sin(tau * 4*w) + .12 * sin(tau * chatter)
            sample = pulse * (1.9 * (low if heavy else mid * .48) + .32*sin(tau*root) +
                              .09*sin(tau*root*2))
            # Zero-crossfade the tiny remaining boundary, not the whole loop.
            sample *= min(1.0, index/120, (length-index-1)/120)
        elif kind == 'separation':
            sample = .42*treble*fn(-t*37) + .58*sin(tau*132*hz*t)*fn(-t*14)
            for tick in (.027,.063,.092,.137):
                d=t-tick*hz
                if d > 0:
                    sample += .19*sin(tau*930*hz*d)*fn(-d*115) + .08*treble*fn(-d*74)
        elif kind.startswith('muzzle-'):
            flavor = kind.removeprefix('muzzle-')
            if flavor == 'round':
                sample = .25*treble*fn(-t*31)+.8*sin(tau*108*hz*t)*fn(-t*24)+.62*low*fn(-t*12)
            elif flavor == 'bomb':
                sample = .34*treble*fn(-t*48)+.82*sin(tau*67*hz*t)*fn(-t*18)+1.2*low*fn(-t*9)
            elif flavor == 'grape':
                sample = .67*treble*fn(-t*31)+.34*sin(tau*232*hz*t)*fn(-t*29)
                sample += sum(.14*treble*fn(-(t-d)*48) for d in (.012,.024,.039,.056) if t>d)
            else:
                sample = .31*treble*fn(-t*33)+.53*sin(tau*117*hz*t)*fn(-t*32)
                sample += sum(.4*sin(tau*1110*hz*(t-d))*fn(-(t-d)*115) for d in (.012,.035) if t>d)
            sample *= min(1., index/45, (length-index-1)/470)
        else:
            flavor = kind.removeprefix('pass-')
            shape = max(0., sin(w*math.pi)) ** (2.7 if flavor == 'grape' else 1.85)
            if flavor == 'round':
                sample = shape*(.36*mid+.51*sin(tau*hz*(1200*t-1000*t*t)))
            elif flavor == 'bomb':
                sample = shape*(.9*mid+.4*sin(tau*hz*(660*t-475*t*t))+.36*low)
            elif flavor == 'grape':
                sample = shape*treble*(.42+.32*sin(tau*hz*27*t)**2)
            else:
                sample = shape*(.45*mid+.34*sin(tau*hz*(900*t-750*t*t))+
                                .36*sin(tau*hz*35*t)**4*treble)
        out.append(sample)
    peak = max(map(abs, out))
    return struct.pack(f'<{len(out)}h', *(round(x/peak*16300) for x in out))


def main():
    manifest = ASSETS / 'manifest.json'
    metadata = json.loads(manifest.read_text())
    kinds = [f'{phase}-{ammo}' for phase in ('muzzle', 'pass')
             for ammo in ('round','bomb','grape','chain')] + ['motor-heavy','motor-light', 'separation']
    for kind in kinds:
        for take in (1,2):
            label = f'sea-{kind}-{take}.wav'
            disk = ASSETS / label
            with wave.open(str(disk), 'wb') as wav:
                wav.setparams((1,2,RATE,0,'NONE','not compressed'))
                wav.writeframes(render(kind,take))
            sha = hashlib.sha256(disk.read_bytes()).hexdigest()
            consumer = ('phonk_motor_' + kind.split('-')[-1] if kind.startswith('motor')
                        else 'phonk_missile_separation' if kind == 'separation'
                        else 'naval_' + kind.replace('-','_'))
            metadata['files'][f'RESOURCE/Sounds/Phonk/{label}'] = {
                'source':label, 'source_sha256':sha, 'prepared':label, 'sha256':sha,
                'consumer':consumer,
                'provenance':'Original procedural fictional sound, mono PCM at 24000 Hz, generated by tools/generate_sea_battle_audio.py. No external recording.'
            }
    # Preserve hand-authored metadata formatting: append just the generated records.
    original = manifest.read_text(); prefix = original[:original.rindex('  }')]
    old = json.loads(original)
    if old == metadata:
        return
    only_new = {k:v for k,v in metadata['files'].items() if k not in old['files']}
    if len(only_new) != 2 * len(kinds):
        raise SystemExit("Refusing to rejig existing provenance; compare prepared WAV hashes.")
    manifest.write_text(prefix.rstrip()+',\n'+json.dumps(only_new,indent=4)[2:-2]+'\n  }\n}\n')


if __name__ == '__main__':
    main()
