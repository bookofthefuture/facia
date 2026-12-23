# Lossless audio: plan (2026-12-22)

> **Update, 2026-12-22 (evening): the board plays the music after all.** The phone route failed: an
> app can't reach the board over wireless Android Auto's Wi-Fi without knocking Android Auto off
> (docs/phone-apps-network.md). Tom chose playback on the board, from facia-dash's Music screen:
> see docs/music.md. That's milestone 5's screen plus a player, but simpler than this plan:
> - **Player:** facia-music (our own, using ffmpeg) instead of MPD, which needs newer kernel headers
>   than this kernel's.
> - **Mixing:** through facia-aa's existing 48 kHz mixer, not a new facia-audio daemon. So music is
>   resampled to 48 kHz (high quality) and isn't yet bit-perfect.
> - **Focus:** done as in section 3 below.
>
> The rest of this plan (facia-audio, rate following, bit-perfect output to the DDC) is still the way
> to lossless, if wanted later.
>
> *Earlier decision, same day: shelved, with Symfonium on the phone playing from MiniDLNA (Symfonium
> turned out to have no UPnP source). The DDC is an SMSL PO100 (USB to optical) into the AP8.9 bit.
> Volume is at the amp, through Tom's own RS485 controller and rotary knob, so the board and the
> phone stay at full level.*

Goal: music from the USB drive reaches the amplifier with every bit intact. The intended amplifier is
the Audison AP8.9 bit, fed S/PDIF from a USB-to-S/PDIF converter (DDC) on the hub.

## Where the losses are today

With the media library and a phone app, Android Auto (AA) carries the music like this:

```
USB drive -> MiniDLNA (board) -> Wi-Fi -> phone decodes FLAC -> Android mixer -> AA media channel
          -> Wi-Fi -> facia-aa mixer (48 kHz / 16-bit) -> DAC or DDC -> amp
```

- **No lossy codec.** facia-aa takes AA's media channel as uncompressed PCM, 48 kHz 16-bit stereo, and
  the board's mixer runs at that rate too.
- **The losses:**
  - Android resamples 44.1 kHz material (CDs, most FLAC) to 48 kHz.
  - Its volume and mixing alter the samples.
  - Hi-res files are cut to 48 kHz / 16-bit.
- **Verdict:** close to CD quality, but not bit-perfect. AA can't do better: the phone owns the
  audio path, and its format is fixed at 48/16.

So a lossless route has to keep the music off the phone. **The board plays the files itself**, and
the phone, the touchscreen or the steering wheel only send commands.

## Target

```
USB drive -> MPD (board): decodes FLAC -> facia-audio mixer -> USB DDC -> S/PDIF (optical) -> AP8.9 bit
                                            ^
         AA guidance, system and calls, HFP calls, and AA media when the phone is the source
```

### Ceiling

- **Amplifier input:** the AP8.9 bit's datasheet gives its optical input as **96 kHz / 24-bit
  maximum**.
  - Anything above that (88.2 is fine; 176.4 and 192 kHz are not) is resampled to 96 kHz, once, on
    the board.
  - Everything at or below 96 kHz goes through untouched.
- **The amp's own DSP:** the amp will still process the signal (crossovers, EQ, time alignment),
  and its DSP may run at a fixed internal rate.
  - So "lossless" here means lossless *to the amplifier*; what its DSP does after that is the
    point of having it.
  - **To check:** the DSP's internal rate. If it is fixed (say 48 kHz), the amp converts every
    input to that rate itself.

## The pieces

### 1. Player: MPD on the board

MPD (Music Player Daemon) is mature, light and packaged in Buildroot.
- **Formats:** FLAC, ALAC, WAV and the lossy formats too.
- **Playback:** gapless, with playlists and queue.
- **Library:** it builds its own database by scanning `/run/media`, which media-up already mounts.
- **Clients:** it is controlled over a simple TCP protocol, with lots of existing clients.
- **Cost:**
  - CPU: about 5 % of one A7 core to decode 16/44.1 FLAC, more for 24/96.
  - Memory: around 20 MB.
- **Bit-perfect settings:** no resampling, no software volume, and output in the source's format.
- **Hi-res:** above 96 kHz it resamples with soxr (very high quality).

MiniDLNA stays for phone apps that browse the library. MPD reads the files directly.

### 2. One mixer for the whole board: facia-audio

**Problem:** today the mixer is inside facia-aa. It opens the sound device exclusively at a fixed
48 kHz / 16-bit. A second program (MPD, facia-hfp) can't share the device: ALSA's dmix needs SysV
IPC, which this kernel lacks, and dmix would resample everything to one rate anyway.

**Plan:**
- **Daemon:** move the mixer into its own daemon, facia-audio, which owns the DDC.
- **Inputs:** every program reaches it through a small **ALSA I/O plugin** ("gtmix", an
  `ioplug`). It passes each stream's format, sample rate and data over a Unix socket.
  - facia-aa, facia-hfp and MPD just open the ALSA device `default`; no special code in each.
- **Output format follows the music:**
  - The output runs at the **music stream's own rate**: 44.1, 48, 88.2 or 96 kHz.
  - It is **24-bit**. A 16-bit sample padded to 24 bits is exact.
  - Other streams (guidance and calls at 16 kHz, AA media at 48 kHz) are resampled *to* that rate
    with speexdsp; only they are touched.
  - With nothing else playing and the volume at 0 dB, the music samples go out **bit for bit**.
- **Rate changes:** the device is reopened at the new rate between tracks. The amp loses lock for a
  moment; mute across the gap so there's no click. (Alternative: MPD can hold one rate for a whole
  album or queue.)
- **Volume:**
  - **Best:** at the amp, via its DRC remote or a level control.
  - **Otherwise:** as a 24-bit digital volume in facia-audio. Scaling 16-bit music inside a 24-bit
    word loses nothing audible; strictly it isn't bit-perfect below 0 dB.
  - S/PDIF has no volume control of its own, so volume has to live in one of these two places.

### 3. Who plays when (audio focus)

| Event | What happens |
|---|---|
| Local music starts | facia-audio tells the phone over AA that it has lost audio focus. The phone pauses its own media, as it does for a car's radio. |
| User presses play in AA (Spotify etc.) | The phone asks for focus; facia-audio grants it and pauses MPD over its protocol. |
| Navigation prompt | Mixed over the music with the music ducked (e.g. −10 dB) for the prompt. Bit-perfect is suspended for those seconds only. |
| Phone call (AA or HFP) | MPD paused; resumed afterwards. |
| Reversing camera | Nothing changes (optionally duck). |

AA's protocol has audio-focus messages for exactly this. facia-aa answers the phone's focus requests
today; it would start sending its own.

### 4. Control: the open question

The phone owns the AA screen: a head unit can't add its own source to AA's media list. Options:

- **A. Native Music screen in facia-dash** (the home screen's "Music" card is waiting for it):
  - What it does: browse by artist, album and folder; queue; now playing with album art.
  - In AA: a **now-playing strip** (art, title, ⏮ ⏯ ⏭) can stay on screen *alongside* AA. AA lets
    the head unit set UI margins (facia-aa already has the settings), so AA draws in a slightly
    smaller area and facia-dash draws the strip in the gap.
  - Later: steering-wheel buttons via CAN.
  - Pros: works with no phone at all, and everything is under our control and testable on the
    bench.
  - Con: browsing means leaving AA for a moment.
- **B. Phone remote over UPnP:**
  - How: add upmpdcli, which makes MPD a UPnP / OpenHome renderer named after the brand. Apps like
    BubbleUPnP then browse the library and tell the board to play; the audio never touches the
    phone.
  - Cheap to add.
  - Limit: not inside AA. BubbleUPnP has no AA support and its developer has no plans for it.
  - Hi-Fi Cast does appear in AA and can play to renderers, but whether it does both at once is
    unconfirmed; it's worth a try.
- **C. Our own small Android app:**
  - What it is: a "media browser" app that AA lists like Spotify. It browses the board's library
    over the Wi-Fi and sends MPD commands; the audio stays on the board.
  - This is the most integrated option: AA's own media UI, voice ("play album X") and wheel
    buttons all work.
  - Costs: an app to write and maintain. Unverified: how AA treats a media app that controls
    playback elsewhere instead of playing audio itself (cast apps do something similar).
  - The original idea was "we don't write the app", so this is your call.

**Recommendation:** A first, with B as a cheap extra. Consider C once the rest works.

### 5. USB hardware

- **DDC:** pick an *asynchronous USB Audio Class 2* device that does 44.1/48/88.2/96 kHz at 24-bit,
  with optical (TOSLINK) out to the amp.
  - Asynchronous means the DDC's clock sets the pace, so USB timing doesn't add jitter.
  - The kernel driver (snd-usb-audio) is already built.
- **Hub:**
  - The DDC sends a constant stream of timed (isochronous) USB packets, alongside the SSD's bulk
    transfers, the CAN adapter and GPS.
  - A *high-speed* DDC is best. A full-speed one behind a high-speed hub depends on the hub's
    transaction translator, so prefer a multi-TT hub.
  - To test early: music plays without dropouts while the SSD is busy (e.g. MPD scanning while
    playing).
- **Power:** the hub has to power the board too (single USB-C port). We covered this already.

## Milestones

1. **DDC alone:**
   - Play 44.1, 48 and 96 kHz test tones at 24-bit straight to the DDC with aplay; the amp locks
     at each rate.
   - Then repeat with the SSD busy.
   - Bit-perfect check (optional): a cheap USB S/PDIF *input* looped back from the DDC lets us
     compare checksums of what was sent and what came back.
2. **facia-audio + gtmix plugin:**
   - Move facia-aa's mixer out.
   - Regression-test AA music, prompts, calls and the headphone switch.
3. **MPD:**
   - Add it to the userland; library on `/run/media`; play through facia-audio.
   - Check the rate follows each track and the samples pass untouched (loopback test).
4. **Focus and ducking:** with AA and with calls.
5. **facia-dash Music screen** plus the now-playing strip in AA's margin.
6. **Extras:** upmpdcli (B); the Android app (C) if wanted; steering-wheel controls.

Milestones 2–4 can be built and tested on the bench with today's on-board speaker, before the DDC
arrives.

## Questions

- Which DDC? It needs UAC2, asynchronous, ≥96 kHz / 24-bit and optical out.
- Volume at the amp (DRC) or on the display?
- Is a now-playing strip beside AA acceptable, given AA's area shrinks a little?
- Option C (our own Android app): yes, later, or no?
