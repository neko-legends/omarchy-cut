---
name: omarchy-cut
description: Inspect and render MLT (Shotcut) video projects with the omarchy-cut command, without opening a window. Use when asked what is in a .mlt project, how long it is, or to export/render one to MP4.
---

# omarchy-cut

`omarchy-cut` opens, edits and plays MLT projects, the format Shotcut saves.
Its commands need no display:

- `omarchy-cut info PROJECT.mlt --json` prints the profile (width, height,
  fps), the length in frames, and every track with its clips (start, length,
  in, out, name).
- `omarchy-cut export PROJECT.mlt OUT.mp4 --json` renders with melt to H.264
  and AAC (`.mkv` and `.mov` work too). The output appears only when the
  render succeeds, and a file the project uses is never overwritten.

Each command exits 0 on success, or 1 with the error on stderr (and
`{"ok": false, "error": …}` on stdout with `--json`). A media file in place of
the project renders that file alone.

`omarchy-cut FILE` opens the editor on a project or media file.
