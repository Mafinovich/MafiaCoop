"""How far apart the drawbridges and the steamers of two games are, from their logs ([Log] Bridges=1):

  python tools/scripts/bridges_diff.py [MafiaDev/MafiaCoop.log] [MafiaDev/MafiaCoop.2.log]
"""
import math
import re
import sys

BRIDGE = re.compile(r"^\[(\d+):(\d+):([\d.]+)\] bridge (\w)( turns)?: state (\d) timer (-?\d+) angle ([\d.-]+)")
SHIP = re.compile(r"^\[(\d+):(\d+):([\d.]+)\] steamer (\d): route (\d) .*?, ([\d.]+) of .* speed ([\d.]+), at \(([\d.-]+), ([\d.-]+)\)")


def read(path):
    bridges, ships = {}, {}
    with open(path, encoding="utf-8", errors="replace") as log:
        for line in log:
            if m := BRIDGE.match(line):
                at = int(m[1]) * 3600 + int(m[2]) * 60 + float(m[3])
                bridges.setdefault(m[4], []).append((at, int(m[6]), int(m[7]), float(m[8]), bool(m[5])))
            elif m := SHIP.match(line):
                at = int(m[1]) * 3600 + int(m[2]) * 60 + float(m[3])
                ships.setdefault(m[4], []).append((at, int(m[5]), float(m[6]), float(m[7]), float(m[8]), float(m[9])))
    return bridges, ships


def pairs(ours, theirs):
    for line in theirs:
        nearest = min(ours, key=lambda other: abs(other[0] - line[0]))
        if abs(nearest[0] - line[0]) < 0.6:
            yield nearest, line


paths = (sys.argv[1:] + ["MafiaDev/MafiaCoop.log", "MafiaDev/MafiaCoop.2.log"][len(sys.argv) - 1:])[:2]
(host_bridges, host_ships), (client_bridges, client_ships) = map(read, paths)
for side in sorted(host_bridges.keys() & client_bridges.keys()):
    both = list(pairs(host_bridges[side], client_bridges[side]))
    other = sum(h[1] != c[1] for h, c in both)
    # The time left, both taken to the client's moment
    left = [abs((h[2] - (c[0] - h[0]) * 1000) - c[2]) for h, c in both if h[1] == c[1] and h[1] in (3, 5)]
    angle = max((abs(h[3] - c[3]) for h, c in both), default=0)
    print(f"bridge {side}: {len(both)} moments, another state in {other}; moving: {len(left)}, time apart up to {max(left, default=0):.0f} ms; "
          f"angle apart up to {math.degrees(angle):.1f} degrees (the lines are up to 0.6 s apart)")
    for name, lines in (("host", host_bridges[side]), ("client", client_bridges[side])):
        print(f"  {name}:", " ".join(f"{int(t // 3600) % 24:02}:{int(t // 60) % 60:02}:{t % 60:06.3f}->{s}" for t, s, _, _, turns in lines if turns))
for ship in sorted(host_ships.keys() & client_ships.keys()):
    both = list(pairs(host_ships[ship], client_ships[ship]))
    routes = sum(h[1] != c[1] for h, c in both)
    apart = sorted(abs(h[2] + h[3] * (c[0] - h[0]) - c[2]) for h, c in both if h[1] == c[1])
    place = [math.hypot(h[4] - c[4], h[5] - c[5]) for h, c in both]
    print(f"steamer {ship}: {len(both)} moments, another route in {routes}; along the same one apart: median "
          f"{apart[len(apart) // 2] if apart else 0:.2f}, up to {max(apart, default=0):.2f} m; places up to {max(place, default=0):.0f} m apart")
