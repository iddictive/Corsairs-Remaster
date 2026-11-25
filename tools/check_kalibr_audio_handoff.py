#!/usr/bin/env python3
"""Compare before/after field-recording handoff under the game's audio clock.

This is a mono, non-coherent energy projection of the actual PCM at selected
stationary listening points. It does not claim a rendered hardware mix.
"""
from statistics import median

from audit_combat_spectrum import BASE, RATE, db, fade, smooth, source


def block_energy(file, distance_gain, level, start, t, loop=False, attack=0):
    samples = source(BASE / file)
    a, b = round((t-start)*RATE), round((t+.05-start)*RATE)
    energy = 0.
    for i in range(a,b):
        if i<0 or (i>=len(samples) and not loop):
            continue
        gain = smooth(i/RATE/attack) if attack else 1.
        energy += (samples[i % len(samples)]*gain)**2
    return energy/max(1,b-a)*(distance_gain*level)**2


def estimate(distance, phase, current):
    launch_arrival=max(0,distance-35)/1372
    moving_arrival=phase+(distance+42)/1372
    if current:
        launch=("body-kalibr-launch-a.wav",fade(distance,46,4000,1050),.57)
        ignition=("body-kalibr-ignition.wav",fade(distance+42,20,1100,440),.37)
        motor=("body-kalibr-motor-a.wav",fade(distance+42,28,1180,625),.66*.72*(.82+.18*.7))
        fade_in=.125
    else:
        launch=("sea-kalibr-launch.wav",fade(distance,46,4000,1050),.57)
        ignition=("missile-cruise.wav",fade(distance+42,20,800,370),.47)
        motor=("sea-motor-light-1.wav",fade(distance+42,24,720,290),.46*.58*.7)
        fade_in=.20
    curve=[]
    for i in range(110):
        t=i*.05+launch_arrival
        power=block_energy(*launch,launch_arrival,t)+block_energy(*ignition,moving_arrival,t)
        power+=block_energy(*motor,moving_arrival,t,True,fade_in)
        curve.append(db(power**.5))
    # The old ignition WAV lasts 2.8s and the 0.76–1.01s ignition can
    # start late; explicitly sample assembled tails beyond both one-shots.
    return median(curve[88:106]), max(curve[i]-curve[i+2] for i in range(14,98))


def main():
    for distance in (30,350):
        for phase in (.76,.88,1.01):
            before,old_drop=estimate(distance,phase,False)
            after,new_drop=estimate(distance,phase,True)
            print(f"{distance}m / {phase:.2f}s: sustained {before:.1f} → {after:.1f} dBFS; "
                  f"largest 100 ms drop {old_drop:.1f} → {new_drop:.1f} dB")
            assert after-before>=10 and new_drop<=7 and new_drop<=old_drop, (before, after, old_drop, new_drop)


if __name__=="__main__":
    main()
