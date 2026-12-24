# mangosnow

![ci](https://github.com/pkowwww/mangosnow/actions/workflows/ci.yml/badge.svg) ![release](https://github.com/pkowwww/mangosnow/actions/workflows/release.yml/badge.svg)

a snow overlay for the [mango](https://github.com/mangowm/mango) compositor, written in c.
snowflakes drift down across your screen, get pushed around by the wind and pile up on windows and the ground.

## build

requires meson, ninja, wayland, wayland-protocols, libcjson, gbm (mesa) and libdrm.

```bash
meson setup build
ninja -C build
```

the binary is `build/mangosnow`. install it with `ninja -C build install`.

## usage

run it inside a mango session:

```bash
mangosnow
```

flags: `--config path`, `--set key=value`, `--print-config`, `--debug`, `-h`, `-v`.

## configuration

reads `~/.config/mangosnow/config` with `key = value` lines:

```ini
count = 300      # number of snowflakes
wind = 12        # pixels/second
fps = 60
melt = 300       # seconds for lying snow to melt
layer = overlay  # background | bottom | top | overlay
rounding = 0     # window corner radius
```

override any key from the command line (repeatable, wins over the config file):

```bash
mangosnow --set count=800 --set wind=-40 --set snowmen=off
```

check what mangosnow will actually use (config file + overrides combined):

```bash
mangosnow --print-config
```

## releases

every push to main is built on [github actions](https://github.com/pkowwww/mangosnow/actions). bump `version` in `meson.build` and push — a release with the linux binary shows up automatically on the [releases](https://github.com/pkowwww/mangosnow/releases) page.

## special thanks

- [hyprsnow](https://github.com/spinualexandru/hyprsnow) — the original idea, this project is a port of it to c/mango

## license

mit
