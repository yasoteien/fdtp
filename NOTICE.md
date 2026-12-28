# 使っている物の許諾

FDTP のソース（`src/` などと、描画層の `lib/rmp-platform/`）は、同じ作者が書いた物で、全体を GNU Affero General Public License v3.0 以降（AGPL-3.0-or-later）で配布します。全文は [LICENSE](LICENSE) です。

`lib/rmp-platform/` は、同じ作者の別の作品と共用している描画・入力の層で、FDTP のビルドに要るためここに含めています。

Pomera 用の armhf の .deb には、`fdtp-dict`（ポメラ本体に入っている純正の電子辞書を、その持ち主が FDTP から引くための読み取り）を同梱することがあります。`fdtp-dict` は FDTP とは別のプログラムで、FDTP が起動してその出力を読むだけです。FDTP や AGPL・GPL のライブラリとはつながず（C ライブラリだけ）、バイナリだけで配り、AGPL の対象ではありません。ソースはこのリポジトリに含めていません。辞書のデータはどこにも含めていません。

## このリポジトリに含めている物

| 物 | 場所 | 許諾 |
|---|---|---|
| 東雲フォント（shnm8x16a・shnm8x16r・shnmk16・shnmk12・shnm6x12a） | `data/fonts/` | Public Domain（作者が権利を行使しないと宣言）。Debian の xfonts-shinonome の copyright を `data/fonts/COPYRIGHT.xfonts-shinonome` に同梱 |
| 装丁本モードの画像（紙・表紙・栞） | `data/book/art/` | 使用・再配布は FDTP の一部として使用・再配布する場合に限る（下の節） |
| 読み上げの音声（Mei・タクミ。`mei_normal.htsvoice`・`takumi_normal.htsvoice`） | `data/voices/` | CC BY 3.0（下の節） |

`src/vop.c`・`src/vop.h`（RK3128 のディスプレイコントローラーへの直接出力）は、同じ作者による実装で、例外として MIT ライセンスです。動画の再生機能（`src/video/`）も同じ作者による実装で、FDTP のほかのソースと同じ AGPL-3.0-or-later です。動画のデコードに FFmpeg や GStreamer は使用しておらず、それらのソースコードも含んでいません。H.264・H.265 の既定の量子化行列など、規格で定められた固定テーブルの値はそのまま使っています。`fdtp-video` は GCC の C++ ライブラリ（libstdc++。GPL-3.0、GCC Runtime Library Exception 付き）を利用します。

アイコン（`data/icons/`）は `tools/gen_icon.py` が描いた物で、FDTP と同じ許諾です。

## 装丁本モードの画像（`data/book/art/`）

`data/book/art/` の画像（紙・表紙・栞）は、作者が FDTP のために用意した物です。.deb では `/usr/share/fdtp/book/` にインストールされます。この画像は AGPL の対象ではなく、使用・再配布は FDTP の一部として使用・再配布する場合に限ります。FDTP から切り離して、ほかのソフト・文書・作品などに使う事はできません。

The pictures in `data/book/art/` (paper, cover and bookmarks), installed in `/usr/share/fdtp/book/` by the .deb, were prepared by the author for FDTP. They are not covered by the AGPL. They may be used and redistributed only as part of FDTP, and may not be used apart from FDTP, in other software, documents or works.

## 読み上げの音声（`data/voices/`）

読み上げ（小説用エディタの F4、装丁本モードとテキスト表示の r）で使う 2 つの音声は、MMDAgent Project Team（http://www.mmdagent.jp/ ）が MMDAgent_Example 1.8 で公開している HTS 音声ファイルです。変更せずに同梱しています。.deb では `/usr/share/fdtp/voices/` にインストールされます。

| ファイル | 音声 | 著作権者 | 許諾 |
|---|---|---|---|
| `mei_normal.htsvoice` | HTS Voice "Mei" | Copyright (c) 2009-2018 Nagoya Institute of Technology, Department of Computer Science | CC BY 3.0 |
| `takumi_normal.htsvoice` | HTS Voice "Takumi" | Copyright (c) 2017-2018 Nagoya Institute of Technology, Department of Computer Science | CC BY 3.0 |

ライセンスは Creative Commons Attribution 3.0（CC BY 3.0、https://creativecommons.org/licenses/by/3.0/ ）です。配布元の COPYRIGHT.txt を、`data/voices/COPYRIGHT.mei.txt`・`COPYRIGHT.takumi.txt` として同梱しています。

The two voices for reading aloud, `mei_normal.htsvoice` (HTS Voice "Mei", Copyright (c) 2009-2018 Nagoya Institute of Technology, Department of Computer Science) and `takumi_normal.htsvoice` (HTS Voice "Takumi", Copyright (c) 2017-2018 Nagoya Institute of Technology, Department of Computer Science), are from MMDAgent_Example 1.8 by the MMDAgent Project Team (http://www.mmdagent.jp/), unchanged, under the Creative Commons Attribution 3.0 license (https://creativecommons.org/licenses/by/3.0/). Their COPYRIGHT.txt files are in `data/voices/`.

## ビルド時・実行時に使うライブラリとコマンド

これらはリポジトリには含めていません。各環境の物（Debian のパッケージなど）を使います。

| 物 | 用途 | 許諾 |
|---|---|---|
| MuPDF（libmupdf） | PDF の表示・書き込み、pptx の表示 | AGPL-3.0-or-later（一部 BSD など） |
| jbig2dec（MuPDF が使う） | 〃 | AGPL-3.0-or-later ほか |
| gumbo・MuJS（MuPDF が使う） | 〃 | Apache-2.0・ISC 系 |
| expat | docx・xlsx の XML | MIT |
| zlib | docx・xlsx・zip | zlib |
| OpenSSL 3（libssl・libcrypto、任意） | fdtp-localsend の TLS・証明書・SHA-256 | Apache-2.0 |
| libjpeg-turbo・libpng・giflib・libwebp | 画像 | BSD 系・libpng・MIT・BSD |
| libheif・libde265（任意） | HEIC（iPhone の写真）。組み立てにはつながず、開く時に読むだけ（dlopen）。HEVC を解くコードは FDTP に含まない | LGPL-3.0-or-later |
| uim（libuim） | 日本語入力 | BSD-3-Clause（一部 GPL・LGPL の部分あり） |
| FreeType（libfreetype） | 装丁本モードの文字の描画 | FreeType License（FTL）または GPL-2.0（どちらかを選択） |
| HarfBuzz（libharfbuzz） | 装丁本モードの文字の組版（テキストシェイピング。縦書きの字形） | MIT |
| Noto Serif CJK（fonts-noto-cjk） | 装丁本モードのフォント（実行時に読み込むのみ。同梱しない） | SIL Open Font License 1.1 |
| libdrm・Mesa（GBM・EGL・GLES2）・libxcb | 画面 | MIT 系 |
| lhasa | LHa の解凍 | ISC |
| Open JTalk（open_jtalk）・hts_engine API | 読み上げの音声合成（別のプログラムとして起動するだけで、FDTP にはリンクしない） | BSD-3-Clause |
| NAIST Japanese Dictionary（open-jtalk-mecab-naist-jdic） | 読み上げの辞書（Open JTalk が読む） | BSD-3-Clause |
| aplay（alsa-utils） | 読み上げの再生（PipeWire が無い時。別のプログラムとして起動） | GPL-2.0-or-later |
| pw-play・pw-cli（pipewire-bin、任意） | 読み上げの再生と出力先の検出（別のプログラムとして起動） | MIT |
| bluetoothctl（bluez、任意） | Bluetooth の音声機器への接続（別のプログラムとして起動） | GPL-2.0-or-later |
| zip・unzip（Info-ZIP） | zip の圧縮・解凍 | Info-ZIP License（BSD 系） |

## 実行ファイルにライブラリを添えて配る時

ビルドした `fdtp` と、ポメラに無いライブラリ（libmupdf など）やコマンドをまとめて配る場合は、各ライブラリの許諾の文書（Debian なら `/usr/share/doc/<パッケージ>/copyright`）を添えてください。AGPL の物（MuPDF・jbig2dec）は、ソースの入手先（Debian のソースパッケージなど）も示してください。このリポジトリのようにソースだけを配り、ライブラリは利用者が Debian から取る形なら、この手間はありません。
