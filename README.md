# Omarchy Cut

![Omarchy Cut playing a two-track timeline](docs/screenshot.png)

A timeline video editor for [Omarchy](https://omarchy.org) that opens, plays,
edits and saves MLT projects, the format Shotcut and `melt` use. Open a
Shotcut `.mlt` and it plays as Shotcut plays it, filters, speed changes and
all, and what you save opens in Shotcut again.

It exists because Shotcut's video preview stays blank on Omarchy (Wayland,
Hyprland, NVIDIA): Space doesn't play the timeline and scrubbing doesn't move
the picture. Omarchy Cut runs the same MLT engine, but draws each frame as
an ordinary texture in its Qt Quick window instead of through Shotcut's
OpenGL video widget, and keeps the clock with MLT's `sdl2_audio` output, as
Shotcut does. The window is a plain toplevel with a small minimum size, so
Hyprland tiles, floats, moves and resizes it like any other.

## What it does

- Opens `.mlt` projects (Shotcut's, or any MLT XML), or starts a project from
  a video, image or sound file shaped to that media.
- Plays the timeline with sound; Space plays and pauses, J/K/L shuttle, and
  scrubbing the ruler or the tracks moves the picture frame by frame.
- Splits, lifts, ripple-deletes, moves (across tracks of the same kind) and
  trims clips, with snapping to the playhead and clip edges. Every edit is
  one undo step.
- Shows each clip's waveform, on audio and video clips alike, to cut on
  the beat; zoom with the slider, + and −, or Ctrl+wheel.
- Clip properties beside the preview: speed (Shotcut's timewarp, with an
  option to keep pitch), gain, fade in and out for picture and sound, and
  size, position and rotation with Fit, Fill and quarter turns. Drag a
  value's name sideways, or drag the picture in the preview, and watch it
  change as you go; each drag is one undo step. All are
  stored as the same filters Shotcut uses, so it reads and edits them too.
- Drag a track's name to reorder tracks; higher video tracks draw on top,
  also in projects from Shotcut. Drop files on the preview to put them on a
  new track at the playhead, or on the timeline to place them right there.
- Right-click a clip, a track or empty space to split or remove clips, add
  or remove video and audio tracks, hide and mute them, or add media.
- Saves MLT XML atomically, keeping everything it doesn't edit: filters,
  transitions, Shotcut's playlist bin and `shotcut:` properties.
- Exports H.264/AAC MP4 (or MKV/MOV) with `melt`, writing beside the target
  and renaming when done, and never over a file the project uses.
- Pops the preview out into its own window (P) to put on another monitor:
  drag the picture to move it, double-click or F for fullscreen, P to dock.
- Follows the Omarchy theme accent, window rounding and language live.

## Shortcuts

| Key | Action |
| --- | --- |
| Space | Play or pause |
| J / K / L | Play backward, pause, play forward (again for faster) |
| ← / → | Step one frame |
| Shift+← / → | Step one second |
| ↑ / ↓ | Previous or next edit point |
| Home / End | Start or end of the timeline |
| P | Pop the preview out to its own window, or dock it |
| F | Fullscreen the popped-out preview (Esc leaves) |
| S | Split at the playhead (selected track, or every track) |
| Delete | Remove the clip, leaving a gap |
| X / Shift+Delete | Remove the clip and close the gap |
| Ctrl+Z / Ctrl+Shift+Z | Undo or redo |
| A | Add media to the end of the track |
| T / Shift+T | Add a video or audio track (also on right-click) |
| H / M | Hide or mute the selected track |
| + / − / 0 | Zoom in, out, or fit the timeline |
| Ctrl+Wheel | Zoom at the pointer |
| Ctrl+O | Open a project or media |
| Ctrl+S / Ctrl+Shift+S | Save or save as |
| E | Export a video |
| ? | Show every shortcut |
| Q | Quit (asks first when there are unsaved changes) |

Drag a clip to move it, and drag its edges to trim it. Drag the top bar to move the window, as you
would a title bar; Super+drag works too, as on every Omarchy window.

## Command line

```sh
omarchy-cut [FILE]                     # open the editor
omarchy-cut info FILE [--json]         # profile, tracks and clips of a project
omarchy-cut export FILE OUT [--json]   # render with melt
omarchy-cut skill install              # agent skill in ~/.claude/skills/omarchy-cut
```

Commands exit 0, or 1 with the error on stderr.

## Build and install

Everything it needs ships with Omarchy, plus MLT:

```sh
omarchy-pkg-add base-devel qt6-base qt6-declarative qt6-wayland mlt sdl2-compat ffmpeg
bin/build      # build/omarchy-cut
bin/test       # unit tests, offscreen
bin/install    # makepkg -fsi; then it is in the app launcher (Super+Space)
```

Or get it from the [Neko Legends Control Center](https://github.com/neko-legends/neko-legends-control-center),
which downloads `omarchy-cut-linux-x86_64.zip` from the latest
[release](https://github.com/neko-legends/omarchy-cut/releases) and launches
the binary in it. The binary uses the system's Qt and MLT, so install
`mlt sdl2-compat ffmpeg` first. Pushing a `v*` tag builds, tests and attaches
that zip on Arch (`.github/workflows/release.yml`).

## License

MIT. The theme watcher and app structure follow Omacut and Monologue by
David Heinemeier Hansson (MIT).
