# Changelog

All notable changes to FDTP are recorded in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/). Versions have two decimal places (0.01, 0.02, ... 1.00); they do not follow Semantic Versioning.

## [1.25] - 2027-01-01

### Changed

- Pomera DM250: the public key bundled with FDTP for the apt repositories is now the new one (RSA 4096) only; 1.24 held the old key (Ed25519) as well. Where the package `pomera-archive-keyring` is installed, its key is used and nothing changes. This is about the key of our own repositories, not Debian's keys.

The programs themselves are the same as in 1.24.

## [1.24] - 2027-01-01

### Changed

- Pomera DM250: the apt repositories are now signed with a second, new key (RSA 4096) as well. NIST no longer allows new signatures with the key used so far (Ed25519) after 2027. The new key comes with the usual `sudo apt update && sudo apt upgrade`, in the package `pomera-archive-keyring`. Please update once before the end of 2027.
- `fdtp-pomera-setup` leaves the key file alone when `pomera-archive-keyring` is installed.

The programs themselves are the same as in 1.23.

## [1.23] - 2026-12-29

### Added

- Pomera DM250: Enter or `v` on `.mp4`, `.mov` and `.m4v` plays the video on the whole screen (`fdtp-video`): H.264 and H.265, 8 bit, up to 1920x1080, decoded by the video hardware. Picture only, no sound. `Space` pauses, `←` `→` go 5 seconds back and forward (30 with Shift), `↑` `↓` one minute forward and back, `Home` to the beginning, `.` steps one frame while paused, `i` shows the format, `Esc` returns to the file list. Videos with a rotation mark, as phones held upright write them, are turned. It needs pomera-kernel 2026.12.29 or later, on the console; otherwise FDTP says why the video cannot be played.
- `video` as an internal viewer name for the launcher.
- `bind KEY EXEC "command"` in `~/.fdtprc` starts a program that draws on the screen itself (a game, an emulator, a player) with a key in the filer, without a terminal around it. The file list comes back when it ends. FDTP says so when the program is not found or ends at once. No key is bound this way by default.
- For developers: `docs/video-hardware.md` (in Japanese) on using the Pomera DM250's video hardware, with two examples in `examples/video`.

### Changed

- Pomera DM250: FDTP draws on the display controller directly, without the GPU. Pictures and pages open and scroll faster, and nothing is redrawn while the screen does not change. Where that is not possible, FDTP draws as before (`FDTP_DISPLAY=gl` asks for it).
- Reading aloud goes on when the audio output does not open, stops answering or goes away: the band says so, and the sentence is played again after 2, 4, 8 and then every 10 seconds, until any key stops it.
- Building `fdtp-video` needs a C++17 compiler. Without one, FDTP is built without it.

### Fixed

- Stopping reading aloud could freeze the screen and the keys for seconds when a USB audio device did not answer.
- Animated GIFs moved only once a second.

### Known issues

- While a large file is being written to the SD card, a video may stop for a few seconds. It then goes on from the same place.

## [1.22] - 2026-12-23

### Added

- Pomera DM250: `Alt+e` in the filer opens the file in the Pomera's own editor, with ATOK and the stock dictionaries, when the `pomera-stock` package is installed (`sudo apt install pomera-stock`, then `sudo pomera-stock-setup` once). The editor takes over the whole screen, and `Alt+Esc` returns to FDTP. It needs FDTP on the console; on X11, FDTP only says so. Documents need an extension of 1 to 3 letters and can be up to 1.5 MB.
- `Alt+e` in the book mode opens the book's file (in a diary, that day's file) in the same editor, from the beginning of the document. On return the book is read again at the place where it was. `e` still opens the novel editor.
- Changes not saved in the Pomera's own editor are kept, and FDTP says so: `Alt+e` on the same file goes on from there, and other files wait until it is saved.
- `Ctrl+e` in the book mode opens the book's file in the external editor (the `EDITOR` setting).
- Filer command `EDIT_STOCK` for `bind`.

### Changed

- `Alt+e` in the filer was the external editor, the same as `Ctrl+e`. It still is when `pomera-stock` is not installed (in the book mode, `Alt+e` then opens the novel editor). `Ctrl+e` in the filer has not changed. Key bindings saved in `~/.fdtprc` are kept, so an old binding of `Alt+e` may remain; `bind @e EDIT_STOCK` sets the new one.

## [1.21] - 2026-12-21

### Added

- Reading aloud for proofreading: `F4` in the novel editor, `r` in the book mode and in the text viewer read the text sentence by sentence with Open JTalk. The sentence read is shown in the selection's colour; the editor's cursor follows it, the editor and the text viewer scroll a sentence off the screen to the second row, and the book mode turns its pages by itself. Any key stops it (the key does nothing else); the next start goes on from the sentence where it stopped (in the editor, from the cursor). `e` in the book mode after stopping opens the editor at that sentence's line. Ruby is read by its ruby.
- Synthesis runs ahead of playback (two at a time, up to four pieces of up to 60 characters each, or 60 seconds), on CPU 1 to 3, with the WAV files in `$XDG_RUNTIME_DIR` (never on the SD card). The dictionary is read once in the background when one of the three screens opens.
- Two voices from MMDAgent_Example 1.8 (Nagoya Institute of Technology, CC BY 3.0): Mei and Takumi, in `data/voices` and installed in `/usr/share/fdtp/voices` (NOTICE.md).
- Settings: `TTS_VOICE` (`MEI`, `TAKUMI`), `TTS_SPEED` (0.5 to 2.0), `TTS_OUTPUT` (`AUTO`: PipeWire's default, else USB audio; `USB`; `BLUETOOTH`).

### Changed

- The .deb depends on `open-jtalk`, `open-jtalk-mecab-naist-jdic` and `alsa-utils`, and recommends `pipewire-bin`; `sudo apt update && sudo apt upgrade` installs them. Without them reading aloud is not offered (no key, no help rows).

## [1.20] - 2026-12-17

### Added

- Book mode: `Ctrl+b` in the filer opens a text or Markdown file, a Kakuyomu export zip or a Pomera diary directory as a book, laid out like a printed book in vertical text (`Ctrl+t` for horizontal): a cover, the title page, two-page spreads, a scrolling table of contents, a key guide, the page number and the font size on the right. The arrows turn the page the way the hand turns it (vertical: → is next; horizontal: ← is next); ↑ ↓ go to the previous and next episode; `b` puts in a bookmark (five a book); `h` shows all the keys and the formats. The place last read, the bookmarks, the direction and the font size are kept for each book (500 books, `~/.fdtp/book-state`).
- The formats: Markdown with a YAML front matter (`title`, `author`, `cover-image`), the posting sites' ruby, emphasis dots and front matter (【作品タイトル】 and so on), Kakuyomu's export zip as it is (episodes, chapters, the book's colour; draft episodes included; `BOOK_DRAFTS=0` leaves them out), common Aozora Bunko notes, CriticMarkup insertions and deletions, and illustrations written as `![caption](path)` (`"見開き"` for a two-page frontispiece). Pictures before the first chapter are frontispieces, laid out as in a light novel.
- The Pomera's diary: `Ctrl+j` in the filer opens the stock diary (`Pomera_memo` on the internal memory) at once. Each year is one book, the years stand on a bookshelf, the contents are a month's calendar, and `g` goes to a date. A copy of the whole `Pomera_memo` folder opens the same way with `Ctrl+b`, so a backed-up diary can be read anywhere.
- Export from a book (`x`): the whole book to a vertical Word document for publishers (with the novel editor's formatting), or a Kakuyomu zip or a diary to one Markdown file that keeps the episode data in comments.
- Settings: `BOOK_FONT`, `BOOK_DRAFTS`, `BOOK_SIZE`. Filer commands `OPEN_BOOK` and `OPEN_DIARY` for `bind`.
- The user manual: a new chapter 7 on the book mode, with its limits; the chapters after it move down by one (8 to 12).

### Changed

- Build dependencies: FreeType and HarfBuzz (`libfreetype-dev`, `libharfbuzz-dev`). The .deb recommends `fonts-noto-cjk` (the book mode's font, Noto Serif CJK JP); without it the book mode says the font is missing and does not open.
- The book mode's pictures (paper, cover, bookmarks) are in `data/book/art` and are installed in `/usr/share/fdtp/book`. They may be used only as part of FDTP (NOTICE.md).

## [1.19] - 2026-12-16

### Changed

- Pomera DM250: FDTP now looks after only the own SD image for the DM250 (with pomera-kernel, https://github.com/yasoteien/pomera-dm250-image), which comes with FDTP and the recommended settings already applied. `./configure` and `fdtp-pomera-setup` ask only about Wi-Fi power saving, the internal memory, the stock dictionaries and the hardware clock, and only with pomera-kernel.
- Wi-Fi power saving is set by `scripts/pomera/pomera_wifi_ps.sh` (the same NetworkManager file as before, so an earlier setting is kept).
- The user manual (2.1 to 2.4 and 10) follows these changes.

### Fixed

- `fdtp-pomera-setup --undo` removed the pomera-kernel signing key even when another apt source uses it (the own SD image's FDTP source is signed with the same key). It now removes the pomera-kernel source and keeps the key while another source names it.

- With X11, screen updates were paced at 60 Hz while the Pomera's display runs at 59.993 Hz, so one frame was shown twice or dropped about every 2.4 minutes. They are now paced at the display's own refresh rate, read from DRM. The console (KMS) was already paced this way.
- Each redraw of the file list made the C library check `/etc/localtime` once per entry. FDTP now sets `TZ` to the system's time zone file when `TZ` is unset, so the file is read once.

### Removed

- The workarounds for the kernel of ichinomoto's Debian 13 image and their questions: the Wi-Fi PIO change of the SD (`pomera_dma_pio.sh`, `make_pio.py`, `rescue_rsce.sh`), the udev and watchdog settings (`pomera_stability.sh`), PD hub charging (`pomera_pdcharge.sh`, `pdcharge.py`, `pdcharge.service`) and the CVE-2026-98432 nftables rules (`pomera_cve_2026_98432.sh`). They stay frozen in 1.18: the tag `v1.18` and the branch `ichinomoto-kernel`. On that kernel, `./configure`, `fdtp-pomera-setup` and the .deb's install say so and change nothing; settings made with 1.18 keep working, and the files they left are listed with how to remove them with the 1.18 scripts.
- Installing pomera-kernel on another image (`pomera_kernel_apt.sh install`, and a `POMERA_KERNEL_APT = yes` left in an old `config.mk`): it now only points to the SD image.
- Suggests: `python3-libgpiod` and `nftables`.

## [1.18] - 2026-11-14

### Added

- Pomera DM250: the stock electronic dictionaries (Kadokawa thesaurus, Meikyo Japanese, Genius English-Japanese and Japanese-English) in the novel editor. Ctrl+j looks up the selection or the word at the cursor, F3 a typed word; the result is a floating box with the four books (← → or Tab), the entries of the word (Shift+← →), pronunciations and the thesaurus's classes. The books are read from the Pomera's own internal memory, mounted read-only, by `fdtp-dict`, which comes with the armhf .deb only (binary only, not under the AGPL; it works only on a Pomera that has the dictionaries). `fdtp-pomera-setup` asks whether to mount them.
- The proper nouns of ATOK's sports, anime and entertainment dictionaries go into the user's Mozc user dictionary (`scripts/pomera/pomera_atok_mozc.py`; the personal names dictionary is added switched off). The user's own Mozc dictionaries are kept.
- Novel editor: the first save after opening a file keeps the previous file in `~/.fdtp/backup/` (3 versions).
- The user manual: 2.4, 6.6, 6.7, 10.9 and 10.10.

### Fixed

- Japanese input: on the second and later pages, the candidate list showed the first page's words.
- Shift_JIS text: ～ ∥ － ￠ ￡ ￢ ― (as Windows reads them) were shown as 〓.

## [1.12] - 2026-10-29

### Added

- Optional PD hub charging service for the Pomera DM250 with an RK818 charger: raises a low USB input limit to 2 A and optionally controls the charging LED. Configure and Pomera setup offer installation or removal.

## [1.11] - 2026-10-29

### Fixed

- The source on GitHub builds again: the public `.gitignore` left out `mk/config.mk` (it meant only the top-level `config.mk`). The 1.10 .deb files were not affected.
- The file list follows changes made elsewhere (another window, Finder, LocalSend, a shell): the shown directories are checked every 1.5 seconds and read again when they change, keeping the cursor and the marks of what is still there.
- Total, Used and Free on the top line use one unit.

### Changed

- Give by browser answers a too long file reference with 403, as receiving does.

## [1.10] - 2026-10-29

### Added

- LocalSend (Alt+l): send files to, and receive files from, the LocalSend app on an iPhone, iPad, Mac, Windows or Android on the same network. Marked files go together; directories go as zip. Receiving makes a new PIN each time and asks before each sender's files. The helper `fdtp-localsend` (C and OpenSSL) does the network part.
- Give by browser (Alt+l, B): a phone or PC without LocalSend downloads the files with its browser after the PIN.
- HEIC (iPhone photos) in the image viewer, with libheif loaded when a HEIC file is opened (`libheif1`, `libheif-plugin-libde265`; not needed to build).
- The internal memory of the Pomera DM250 can be mounted read-write: `./configure` asks read-only, read-write or none. Read-write checks the file system (read only) after a boot that followed a stop, mounts read-only when it finds damage, and tells at login and when FDTP starts. Nothing is repaired automatically.
- The user manual: LocalSend (4.7), updating (2.5), and the internal memory choices.

### Changed

- `./configure` and `fdtp-pomera-setup` remove an earlier internal memory mount when the new answer differs.
- Images open a little faster (the scaling was made faster).

### Fixed

- `tools/make_sysroot.sh` no longer stops without a word when no SYSROOT is given.

## [1.01] - 2026-10-25

### Fixed

- Running rmp-jukebox with `x` (execute) no longer ends at once: it is started without a terminal around it, as when a song is opened.

## [1.00] - 2026-10-24

The first public release.

### Added

- A file manager that follows the screens and keys of FD 3.13, on the DRM/KMS console and in an X11 window.
- English and Japanese screens, chosen on the first start, with `z`, or with `LANGUAGE` in `~/.fdtprc`.
- File operations, including deleting directories, and tar, zip and LHa archives.
- File split (Alt+n) and join (Alt+h).
- Viewers for text (with encodings), hex, PDF, docx, xlsx, csv, pptx and images (including MAG and Pi).
- PDF annotations: highlight, underline, strikethrough and sticky notes.
- The PDF menu (Alt+p): merge, split, extract, delete, reorder and rotate pages, passwords, compression, and conversion between PDF and JPEG/PNG.
- Editing of docx paragraphs, xlsx and csv cells, and pptx text, with undo and redo.
- pptx slide show (F5).
- A novel editor for Japanese manuscripts: ruby and emphasis dots, vertical and horizontal writing, publisher formatting, and export to a vertical Word document.
- System information (Alt+i).
- `AWAKE_MINUTES`, which keeps the screen responsive after a pause on the DRM/KMS console.
- Launching other DRM/KMS programs such as rmp-jukebox, with the screen handed over while they run.
- `./configure`, `make install` and `make uninstall`, with optional Pomera DM250 settings (Wi-Fi stabilization and a read-only mount of the internal memory).
