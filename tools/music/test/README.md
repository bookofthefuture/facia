# Testing facia-music and the Music screen on a PC

No board needed. Test bed used on 2026-12-22:

- **facia-music on the PC:** Ubuntu's ffmpeg runtime libraries plus the header packages, downloaded
  (not installed) with `apt-get download libavformat-dev libavcodec-dev libavutil-dev
  libswresample-dev libsqlite3-dev libturbojpeg0-dev libturbojpeg` and unpacked with `dpkg-deb -x`.
  Build with `gcc` against those headers and the installed `.so.N` libraries.
- **Library:** make test files with the `ffmpeg` CLI (tags with `-metadata`), then
  `python3 mkdb.py DIR` builds `DIR/files.db` laid out like MiniDLNA's (DETAILS, ALBUM_ART) from
  `DIR/lib`.
- **Sound output:** `python3 fakeaa.py SOCK out.raw` stands in for facia-aa's music input: it reads
  48 kHz stereo s16 at real-time pace and records it. `touch kick` in its folder closes the
  connection, as facia-aa does to pause facia-music for the phone or a call.
- **Run:** `FACIA_MUSIC_ANY_PATH=1 facia-music --db DIR/files.db --state DIR/state --socket DIR/gm.sock
  --out SOCK --art-dir DIR/art` (`FACIA_MUSIC_ANY_PATH` lets tracks outside /run/media count as
  mounted), then send commands with `python3 cli.py DIR/gm.sock status "play 1 0" ...`.
- **Music screen:** `python3 fake-facia-music.py SOCK` answers with sample albums, then
  `FACIA_MUSIC_SOCK=SOCK FACIA_ROOT= build/app-host/facia-dash --headless --screen music --at 2500 --shot music.ppm`
  (add `--tap X,Y@MS` to press things).
