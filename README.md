# mangosnow

![ci](https://github.com/pkowwww/mangosnow/actions/workflows/ci.yml/badge.svg) ![release](https://github.com/pkowwww/mangosnow/actions/workflows/release.yml/badge.svg)

snow for your [mango](https://github.com/mangowm/mango) desktop. flakes fall, drift in the wind and pile up on windows and the ground. snow stays on windows across tag switches, minimization and fullscreen. sparkles glint on the piles, landing flakes puff up dust, and gusts blow low streams across the snow. written in c.

## build

you need meson, ninja, wayland, wayland-protocols, libcjson, gbm (mesa) and libdrm.

```bash
meson setup build
ninja -C build
ninja -C build install   # optional
```

or grab a linux binary from [releases](https://github.com/pkowwww/mangosnow/releases).

## run

inside a mango session:

```bash
mangosnow                          # or ./build/mangosnow
mangosnow --count 500 --wind 20    # more snow, more wind
mangosnow --snowmen on             # snowmen and snowballs
mangosnow --season leaves          # autumn foliage instead of snow
```

`mangosnow --help` lists all flags.

to follow window dragging (super + left mouse), mangosnow reads `/dev/input`, so your user needs access to it.

## config

`~/.config/mangosnow/config.toml`:

```toml
# calm | normal | blizzard (keys below override it)
preset = "normal"
count = 300        # number of snowflakes
wind = 12          # base wind in pixels/second
wind_gust = 8      # wind gust amplitude in pixels/second
fps = 60
melt = 300         # seconds for lying snow to melt
layer = "overlay"  # background | bottom | top | overlay
rounding = 0       # window corner radius
depth_layers = 3   # parallax layers: 1..3
snowmen = false    # snowmen and snowballs
season = "snow"    # snow | leaves | petals

[colors]
palette = "classic" # classic | warm | cold | night | custom
# Explicit colors after palette override it (3- or 6-digit hex):
# flake = "#faf7f2"
# flake_accent = "#faf7f2"
# pile_light = "#faf7f2"
# pile_shadow = "#c6bfb6"
# highlight = "#fffdf5"
# stream = "#f5f3ee"

[sparkles]       # glints on snow piles
enabled = true
density = 1
intensity = 1
speed = 1
size = 1

[life]           # flake wobble, landing puffs, cursor snow-dust trail
enabled = true
wobble = true
wobble_intensity = 1
puffs = true
puff_intensity = 1
cursor_trail = true
trail_intensity = 1

[pile_edges]     # irregular edges, windward crest, soft overhangs
enabled = true
irregularity = 0.35
overhang = 0.65
crest = 0.35

[drifts]         # low wind-blown snow streams during gusts
enabled = true
intensity = 1
speed = 1
wind_threshold = 14
height = 1

[season]         # motion tuning for leaves and petals
fall = 1         # fall speed multiplier (0.1..3)
sway = 1         # sway amplitude multiplier (0.1..3)
spin = 1         # tumble speed multiplier (0.1..3)
```

presets set `count`, `wind`, `wind_gust` and `melt`. keys that come after the
preset override it, and command-line flags always beat the file (for example
`mangosnow --preset blizzard --count 500`). section options work with `--set`
as dotted paths, e.g. `--set sparkles.enabled=false` or
`--set colors.palette=night`. changes apply on save (or
`killall -HUP mangosnow`). only `layer` needs a restart.

`season` swaps the precipitation: `leaves` drops autumn foliage with its own
orange palette, `petals` drifts cherry blossoms in pink. the season colors
only apply while `colors.palette` stays untouched — pick a palette or any
explicit hex color and your colors win. piles, sparkles and drifts are
tinted to match, and `[season]` tunes the motion.

## thanks

[hyprsnow](https://github.com/spinualexandru/hyprsnow), the original idea. this is its port to c and mango.

## license

mit
