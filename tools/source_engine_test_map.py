#!/usr/bin/env python3
"""Writes sourcept_movers.vmf: a map for checking moving brush entities and changing lights.

Two sealed halls of ten bays, 320 units apart, seen along +Y; everything runs
by itself. Needs Half-Life 2's materials. Compile with a Source 2013 SDK:
  vbsp -game <game dir> sourcept_movers && vvis ... && vrad ...
The two halls are joined by teleporters (the striped slabs at the +X end).

Usage: source_engine_test_map.py <output.vmf>
"""
import sys

BAY, DEPTH, WALK, HEIGHT, WALL = 320, 256, 560, 256, 16
MOVERS = ["sliding door", "rotating door", "lift with a child brush", "fan (func_rotating)", "train on a loop",
          "tumbling physbox", "func_brush shown and hidden", "sliding glass", "sliding lamp panel", "pushed crate (prop)"]
LIGHTS = ["steady (reference)", "style 10, fluorescent flicker", "pattern: off, normal, bright (1 s each)",
          "switched every 2 s", "light_spot, style 2 slow pulse", "light_dynamic, steady",
          "light_dynamic on a turning arm", "env_projectedtexture behind a fan", "light_dynamic switched every 2 s",
          "light_dynamic, style 2 slow pulse"]
LIGHT_Y = -2000  # the light hall's offset

_id = 0


def nid():
    global _id
    _id += 1
    return _id


def box(a, b, material, faces=None, scale=0.25):
    """A brush from corner a to corner b; faces: {'top': material, ...}."""
    (x0, y0, z0), (x1, y1, z1) = a, b
    assert x0 < x1 and y0 < y1 and z0 < z1, (a, b)
    X, Y, Z = "[1 0 0 0]", "[0 -1 0 0]", "[0 0 -1 0]"
    sides = [("top", (x0, y1, z1), (x1, y1, z1), (x1, y0, z1), X, Y),
             ("bottom", (x0, y0, z0), (x1, y0, z0), (x1, y1, z0), X, Y),
             ("left", (x0, y1, z1), (x0, y0, z1), (x0, y0, z0), "[0 1 0 0]", Z),
             ("right", (x1, y1, z0), (x1, y0, z0), (x1, y0, z1), "[0 1 0 0]", Z),
             ("back", (x1, y1, z1), (x0, y1, z1), (x0, y1, z0), X, Z),
             ("front", (x1, y0, z0), (x0, y0, z0), (x0, y0, z1), X, Z)]
    out = f'solid\n{{\n"id" "{nid()}"\n'
    for name, p, q, r, u, v in sides:
        m = (faces or {}).get(name, material)
        plane = " ".join("(%g %g %g)" % t for t in (p, q, r))
        out += (f'side\n{{\n"id" "{nid()}"\n"plane" "{plane}"\n"material" "{m}"\n"uaxis" "{u} {scale}"\n'
                f'"vaxis" "{v} {scale}"\n"rotation" "0"\n"lightmapscale" "16"\n"smoothing_groups" "0"\n}}\n')
    return out + "}\n"


world, entities = [], []


def entity(classname, solids=(), outputs=(), **keys):
    out = f'entity\n{{\n"id" "{nid()}"\n"classname" "{classname}"\n'
    for k, v in keys.items():
        out += f'"{k}" "{v}"\n'
    if outputs:
        out += "connections\n{\n" + "".join(f'"{o}" "{t},{i},{p},0,-1"\n' for o, t, i, p in outputs) + "}\n"
    entities.append(out + "".join(solids) + "}\n")


def every(seconds, target, high, low):
    """Fires `high` and `low` in turn."""
    entity("logic_timer", spawnflags=1, RefireTime=seconds, origin="16 -500 200",
           outputs=[("OnTimerHigh", target, high, ""), ("OnTimerLow", target, low, "")])


FLOOR, WALLMAT, CEILING = "DEV/DEV_MEASUREGENERIC01B", "DEV/REFLECTIVITY_50", "DEV/REFLECTIVITY_30"
RED, WHITE, CRATE = "DEV/DEV_HAZZARDSTRIPE01A", "DEV/REFLECTIVITY_80", "DEV/DEV_MEASURECRATE01"
WIDTH = BAY * 10


def hall(oy):
    y0, y1, w = oy - WALK, oy + DEPTH, WALL
    world.append(box((-w, y0 - w, -w), (WIDTH + w, y1 + w, 0), FLOOR))
    world.append(box((-w, y0 - w, HEIGHT), (WIDTH + w, y1 + w, HEIGHT + w), CEILING))
    world.append(box((-w, y0 - w, 0), (WIDTH + w, y0, HEIGHT), WALLMAT))
    world.append(box((-w, y1, 0), (WIDTH + w, y1 + w, HEIGHT), WALLMAT))
    world.append(box((-w, y0, 0), (0, y1, HEIGHT), WALLMAT))
    world.append(box((WIDTH, y0, 0), (WIDTH + w, y1, HEIGHT), WALLMAT))
    for i in range(1, 10):
        world.append(box((i * BAY - 8, oy, 0), (i * BAY + 8, y1, HEIGHT), WALLMAT))


def centre(i):
    return BAY * i + BAY // 2


def movers():
    hall(0)
    for i in range(10):
        entity("light", origin=f"{centre(i)} -80 232", _light="255 255 255 220")
    # 0: a door that rises 120 units.
    c = centre(0)
    entity("func_door", [box((c - 48, 120, 1), (c + 48, 136, 129), CRATE)], targetname="door", origin=f"{c} 128 65",
           movedir="-90 0 0", speed=60, lip=8, wait=-1, spawnflags=32 | 4096)
    every(4, "door", "Open", "Close")
    # 1: hinged at its left edge, 90 degrees.
    c = centre(1)
    entity("func_door_rotating", [box((c - 48, 120, 1), (c + 48, 128, 129), CRATE)], targetname="hinged",
           origin=f"{c - 48} 124 65", distance=90, speed=45, wait=-1, spawnflags=32 | 4096)
    every(4, "hinged", "Open", "Close")
    # 2: a lift, and a brush parented to it.
    c = centre(2)
    entity("func_movelinear", [box((c - 64, 64, 8), (c + 64, 192, 16), RED)], targetname="lift",
           origin=f"{c} 128 12", movedir="-90 0 0", MoveDistance=112, speed=56)
    entity("func_brush", [box((c - 16, 112, 17), (c + 16, 144, 81), WHITE)], targetname="lift_child",
           parentname="lift", origin=f"{c} 128 49", Solidity=1)
    every(4, "lift", "Open", "Close")
    # 3: a fan of two blades about Y, a quarter turn a second.
    c = centre(3)
    entity("func_rotating", [box((c - 88, 124, 120), (c + 88, 132, 136), CRATE),
                             box((c - 8, 124, 40), (c + 8, 132, 120), RED),
                             box((c - 8, 124, 136), (c + 8, 132, 216), RED)],
           targetname="fan", origin=f"{c} 128 128", maxspeed=90, fanfriction=100, volume=0, spawnflags=1 | 8 | 64)
    # 4: a train that turns with its track.
    c = centre(4)
    stops = [(c - 80, 64), (c + 80, 64), (c + 80, 192), (c - 80, 192)]
    for n, (x, y) in enumerate(stops):
        entity("path_track", targetname=f"track{n}", target=f"track{(n + 1) % 4}", origin=f"{x} {y} 24", orientationtype=1)
    entity("func_tracktrain", [box((c - 112, 48, 8), (c - 48, 80, 40), CRATE)], targetname="train", target="track0",
           origin=f"{c - 80} 64 24", startspeed=80, speed=80, wheels=32, height=0, orientationtype=1, velocitytype=0,
           spawnflags=2 | 8 | 1)
    entity("logic_auto", origin="16 -500 180", spawnflags=1, outputs=[("OnMapSpawn", "train", "StartForward", "")])
    # 5: a block that falls off a ledge and lies turned.
    c = centre(5)
    world.append(box((c - 80, 96, 0), (c - 16, 160, 96), WALLMAT))
    entity("func_physbox", [box((c - 40, 112, 97), (c + 24, 144, 129), RED)], targetname="physbox",
           origin=f"{c - 8} 128 113", material=1, massScale=0, spawnflags=0)
    # 6: shown and hidden.
    c = centre(6)
    entity("func_brush", [box((c - 48, 112, 1), (c + 48, 144, 97), CRATE)], targetname="blink", origin=f"{c} 128 49",
           Solidity=0)
    every(2, "blink", "Disable", "Enable")
    # 7: a pane before a red post.
    c = centre(7)
    world.append(box((c - 12, 176, 0), (c + 12, 200, 160), RED))
    entity("func_door", [box((c - 128, 120, 16), (c - 16, 124, 144), "TOOLS/TOOLSNODRAW",
                             {"front": "GLASS/GLASSWINDOW007A", "back": "GLASS/GLASSWINDOW007A"})],
           targetname="glass", origin=f"{c - 72} 122 80", movedir="0 0 0", speed=36, lip=-32, wait=-1,
           spawnflags=32 | 4096)
    every(5, "glass", "Open", "Close")
    # 8: a self-lit panel.
    c = centre(8)
    entity("func_door", [box((c - 128, 160, 96), (c - 64, 168, 160), "DEV/REFLECTIVITY_30",
                             {"front": "LIGHTS/WHITE001"})],
           targetname="lamp", origin=f"{c - 96} 164 128", movedir="0 0 0", speed=48, lip=-128, wait=-1,
           spawnflags=32 | 4096)
    every(5, "lamp", "Open", "Close")
    # 9: a brush that pushes a prop about.
    c = centre(9)
    entity("func_movelinear", [box((c - 144, 80, 1), (c - 128, 176, 49), RED)], targetname="ram",
           origin=f"{c - 136} 128 25", movedir="0 0 0", MoveDistance=144, speed=48)
    entity("prop_physics", model="models/props_junk/wood_crate001a.mdl", origin=f"{c - 40} 128 21", angles="0 0 0",
           spawnflags=256)
    every(5, "ram", "Open", "Close")


def lights():
    oy = LIGHT_Y
    hall(oy)

    def at(i, dx=0, dy=100, z=208):
        return f"{centre(i) + dx} {oy + dy} {z}"
    for i in range(10):  # something to light and to throw a shadow
        c = centre(i)
        world.append(box((c - 104, oy + 128, 0), (c - 72, oy + 160, 96), WHITE))
    white = "255 255 255 200"
    entity("light", origin=at(0), _light=white)
    entity("light", origin=at(1), _light=white, style=10)
    entity("light", origin=at(2), _light=white, targetname="levels", pattern="a" * 10 + "m" * 10 + "z" * 10)
    entity("light", origin=at(3), _light=white, targetname="switched")
    every(2, "switched", "TurnOff", "TurnOn")
    entity("light_spot", origin=at(4), angles="-90 0 0", pitch=-90, _light="255 255 255 600", _inner_cone=30,
           _cone=45, _exponent=1, style=2)
    dynamic = dict(_inner_cone=0, _cone=0, pitch=-90, brightness=0, distance=200, spotlight_radius=0)
    entity("light_dynamic", origin=at(5, z=160), _light="255 64 32 200", **dynamic)
    c = centre(6)
    entity("func_rotating", [box((c - 4, oy + 96, 176), (c + 100, oy + 104, 180), CRATE)], targetname="arm",
           origin=f"{c} {oy + 100} 178", maxspeed=60, fanfriction=100, volume=0, spawnflags=1 | 64)
    entity("light_dynamic", origin=f"{c + 90} {oy + 100} 150", _light="64 160 255 200", parentname="arm", **dynamic)
    c = centre(7)
    entity("env_projectedtexture", origin=f"{c} {oy - 120} 128", angles="0 90 0", lightfov=60, nearz=4, farz=700,
           enableshadows=1, lightworld=1, texturename="effects/flashlight001", shadowquality=1)
    entity("func_rotating", [box((c - 48, oy - 2, 120), (c + 48, oy + 2, 136), CRATE)], targetname="shutter",
           origin=f"{c} {oy} 128", maxspeed=45, fanfriction=100, volume=0, spawnflags=1 | 8 | 64)
    entity("light_dynamic", origin=at(8, z=160), _light="64 255 96 200", targetname="dyn_switched", **dynamic)
    every(2, "dyn_switched", "TurnOff", "TurnOn")
    entity("light_dynamic", origin=at(9, z=160), _light="255 224 64 200", style=2, **dynamic)


def teleport(oy, to):
    world.append(box((WIDTH - 96, oy - 448, 0), (WIDTH - 32, oy - 384, 2), RED))
    entity("trigger_teleport", [box((WIDTH - 88, oy - 440, 2), (WIDTH - 40, oy - 392, 64), "TOOLS/TOOLSTRIGGER")],
           origin=f"{WIDTH - 64} {oy - 416} 33", target=to, spawnflags=1)


if len(sys.argv) != 2:
    sys.exit(__doc__)
movers()
lights()
teleport(0, "at_lights")
teleport(LIGHT_Y, "at_movers")
entity("info_teleport_destination", targetname="at_movers", origin="800 -480 1", angles="0 90 0")
entity("info_teleport_destination", targetname="at_lights", origin=f"800 {LIGHT_Y - 480} 1", angles="0 90 0")
entity("info_player_start", origin="800 -480 1", angles="0 90 0")
with open(sys.argv[1], "w", newline="\n") as f:
    f.write('versioninfo\n{\n"editorversion" "400"\n"mapversion" "1"\n"formatversion" "100"\n"prefab" "0"\n}\n')
    f.write(f'world\n{{\n"id" "{nid()}"\n"mapversion" "1"\n"classname" "worldspawn"\n"skyname" "sky_day01_01"\n'
            '"maxpropscreenwidth" "-1"\n' + "".join(world) + "}\n" + "".join(entities))
for name, bays in (("movers", MOVERS), ("lights", LIGHTS)):
    for i, what in enumerate(bays):
        print(f"{name} {i} (x {centre(i)}): {what}")
