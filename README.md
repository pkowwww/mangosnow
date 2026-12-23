# mangosnow

A snow overlay for the [mango](https://github.com/mangowm/mango) compositor, written in C.
Snowflakes drift down across your screen, get pushed around by the wind and pile up on windows and the ground.

## Build

Requires meson, ninja, wayland, wayland-protocols, libcjson, gbm (mesa) and libdrm.

```bash
meson setup build
meson compile -C build
```

The binary is `build/mangosnow`. Install it with `meson install -C build`.

## Usage

Run it inside a mango session:

```bash
mangosnow
```

Flags: `--config PATH`, `--debug`, `-h`, `-v`.

## Configuration

Reads `~/.config/mangosnow/config` (or `$XDG_CONFIG_HOME/mangosnow/config`) with `key = value` lines:

```ini
count = 300      # number of snowflakes
wind = 12        # pixels/second
fps = 60
melt = 300       # seconds for lying snow to melt
layer = overlay  # background | bottom | top | overlay
rounding = 0     # window corner radius
```

## License

MIT
