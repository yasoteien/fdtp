[日本語](README.md) | English

# FDTP — File & Directory Tool for Pomera

<p align="center"><img src="docs/images/cover.jpg" alt="FDTP" width="640"></p>

<p align="center">
<b>✨ The stock Pomera software didn't have one, so I made a vertical &amp; horizontal novel editor with ruby! ✨</b><br>
(Narou and Kakuyomu notation, publisher-style formatting included)<br><br>
Oh, and while I was at it: a file manager that shows images, Excel, Word, PowerPoint and PDF too!<br>
And while I was at that: merge, split and mark up PDFs too!<br>
PowerPoint? Press F5 for a slide show!<br>
And English screens, for Pomera DM250US folks! 🎉
</p>

![FDTP on a Pomera DM250](docs/images/pomera-filer.jpg)

FDTP is a file manager for the King Jim Pomera DM250 running Debian 13. Its screens and keys follow FD 3.13, the file manager many people used on the NEC PC-98. It runs on the DRM/KMS console and in an X11 window.

The screens are in English or Japanese:

- On the first start, FDTP asks which language to use and saves the answer in `~/.fdtprc`.
- You can change it later in the customizer (`z`), or with `LANGUAGE=auto|ja|en` in `~/.fdtprc`.
- With `auto`, FDTP follows `LANG`: Japanese for `ja_*`, English for everything else.

## Features

**File manager**
- The internal commands and keys of FD 3.13: copy, move, delete (directories too), rename, attributes, make directory, tree, find, and more. Press `h` or `?` for the list of keys.
- The Pomera's Alt key works. The Alt commands can also be reached with Shift+F1 to F10 and Ctrl+letter.
- Archives: browse, create and extract tar (gz, bz2, xz), zip and LHa.
- Split a file into pieces (Alt+n, 10 MB each by default) and join them again (Alt+h).
- LocalSend (Alt+l): exchange files with an iPhone, Mac and other devices. The other device can also download them in a browser.
- System information (Alt+i): screen output, key devices, memory, disk, battery, the GPU power setting, and more.

**Viewers and editors** (`v` or Enter)
- Text, with a choice of encodings (Shift_JIS, EUC-JP, ISO-2022-JP, UTF-8, UTF-16) and line numbers. Hex view with `b`.
- PDF: view pages, and mark them up with highlight, underline, strikethrough and sticky notes. The marks are saved as standard PDF annotations, so other PDF readers show them too.
- The PDF menu (Alt+p): merge, split, extract, delete, reorder and rotate pages, add or remove a password, compress, PDF to JPEG, and JPEG/PNG to PDF. Everything runs on the Pomera; nothing is sent anywhere.
- docx: edit paragraphs. xlsx and csv: edit cells, with recalculation of common functions. Undo and redo with Ctrl+z and Ctrl+y (100 steps by default).
- pptx: edit the text on the slides, and show them full screen with F5 (Esc to return).
- Images: JPEG, PNG, GIF, BMP, WebP, HEIC (iPhone photos, with libheif), and the PC-98 formats MAG and Pi.
- Video (since 1.23, Pomera DM250 only): plays MP4, MOV and M4V files (H.264 or H.265, up to 1920x1080). Picture only, no sound. It needs pomera-kernel 2026.12.29 or later. Known issue: while a large file is being written to the SD card, the picture may stop for a few seconds. How to use the DM250's video decoder in your own programs is described in [docs/video-hardware.md](docs/video-hardware.md) (in Japanese).

**Novel editor** (`e` or F9)
- A writing editor for Japanese manuscripts. It shows ruby (furigana) and emphasis dots from the notation used by Japanese web novel sites, and writes vertically or horizontally.
- F2 formats the text to a publisher's style, switches between manuscript and web layout, and exports a vertical Word document (.docx).
- Japanese input uses uim (Mozc).
- The editor works the same with English screens; only the screen text changes.

**Book mode** (since 1.20; Ctrl+b in the file manager, Ctrl+j for the Pomera's diary)
- Reads a manuscript (a text or Markdown file, or Kakuyomu's export zip) laid out as vertical two-page spreads of a book, with a cover, contents and bookmarks. It handles ruby, frontispieces and illustrations, Aozora Bunko notes and CriticMarkup corrections, and `x` exports the whole book to a vertical Word document for publishers.
- Reads the Pomera's own diary (`Pomera_memo`) as one book per year, with a bookshelf and a calendar as the contents. A copy of `Pomera_memo` reads the same way, so a backed-up diary can be read anywhere.
- Text is drawn in Noto Serif CJK JP (`fonts-noto-cjk`).

**Reading aloud for proofreading** (since 1.21; F4 in the novel editor, `r` in the book mode and the text view)
- Reads Japanese text aloud one sentence at a time. The sentence being read is highlighted in the selection colour and scrolled into view; the book mode turns its pages by itself.
- Any key stops at the sentence being read. In the editor the cursor is left at the start of that sentence, so you can fix it and press F4 to read on. The book mode and the text view go on from where they stopped with `r`. In the book mode, `e` after stopping opens the paragraph being read in the editor.
- Two voices: Mei (female) and Takumi (young male). The voice, speed and audio output are set with `TTS_VOICE`, `TTS_SPEED` and `TTS_OUTPUT` (or with `z`).
- The Pomera has no speaker and no headphone jack, so the sound comes from USB audio or Bluetooth earphones and the like. Bluetooth works when you log in on the screen.
- Speech synthesis uses Open JTalk. Some kanji are misread (for example, 市場 as "shijō" and 最中 as "saichū" where "ichiba" and "monaka" are meant). There is no way to register readings yet.

**Three editors** (the same keys in the file list and in the book mode; the Pomera's own editor, and Ctrl+e in the book mode, since 1.22)
- `e`: FDTP's novel editor. Ctrl+e: an external editor. Alt+e: the Pomera's own editor.
- `EDITOR` in the settings (`z` or `~/.fdtprc`) chooses the editor for Ctrl+e. Example lines for `~/.fdtprc`: `EDITOR="emacs -nw"`, `EDITOR=micro`, or `EDITOR=/usr/local/bin/myeditor` (the absolute path of an editor you made). The path of the file is passed as the last argument. If `EDITOR` in the settings is empty, FDTP looks at the environment variables `$VISUAL` and `$EDITOR`, and uses `vi` if neither is set.

**The Pomera's own editor** (since 1.22, Pomera DM250 only; Alt+e in the file list and in the book mode)
- Opens the document in the Pomera's own editor, with ATOK and the stock dictionaries. The editor takes over the whole screen; Ctrl+s saves, and Alt+Esc returns to FDTP.
- In the book mode, it opens the file of the open book (in a diary, that day's file). On return, the book is read again and shows the place where you were. You can listen with `r` and fix what sounds wrong with Alt+e (the stock editor opens the document at its beginning).
- To get ready, run `sudo apt install pomera-stock`, and `sudo pomera-stock-setup` once. The stock software is not distributed; the setup takes it from your own Pomera.
- Without `pomera-stock`, Alt+e opens the external editor in the file list (as Ctrl+e does) and the novel editor in the book mode.
- It works from FDTP on the console (not over ssh), with documents that have an extension of 1 to 3 letters (`.txt`, `.md` and so on), up to 1.5 MB.
- If you return without saving, the changes are kept aside, and Alt+e on the same file goes on from there. Until you save them, Alt+e does not open any other file.

**Screen**
- On the Pomera's 1024x600 screen, FDTP shows 85 columns by 25 rows. On larger screens, use `--size auto` or `--size 160x45`.
- In an X11 window, Alt+Enter or F11 switches to full screen (or start with `--fullscreen`).

**The Pomera's stock dictionaries and ATOK's proper nouns** (since 1.18, Pomera DM250 only)

- The novel editor looks words up in the dictionaries stored in the Pomera itself (Kadokawa thesaurus, Meikyo Japanese, Genius English-Japanese and Japanese-English): Ctrl+j for the selection or the word at the cursor, F3 for a typed word.
- The proper nouns of ATOK's sports, anime and entertainment dictionaries can be added to the Japanese input (Mozc).
- The dictionaries are read in place from the Pomera's internal memory, mounted read-only, by `fdtp-dict`, which comes with the armhf .deb for the Pomera (binary only, not under the AGPL) and works only on a Pomera that has them. No dictionary data is included anywhere.
- The novel editor keeps the previous file in `~/.fdtp/backup/` at the first save after opening (3 versions).

**Mouse, more windows, drag and drop in the X11 window** (since 1.17)

The X11 mode now works with the mouse. It also has FDTM's (the macOS version's) multiple windows and drag and drop, though on the Pomera's small screen these may be hard to use (they are useful when FDTP runs on an ordinary Debian 13).

- Click selects, double click opens, Ctrl+click marks or unmarks, Shift+click marks a range, the wheel moves up and down.
- Ctrl+n starts another FDTP in the current directory (another window; the second goes to the right edge of the screen, the third to the left). In the filer of an X11 window, Ctrl+n does this instead of narrowing the pane.
- Drag and drop between FDTP windows, file managers (such as Thunar) and the desktop, both ways. Dragging a marked line takes all marked files; another line, just that one. Dropped on a directory's line, files go into it. Within one file system they are moved, otherwise copied; Ctrl copies, Shift moves (as in X file managers). One drop takes files from one directory only.

```
fdtp [--kms|--x11] [--fullscreen] [--size auto|COLSxROWS] [DIRECTORY]
fdtp -v      # print the version
```

## Screenshots

The novel editor (ruby and emphasis dots) and the F2 conversion menu.

| Horizontal | Vertical | F2 conversion |
|---|---|---|
| ![Horizontal editor](docs/images/novel-horizontal.png) | ![Vertical editor](docs/images/novel-vertical.png) | ![Conversion menu](docs/images/novel-convert.png) |

## Install

### On a Pomera DM250, the SD image is recommended

For the Pomera DM250 (Japanese model) there is a Debian 13 SD image with its own kernel (pomera-kernel) that comes with FDTP and the recommended settings already applied: https://github.com/yasoteien/pomera-dm250-image. Its users do not need to run `./configure`. The internal memory and the stock dictionaries are set up on the first boot; when that cannot be done, the login message points to `sudo fdtp-pomera-setup`.

FDTP looks after only this image (pomera-kernel). The workarounds for the kernel of ichinomoto's Debian 13 image for the D250 — Wi-Fi PIO and automatic restart, PD hub charging, the CVE-2026-98432 mitigation — and their questions were frozen in 1.18, which is kept as the tag `v1.18` and the branch `ichinomoto-kernel`.

- On that kernel, from 1.19 on, `./configure`, `fdtp-pomera-setup` and the .deb's install ask nothing about the Pomera, change nothing, and say so.
- Workarounds installed with 1.18 or earlier keep working. Any that are left are listed with how to remove them with the 1.18 scripts.

### From a release (.deb)

The [Releases](https://github.com/yasoteien/fdtp/releases) page has `.deb` packages for the Pomera (armhf) and for PCs (amd64).

```sh
sudo apt install ./fdtp_1.01-1_armhf.deb   # on a PC: ./fdtp_1.01-1_amd64.deb
sudo fdtp-pomera-setup      # optional: the Pomera settings described below
```

### From the source

```sh
./configure
make -j4
sudo make install           # sudo make uninstall removes it
```

`./configure` checks for the libraries the build needs. If something is missing, it stops and prints the `sudo apt install` line with the Debian package names. It then asks a few questions. Each question comes after a short explanation of what it does and how to undo it.

1. **Language** of the screens: Japanese, English, or auto (follow `LANG`). You can change it later with `z`.
2. **Only on a Pomera DM250 with pomera-kernel**: Wi-Fi power saving (on by default). Answering no turns it off (it writes `/etc/NetworkManager/conf.d/90-pomera-wifi-powersave.conf`). To undo: `sudo sh scripts/pomera/pomera_wifi_ps.sh on`.
3. **Only on a Pomera DM250 with pomera-kernel**: mount the internal memory at `/mnt/pomera-internal`. Choose read-only (default), read-write, or no mount. If the location is not found, the question is skipped and the previous setting stays. To stop mounting it, run `sudo sh scripts/pomera/pomera_mount_internal.sh unpersist`.
   - If you choose read-write, setup explains the risks and asks again. A file being written when the Pomera freezes may not be recoverable.
   - On boot, if the dirty flag is set, `fsck.fat -n` from `dosfstools` checks the memory without writing. It does not repair it automatically. If a problem is found, the memory is mounted read-only and you are notified at login and when FDTP starts.
4. **Only on a Pomera DM250 with pomera-kernel**: when `/etc/adjtime` says local time (LOCAL), whether to read the hardware clock as UTC.

On a Pomera DM250 with another kernel (ichinomoto's image), no Pomera questions are asked (see "On a Pomera DM250, the SD image is recommended" above).

Options: `--yes` (take the defaults), `--lang=ja|en|auto`, `--prefix=DIR` (default `/usr/local`), `--no-pomera` (skip the Pomera questions). `sudo make uninstall` does not undo the Pomera settings; it prints how to undo them.

#### Packages for the build

C11 compiler (gcc or clang), GNU make, Python 3 (standard library only, for generated tables and tests), and pkg-config. Libraries (Debian package names):

| For | Packages |
|---|---|
| Screen (DRM/KMS, EGL, GLES2) | libdrm-dev libgbm-dev libegl-dev libgles-dev |
| X11 window (optional; without it, DRM/KMS only) | libxcb1-dev |
| PDF and pptx | libmupdf-dev |
| Images | libjpeg-dev libpng-dev libgif-dev libwebp-dev |
| docx, xlsx, zip | zlib1g-dev libexpat1-dev |
| Book mode (text shaping) | libfreetype-dev libharfbuzz-dev |
| Japanese input (optional) | libuim-dev |
| Video (optional; a C++17 compiler) | g++ |
| LocalSend (optional) | libssl-dev |

`libheif1` and `libheif-plugin-libde265`, for HEIC, are not needed to build (FDTP loads them when it opens a HEIC file).

At run time, archives use the `zip`, `unzip`, `lhasa` and `tar` commands. The book mode needs `fonts-noto-cjk` (a recommended package of the .deb). Reading aloud needs `open-jtalk`, `open-jtalk-mecab-naist-jdic` and `alsa-utils`, plus `pipewire-bin` for Bluetooth; the .deb depends on the first three and recommends `pipewire-bin`. Without them the reading-aloud keys do nothing and are not shown in the help.

#### Cross-building for the Pomera

Building on the Pomera works but is slow. On an amd64 Debian 13 machine:

1. Install `gcc-arm-linux-gnueabihf` and run `dpkg --add-architecture armhf` (needs root).
2. Run `tools/make_sysroot.sh` to collect the armhf libraries into `~/work/sysroot-armhf` (no root needed).
3. `make CROSS=arm-linux-gnueabihf-` builds `build-arm-linux-gnueabihf/fdtp`.

#### Tests

`make check` runs the tests without a screen (`--headless`). It also works on macOS, where `make preview DIR=~ OUT=preview.ppm` writes a screen to an image (Homebrew: `jpeg-turbo libpng giflib webp freetype harfbuzz`). `tests/check_*.py --build build` are the tests for each feature. `check_novel_format.py` compares against manuscripts that are not in this repository and is skipped without them. `check_pdf.py` runs on a real Pomera over ssh. The book mode's tests (`check_book_font.py`, `check_book_layout.py`, `check_book_view.py`) take a font file such as Noto Serif CJK JP with `--font`.

## Updating

Install the new version over the old one; there is no need to remove it first. Check the current version with `fdtp -v`.

Where the FDTP apt repository is set up (as on the SD image for the Pomera DM250), update with the command below. It also installs the packages that 1.21's reading aloud needs (`open-jtalk` and others).

```sh
sudo apt update && sudo apt upgrade
```

On January 1, 2027 the signing key of the apt repository for the Pomera DM250 changed from Ed25519 to RSA 4096. Signing with the old Ed25519 key is planned to end on December 31, 2027. **Please update with the command above at least once during 2027**: it also installs the new public key, in the package `pomera-archive-keyring`. See "Signing keys of the apt repositories" in the [pomera-kernel README](https://github.com/yasoteien/pomera-kernel/blob/main/README.en.md).

If you installed a .deb, install the new one with `sudo apt install ./fdtp_<new-version>-1_armhf.deb`. If you installed from source, get the new source and run `./configure`, `make -j4` and `sudo make install`.

The program, helper, menu and manual are replaced. Your `~/.fdtprc`, input history and LocalSend certificate stay. Only the language line in `/etc/fdtprc` changes. A Pomera setting is replaced if you choose a different answer, and kept if the question is skipped.

## Battery

FDTP draws with the GPU, so it uses more battery than King Jim's own editor (the Pomera mode). For long writing sessions, consider switching between the two.

The Debian kernel lets the GPU sleep after 0.2 seconds of idle time, which makes the screen respond late after a pause. FDTP handles this in two ways:

- **AWAKE_MINUTES** (default 15, 0 to turn it off): for this many minutes after the last key, FDTP keeps the GPU and the screen awake on the DRM/KMS console. Set it in `~/.fdtprc` or with `z`.
- **The GPU sleep delay** (optional, needs root): to change the 0.2 seconds to 15 minutes, put this line in `/etc/udev/rules.d/91-pomera-gpu.rules` and reboot:
  ```
  ACTION=="add", SUBSYSTEM=="platform", KERNEL=="10090000.gpu", ATTR{power/autosuspend_delay_ms}="900000"
  ```

Alt+i shows the current values of both.

## Launching other programs

FDTP can also serve as a launcher. When it starts another program that draws on DRM/KMS, such as rmp-jukebox (Retro MIDI Player), FDTP gives up the screen and takes it back when the program exits, so the two do not get in each other's way.

- Enter or `v` on `.mid`, `.rcp`, `.r36` and `.g36` files starts rmp-jukebox. Ctrl+p or Alt+r opens any file with it.
- Add your own associations with `launch` lines in `~/.fdtprc`, for example `launch .ext "command %C"` (`%C` is the file).
- Since 1.23, any key can start a program. With `bind @t EXEC "x68"` in `~/.fdtprc`, Alt+t (`@t`) in the file list starts that program, and the list is back when it ends. `EXEC` is for programs that draw on the screen themselves, such as games, emulators and players. For commands that print text, leave `EXEC` out: `bind @d "df -h"`.

![rmp-jukebox started from FDTP](docs/images/rmp-jukebox.jpg)

The iOS version is on the App Store as [Retro MIDI Player Mobile](https://apps.apple.com/us/app/retro-midi-player-mobile/id6802171148).

## What has been tested

FDTP has been tested only on the Japanese Pomera DM250 and on PCs.

- **Pomera DM250US** (US model): not tested. Its keyboard is a US layout and the arrow keys are arranged differently. We have not checked whether Alt and the right Shift come from the same device (gpio-keys), or whether the internal memory is in the same place.
- **Pomera DM200**: not tested. It has the same SoC (Rockchip RK3128) and a 1024x600 screen, but we do not know whether a Debian 13 image for it gives DRM/KMS, and it has only 512 MB of memory. `./configure` asks the Pomera questions only on a DM250.
- **Raspberry Pi and other machines** with Debian 13 and DRM/KMS: expected to work, but not tested on real hardware.
- On the Pomera DM250, FDTP is tested with the own SD image (pomera-kernel). Tests on the kernel of ichinomoto's image ended with 1.18.

FDTP comes with no warranty, as stated in sections 15 and 16 of the AGPL. If something does not work on your machine, you are welcome to fix it in your own copy.

## Reporting problems

Bug reports in Issues are welcome. Please include:

- The machine (Japanese DM250, DM250US, PC, Raspberry Pi, ...) and the Debian version
- The output of `fdtp -v`
- The screen language, and whether you use DRM/KMS or X11
- The steps to reproduce, what you expected, and what happened
- A screenshot or photo, if you can

**Pull requests are not accepted.** If you want to change FDTP, please fork it and make your own version under the AGPL. The same goes for the English text: if you would like it to read differently, your own version is welcome.

## License

FDTP is licensed under the **GNU Affero General Public License v3.0 or later (AGPL-3.0-or-later)**. See [LICENSE](LICENSE) for the full text. FDTP uses MuPDF and jbig2dec, which are AGPL-3.0-or-later, so FDTP uses a license that can be combined with them.

Third-party components and their licenses are listed in [NOTICE.md](NOTICE.md). The book mode's pictures (`data/book/art/`) are not covered by the AGPL; they may be used only as part of FDTP (NOTICE.md). The voices for reading aloud (`data/voices/`) are under CC BY 3.0 (NOTICE.md).

## Name and look

FDTP is a separate work by a different author. It follows the keys and screens of FD (by A. Idei), the file manager for MS-DOS and the PC-98. It is not related to FD or FDclone. No text or messages are copied from FD; all text in FDTP is new.

"Pomera" is a trademark of King Jim Co., Ltd. FDTP is unofficial and is not affiliated with King Jim.

## Acknowledgments

- FD, by A. Idei, which FDTP follows. The FDclone manual page helped with the mapping of internal commands to keys.
- The authors of the Shinonome fonts. Every character on the screen is drawn with them, except in the book mode.
- The authors of Noto Serif CJK (Adobe and Google), the book mode's font.
- The authors of MuPDF (Artifex), expat, zlib, libjpeg-turbo, libpng, giflib, libwebp, FreeType, HarfBuzz, uim, lhasa and Info-ZIP.
- The authors of Open JTalk and the hts_engine API, and of the voices Mei and Takumi (MMDAgent_Example, Nagoya Institute of Technology), used for reading aloud.
- The people who opened the way to running Debian on the Pomera DM250.

## Author

yasoteien
