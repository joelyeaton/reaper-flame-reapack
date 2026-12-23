# MP3 (FLAME) for REAPER

Adds **MP3 (FLAME)** to the Format list in REAPER's Render dialog, from Yeaton Studios. It encodes with
[FLAME](https://github.com/marcoarment/flame), Marco Arment's tuned version of the LAME MP3 encoder, at a
constant bitrate.

It works like REAPER's own MP3 format: pick a bitrate and quality in the format's settings, save them in
render presets, and add tags with REAPER's Render Metadata. It's an extension, so REAPER itself isn't changed,
and REAPER updates leave it in place.

Tested on REAPER 7.82 on macOS, Apple silicon. The Intel build is tested under Rosetta only. Needs macOS 11 or
later. Windows and Linux are not supported.

## Install

1. If you don't have it yet, install [ReaPack](https://reapack.com) and restart REAPER.
2. In REAPER, choose **Extensions › ReaPack › Import repositories…**, paste this URL, and click OK:

   ```text
   https://raw.githubusercontent.com/joelyeaton/reaper-flame-reapack/main/index.xml
   ```

3. Open **Extensions › ReaPack › Browse packages**, right-click **MP3 (FLAME) render format** and choose
   Install. Click Apply, then restart REAPER.

ReaPack keeps it up to date. To remove it, right-click it in Browse packages and choose Uninstall, then
restart REAPER.

## Use

In **File › Render…**, set **Format** to **MP3 (FLAME)**.

- **Bitrate:** 32 to 320 kbps, constant bitrate. It starts at 80 kbps, then remembers the last bitrate you
  used, as REAPER's own formats do.
- **Quality:** "2, FLAME default" leaves quality to FLAME (the setting its published comparisons use).
  "5, faster" encodes a little faster.
- **Presets:** bitrate and quality are part of the format's settings, so REAPER's render presets keep them.
- **Tags:** click **Metadata…** and turn on **Embed metadata**. The tag is written exactly as REAPER's own MP3
  format writes it. With Embed metadata off, the MP3 has no tag.
- **Sample rate:** the MP3 is 44.1 or 48 kHz. Other render rates are resampled by REAPER, to 48 kHz if above
  44.1 kHz, otherwise to 44.1 kHz, as REAPER's own MP3 format does. For an exact length, render at 44.1 or
  48 kHz.
- **Channels:** mono or stereo. With more channels REAPER refuses the render, as it does with its own MP3
  format.

The line under the settings shows the FLAME version that's loaded.

## What it installs

In REAPER's `UserPlugins` folder:

- `reaper_flame.dylib`: the render format (Apple silicon and Intel).
- `FLAME/libflame.dylib`: FLAME's library, with its licence (`COPYING`) and the FLAME commit it was built
  from (`COMMIT`).

Both libraries are signed with Yeaton Studios' Developer ID and notarized by Apple.

## Credits and licence

- [FLAME](https://github.com/marcoarment/flame) by Marco Arment, based on the
  [LAME](https://lame.sourceforge.io) MP3 encoder. GNU Library General Public License, version 2 or later.
- The render format follows Cockos's MP3 format code from the
  [REAPER SDK](https://github.com/justinfrankel/reaper-sdk) and uses [WDL](https://github.com/justinfrankel/WDL).

The render format is licensed under the GNU Lesser General Public License, version 2.1 or later (see
`LICENSE`). Its source is in `source/`; build it with `make deps && make` there. FLAME's source, at the
commit the library was built from, is in `source/flame-source-7f495df.tar.gz`.

Not affiliated with Cockos or Marco Arment. REAPER is a trademark of Cockos Incorporated.
