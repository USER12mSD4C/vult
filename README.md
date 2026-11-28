# vult-overlay

A small, fast Wayland overlay drawn with EGL/GLES3 and configured with Lua.
It sits in the `overlay` layer shell, so it works with wlroots-based compositors
(sway, Hyprland, river, etc.) without compositor-specific APIs.

## Features

- **Low memory**: no 16 KiB per-node command buffers, no 256-node arrays baked
  into every output. Steady-state static footprint is well under 1 MiB;
  allocated memory scales with the nodes you actually configure.
- **Hot reload**: saving `config.lua` reloads it automatically (events are
  coalesced to avoid partial saves). `SIGUSR1` also triggers a reload.
- **Output hotplug**: monitors can be added or removed at runtime. Runtime
  state (text, streams, open/closed popups) is preserved across resizes.
- **Fractional scaling**: uses `wp_fractional-scale-v1` and `wp_viewporter`
  when available, with integer `wl_output` scale as a fallback.
- **Clickable / scrollable nodes**, tooltips, popups, drawers, animations,
  progress bars, images, and shell-command data sources.

## Build

Requirements: a C compiler, `pkg-config`, `wayland-client`, `wayland-egl`,
`egl`, `glesv2`, `lua5.4`, `freetype2`, `fontconfig`, `wayland-protocols`,
`wayland-scanner`, and (for the first build) network access to fetch the
wlr layer-shell protocol XML if it is not installed locally.

```sh
umk build
```

The resulting binary is `./vult`.

## Run

```sh
./vult
./vult -c ~/.config/my-vult/config.lua
./vult --debug
```

Config lookup order:

1. `VULT_OVERLAY_CONFIG` (or `-c PATH`)
2. `$XDG_CONFIG_HOME/vult-overlay/config.lua`
3. `$HOME/.config/vult-overlay/config.lua`

See [`config.example.lua`](config.example.lua) for a complete annotated
example. Copy it to `~/.config/vult-overlay/config.lua` to get started.

## Configuration basics

The config is a Lua file that **returns a table**. Nodes live under
`outputs.<name>.nodes`, where `<name>` is a Wayland output name (see
`wlr-randr`) or `*` for a fallback applied to every output.

```lua
return {
    outputs = {
        ["*"] = {
            exclusive_zone = "auto", -- or "none"/"ignore", or a number
            nodes = {
                { name = "bar", type = "rect", x = 0, y = 0, w = "100%", h = 36,
                  color = "#101018ee", reserve = true },
                { name = "clock", parent = "bar", type = "text",
                  x = 12, y = "auto", w = "auto", h = "auto",
                  exec = "date '+%H:%M'", interval = 1000 },
            },
        },
    },
}
```

### Node fields

| Field | Meaning |
| --- | --- |
| `type` | `rect`, `ellipse`, `triangle`, `text`, `image`, `progress` |
| `name` | Identifier used by `vult.*` calls and as a tooltip anchor |
| `parent` | Name of an earlier node; coordinates become relative to it |
| `x`, `y`, `w`, `h` | Pixel numbers, percentages (`"50%"`), `"auto"`, or `"50%+8"` |
| `color`, `border_color` | `#RRGGBBAA` strings |
| `border`, `radius`, `radius_top`, `radius_bottom` | Integers |
| `text`, `font`, `size`, `align_h`, `align_v` | Text options |
| `image` | Path; `~/...` is expanded |
| `exec`, `stream`, `interval` | Shell command, streaming command, poll interval (ms) |
| `interactive`, `tooltip` | Pointer input and hover tooltip text |
| `hover`, `press` | Style override tables for pointer states |
| `pack`, `gap` | Automatic horizontal packing of children |
| `min_w`, `min_h`, `reserve` | Minimum size; reserve space from other windows |
| `popup`, `drawer`, `side`, `anchor`, `offset`, `open` | Animated panels |
| `fraction` | Progress value `0.0`–`1.0` |
| `anim`, `geom_anim`, `easing`, `style_easing` | Animation durations (ms) and easing |

### Callbacks

- `on_click(out, name, button, x, y)` — `button` is a Linux evdev code
  (`0x110` = left, `0x111` = right, `0x112` = middle).
- `on_scroll(out, name, axis, amount)`
- `on_data(out, name, line)` — one call per line from `stream`.
- `on_hover(out, name, entered)`
- `on_style(out, name, state, text, fraction)` — returns a style table;
  `state` is `0` base, `1` hover, `2` press.

### Lua API

- `vult.set_text(out, name, text)`
- `vult.set_stream(out, name, command)`
- `vult.set_open(out, name, open)` / `vult.toggle(out, name)`
- `vult.set_fraction(out, name, value)`
- `vult.set_image(out, name, path)`
- `vult.exec(command)` — fire-and-forget, detached from the overlay

Every data-source and `vult.exec` command runs with `VULT_OUTPUT` set to the
output name.

## Reloading

- Save `config.lua` — automatic, debounced reload.
- `kill -USR1 $(pidof vult)` — manual reload.
- `VULT_DEBUG=1` or `-d` — verbose logging of outputs and reserve zones.

## Notes

- `exclusive_zone = "auto"` derives the reserved height from nodes with
  `reserve = true`. Use `"none"` for no reservation, or `"ignore"` to skip
  creating a reserve surface entirely.
- Streaming commands that exit immediately are restarted at most every
  200 ms, so a broken command cannot spin the main loop.
- Only one `vult` process should run at a time.
