# mangosnow

![ci](https://github.com/pkowwww/mangosnow/actions/workflows/ci.yml/badge.svg) ![release](https://github.com/pkowwww/mangosnow/actions/workflows/release.yml/badge.svg)

snow for your [mango](https://github.com/mangowm/mango) desktop. flakes fall, drift in the wind and pile up on windows and the ground. written in c.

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
```

`mangosnow --help` lists all flags.

to follow window dragging (super + left mouse), mangosnow reads `/dev/input`, so your user needs access to it.

## config

`~/.config/mangosnow/config`:

```ini
count = 300      # number of snowflakes
wind = 12        # pixels/second
fps = 60
melt = 300       # seconds for lying snow to melt
layer = overlay  # background | bottom | top | overlay
rounding = 0     # window corner radius
snowmen = off    # snowmen and snowballs
```

changes apply on save (or `killall -HUP mangosnow`). only `layer` needs a restart. command-line flags always beat the file.

## thanks

[hyprsnow](https://github.com/spinualexandru/hyprsnow), the original idea. this is its port to c and mango.

## license

mit
