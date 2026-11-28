-- vult-overlay example configuration
--
-- Copy to ~/.config/vult-overlay/config.lua and edit.
-- The config must return a table. Use "outputs.<name>" for a specific
-- Wayland output, or "outputs['*']" as a fallback for all outputs.

local M = {}

-- Optional global tooltip styling.
M.tooltip = {
    delay = 500,
    font = "monospace",
    size = 14,
    color = "#e8e8f0ff",
    background = "#12121aff",
    border_color = "#2a2a35ff",
    border = 1,
    radius = 8,
    offset_x = 12,
    offset_y = 18,
}

-- Helper: format a byte count.
local function human(bytes)
    local n = tonumber(bytes) or 0
    if n >= 1024 * 1024 then
        return string.format("%.1fG", n / (1024 * 1024))
    elseif n >= 1024 then
        return string.format("%dM", n / 1024)
    end
    return tostring(n)
end

local function example_bar()
    return {
        -- Root container spanning the top of the screen. "reserve" creates a
        -- separate layer surface that reserves space from other windows.
        {
            name = "bar",
            type = "rect",
            x = "0%", y = 0, w = "100%", h = 36,
            reserve = true,
            color = "#101018ee",
            radius = 0,
            radius_bottom = 10,
            pack = "left",
            gap = 12,
            anim = 0,
        },

        -- Clock: re-runs every second. $VULT_OUTPUT is set for every command.
        {
            name = "clock",
            parent = "bar",
            type = "text",
            x = 12, y = "auto", w = "auto", h = "auto",
            text = "",
            exec = "date '+%a %d %b  %H:%M'",
            interval = 1000,
            font = "monospace",
            size = 15,
            color = "#e8e8f0ff",
            pack = "left",
            tooltip = "Local time",
        },

        -- CPU usage via a streaming command. Each line calls on_data.
        {
            name = "cpu",
            parent = "bar",
            type = "text",
            x = "auto", y = "auto", w = "auto", h = "auto",
            text = "cpu --",
            font = "monospace",
            size = 14,
            color = "#a6adc8ff",
            pack = "left",
            stream = "while true; do awk '{printf \"cpu %d%%\\n\", $1+$2}' /proc/loadavg; sleep 2; done",
            on_data = function(out, name, line)
                vult.set_text(out, name, line)
            end,
            tooltip = "CPU load",
        },

        -- Animated progress bar driven from Lua.
        {
            name = "battery",
            parent = "bar",
            type = "progress",
            x = "auto", y = "auto", w = 120, h = 8,
            color = "#313244ff",
            border_color = "#45475aff",
            border = 1,
            radius = 4,
            fraction = 0,
            pack = "left",
            on_style = function(out, name, state, text, frac)
                if state == 2 then
                    return { color = "#a6e3a1ff" }
                end
                return { color = "#89b4faff" }
            end,
            tooltip = "Battery",
        },

        -- Clickable power button that toggles a popup.
        {
            name = "power",
            parent = "bar",
            type = "text",
            x = "auto", y = "auto", w = "auto", h = "auto",
            text = "  ⏻  ",
            font = "monospace",
            size = 16,
            color = "#f38ba8ff",
            interactive = true,
            pack = "right",
            tooltip = "Power menu",
            hover = { color = "#f38ba8aa" },
            press = { color = "#ffffffff" },
            on_click = function(out, name, button, x, y)
                if button == 0x110 then -- BTN_LEFT
                    vult.toggle(out, "power_menu")
                end
            end,
        },

        -- Popup anchored below the power button. It starts closed.
        {
            name = "power_menu",
            type = "rect",
            parent = "bar",
            x = -120, y = 40, w = 120, h = 96,
            popup = true,
            side = "bottom",
            anchor = "power",
            color = "#181825ff",
            border_color = "#45475aff",
            border = 1,
            radius = 10,
            interactive = true,
            pack = "right",
            anim = 160,
        },

        {
            name = "power_logout",
            parent = "power_menu",
            type = "text",
            x = 12, y = 12, w = "auto", h = "auto",
            text = "  Log out  ",
            font = "monospace",
            size = 14,
            color = "#cdd6f4ff",
            interactive = true,
            on_click = function(out, name, button)
                if button == 0x110 then
                    vult.exec("loginctl terminate-session $XDG_SESSION_ID")
                    vult.set_open(out, "power_menu", false)
                end
            end,
            hover = { color = "#f38ba8ff" },
        },

        -- Bottom-right music info driven by a stream.
        {
            name = "music",
            type = "text",
            x = -24, y = -20, w = "auto", h = "auto",
            text = "",
            font = "monospace",
            size = 13,
            color = "#bac2deff",
            anchor = "bar",
            stream = "playerctl -p spotify metadata --format '{{ artist }} - {{ title }}' -F 2>/dev/null",
            reserve = true,
        },
    }
end

-- Apply the same bar to every output. Replace "*" with an output name from
-- `wlr-randr` (e.g. "HDMI-A-1") to target a specific monitor.
M.outputs = {
    ["*"] = {
        exclusive_zone = "auto",
        nodes = example_bar(),
    },
}

return M
