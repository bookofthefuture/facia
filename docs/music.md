# Music from the USB drive

The display plays a music library from a USB stick or SSD on the hub. It's chosen and controlled
on the display (home → **Music**), and plays under Android Auto: navigation prompts mix over it,
calls pause it, and pressing play in Android Auto hands the speakers back to the phone.

## Turning it on

Music is **off in a default build**: the Music screen, the now-playing strip and the System tab's
music switches are left out of facia-dash, and the userland has no player (facia-music), no media
server (MiniDLNA) and no ffmpeg. To build it in, put this in `build.conf` at the top of the repo:

```
FACIA_MUSIC=1
```

then build as usual (`make -C app arm`, `tools/build_userland.sh`, `tools/build_test_bootimg.sh`).
Both builds read `build.conf`; `make -C app MUSIC=1` and `FACIA_MUSIC=1 tools/build_userland.sh`
work for one build. The music userland is built in `build/userland`, the default one in
`build/userland-nomusic`.

Why off: it adds ffmpeg and a media server to the image, and needs a drive on the USB hub and
the board's audio or a USB converter to be worth having. Android Auto plays music from the phone
either way.

## Using it

- **Plug in a drive.** FAT32, exFAT or ext4; NTFS isn't supported. Any folder layout works.
  FLAC, MP3, AAC/M4A, Ogg and WAV all play.
- **Wait for the scan.** The library is read from the files' tags. A few hundred tracks take
  seconds; a big library takes a minute or two the first time, and is kept on the SD card after
  that.
- **Music screen:**
  - **Left:** what's playing: cover, title, artist and album, position (drag to seek), previous,
    play/pause and next. Previous restarts the track if it's more than 3 s in.
  - **Right:** the library by **Albums** or **Artists**. Tap an album for its tracks; tap a track
    to play the album from there, or **Play album**. **Shuffle all** plays everything in a random
    order.
  - **A-Z** (on the whole Albums or Artists list, once it's long): a grid of big letters; tap one
    to jump to the first artist under it. Artists are filed ignoring a leading "The", as the list
    is sorted. "#" is numbers and the rest. Letters with nothing under them are greyed out. Big
    buttons rather than a strip down the side, because they're easier to hit in a moving car.
- **Home card:** shows the playing track.
- **Turning off:** the queue and position are kept. Next time it's there, paused: press play.

## With Android Auto

| What happens | Result |
|---|---|
| Local music starts | The phone is told it has lost the audio, and pauses its own media (as it would for a car radio). |
| Play pressed in Android Auto (Spotify etc.) | Local music pauses: "Paused for the phone". |
| Navigation prompt | Mixed over the music, with the music lowered for the prompt. |
| Call (Android Auto or Bluetooth hands-free) | Local music pauses. Press play after the call. |

Android Auto's own screens can't show local music (a head unit can't add a source inside Android
Auto). Leave Android Auto (its car icon) to reach the Music screen; the music keeps playing either
way.

## How it works

```
USB drive -> media-up mounts it (read-only) -> MiniDLNA scans tags into its database
                                                  |
facia-dash Music screen <-- control socket --> facia-music: library from that database,
                                           ffmpeg decodes, resampled to 48 kHz stereo
                                                  |
                                           facia-aa's mixer (with Android Auto's streams) -> sound card
```

- **facia-music** (`tools/music/facia-music.c`, in the userland): the player. Commands and replies are
  listed at the top of the file. It groups tracks into albums by album tag and folder (a `CD1`
  or `Disc 2` folder counts as its parent); untagged files take their file and folder names.
  Tracks of an unplugged drive are hidden. Album art is converted to the screen's pixel format
  on demand and kept in RAM.
- **facia-aa** owns the sound card and mixes; facia-music connects to its music socket only while it
  plays. facia-aa reads only as fast as it plays, so a pause or skip is heard within about 0.1 s,
  and closes the connection to pause facia-music for the phone or a call.
- **media-up** keeps facia-music running and binds the database folder (`/mnt/sd/minidlna` on the
  card, where facia-music also keeps its queue as `facia-music.state`).
- **MiniDLNA** still serves the library over UPnP on the home Wi-Fi, for a PC or a phone at home.

**Quality:** music is resampled to the mixer's 48 kHz (high-quality filter), at full level (volume
is at the amplifier). Bit-perfect output needs the changes in docs/lossless-audio-plan.md.

**Testing on a PC:** tools/music/test/README.md.
