-- VM passthrough: SUPER+Escape toggles a submap with no other binds, so every
-- key combo (SUPER+..., ALT+Space, etc.) goes to the focused window (VM).
-- Press SUPER+Escape again to restore normal Hyprland binds.

hl.bind("SUPER + Escape", hl.dsp.submap("passthru"), { description = "VM passthrough: On" })

hl.define_submap("passthru", function()
  hl.bind("SUPER + Escape", hl.dsp.submap("reset"), { description = "VM passthrough: Off" })
end)
