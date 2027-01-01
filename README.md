日本語 | [English](README.en.md)

# FDTP — File & Directory Tool for Pomera

<p align="center"><img src="docs/images/cover.jpg" alt="FDTP" width="640"></p>

<p align="center">
<b>✨ ポメラ純正ソフトにないから、ルビ振り対応の縦横表示エディタ作りました！ ✨</b><br>
（なろう・カクヨム対応、出版社向け整形付き）<br><br>
あ、ついでに画像・Excel・Word・PowerPoint・PDF も見えるファイラーもつけたよ！<br>
ついでのついでに、PDF の結合・分割・書き込みもつけたよ！<br>
パワポは F5 でスライドショーもできるよ！<br>
英語の画面もつけたよ！（US 版ポメラの人へ）🎉
</p>

![ポメラ DM250 で動く FDTP](docs/images/pomera-filer.jpg)

FDTP は、キングジムのポメラ DM250 に Debian 13 を入れた環境で動くファイラーです。PC-98 で広く使われたファイラー FD 3.13 の画面と操作を手本にしています。DRM/KMS のコンソールでも、X11 のウィンドウでも動きます。

画面の言語は日本語と英語です。

- 初めて起動した時に、どちらを使うかを聞きます。答えは `~/.fdtprc` に書きます。
- あとから設定（`z`）や、`~/.fdtprc` の `LANGUAGE=auto|ja|en` で変えられます。
- `auto` のときは `LANG` に従います。`ja_*` なら日本語、それ以外は英語です。

## 主な機能

**ファイラー**
- FD 3.13 の内部コマンドとキーを持っています。コピー・移動・削除（ディレクトリも）・名前の変更・属性・ディレクトリの作成・ツリー・検索などです。`h` か `?` でキーの一覧が出ます。
- ポメラの Alt キーが使えます。Alt の操作は Shift+F1〜F10 と Ctrl+英字でもできます。
- 書庫: tar（gz・bz2・xz）・zip・LHa の閲覧・作成・解凍ができます。
- ファイルの分割（Alt+n。既定は 10 MB ごと）と結合（Alt+h）。
- LocalSend（Alt+l）: iPhone・Mac などとファイルを送り合えます。相手がブラウザで受け取る事もできます。
- システム情報（Alt+i）: 画面の出力、キーの装置、メモリ、ディスク、電池、GPU の省電力の設定などを見られます。

**ビューワとエディタ**（`v` か Enter）
- テキスト: 文字コード（Shift_JIS・EUC-JP・JIS・UTF-8・UTF-16）を選べます。行番号も出せます。`b` で 16 進表示です。
- PDF: ページを見るほか、ハイライト・下線・取り消し線・付箋を書き込めます。PDF の標準の注釈として保存するので、ほかの PDF のソフトでも見えます。
- PDF のメニュー（Alt+p）: 結合・分割・ページの抽出・削除・並べ替え・回転、パスワードの設定と解除、圧縮、PDF から JPEG、JPEG・PNG から PDF。どれもポメラの中だけで行い、外へは何も送りません。
- docx は段落を直せます。xlsx と csv はセルを直せて、よく使う関数は計算し直します。Ctrl+z で取り消し、Ctrl+y でやり直しです（既定で 100 段）。
- pptx: スライドの文字を直せます。F5 でスライドを画面いっぱいに出します（Esc で戻ります）。
- 画像: JPEG・PNG・GIF・BMP・WebP・HEIC（iPhone の写真。libheif があれば）と、PC-98 の MAG・Pi。
- 動画（1.23 から、ポメラ DM250 のみ）: MP4・MOV・M4V（H.264・H.265、最大 1920×1080）を再生できます。映像のみで、音声は出ません。pomera-kernel 2026.12.29 以降が必要です。なお、大きなファイルを SD カードに書き込んでいる間は、映像が数秒止まることがあります（既知の問題）。DM250 の動画デコーダーを自作ソフトで使う方法は [docs/video-hardware.md](docs/video-hardware.md) にまとめました。

**小説用エディタ**（`e` か F9）
- 日本語の原稿を書くためのエディタです。なろう・カクヨムのルビ記法（`｜漢字《かんじ》`、`《《傍点》》`）を、画面の上でルビと傍点にして見せます。縦書きでも横書きでも書けます。
- F2 で、出版社の書式への整形、原稿形式と Web 形式の切り替え、Word の縦書きの文書（.docx）の書き出しができます。
- 日本語入力は uim（Mozc）を使います。
- 英語の画面でも同じように使えます。変わるのは画面の文言だけです。

**装丁本モード**（1.20 から。ファイラーで Ctrl+b、ポメラの日記は Ctrl+j）
- 原稿（テキスト・Markdown・カクヨムの書き出しの zip）を、表紙・目次・栞の付いた縦書きの本の見開きに組んで読めます。ルビ・口絵・挿絵・青空文庫の注記・CriticMarkup の朱入れに対応し、`x` で本 1 冊を出版社向けの Word（縦書き）に出力できます。
- ポメラ純正の日記（`Pomera_memo`）を、1 年 1 冊の本として本棚とカレンダーの目次で読めます。`Pomera_memo` をコピーしたフォルダ（ディレクトリ）も同じように読めるので、日記のバックアップを手元で読み返せます。
- 字は Noto Serif CJK JP（`fonts-noto-cjk`）で描きます。

**推敲用の読み上げ**（1.21 から。小説用エディタで F4、装丁本モードとテキスト表示で `r`）
- 原稿を 1 文ずつ読み上げます。読んでいる文は選択範囲と同じ色で強調し、画面の外に出るとスクロールします。装丁本モードでは自動でページをめくります。
- どのキーを押しても、読んでいた文で止まります。エディタではカーソルがその文の先頭に来るので、そのまま直して、F4 で続きから読み上げられます。装丁本モードとテキスト表示は `r` で止めた位置から続けます。装丁本モードで止めた後に `e` を押すと、読んでいた段落をエディタで開きます。
- 声は Mei（女性）とタクミ（若い男性）の 2 つです。声・速さ・出力先は `TTS_VOICE`・`TTS_SPEED`・`TTS_OUTPUT` で設定できます（`z` でも変えられます）。
- ポメラ本体にはスピーカーもイヤホン端子もないので、音は USB オーディオか Bluetooth のイヤホンなどから出します。Bluetooth は、ポメラ本体の画面（コンソール）からログインしている時に使えます（SSH だけで接続している場合は使えません）。
- 音声合成には Open JTalk を使います。漢字の読み違いがあります（例: 「市場（いちば）」を「しじょう」、「最中（もなか）」を「さいちゅう」と読む）。読みを登録する機能はまだありません。

**3 つのエディタ**（一覧でも装丁本モードでも同じキー。Alt+e の純正エディタと、装丁本モードの Ctrl+e は 1.22 から）
- `e`: FDTP の小説用エディタ。Ctrl+e: 外部のエディタ。Alt+e: ポメラの純正エディタ。
- Ctrl+e のエディタは、設定の `EDITOR` で変えられます（`z` か `~/.fdtprc`）。`~/.fdtprc` に書く例: `EDITOR="emacs -nw"`、`EDITOR=micro`、`EDITOR=/usr/local/bin/myeditor`（自作のエディタの絶対パス）。開くファイルのパスは、最後の引数として渡されます。設定の `EDITOR` が空の時は、環境変数の `$VISUAL`、`$EDITOR` の順に確認し、どちらも無ければ `vi` を使います。

**ポメラの純正エディタで開く**（1.22 から、ポメラ DM250 だけ。一覧と装丁本モードで Alt+e）
- 選んだ文書を、ポメラの純正エディタ（ATOK と電子辞書付き）で開きます。画面全体が純正エディタに切り替わり、Ctrl+s で保存し、Alt+Esc で FDTP に戻ります。
- 装丁本モードでは、今開いている本のファイル（日記はその日のファイル）を開きます。戻ると本を読み直し、元の場所を表示します。`r` の読み上げを聞き、気になった箇所があれば Alt+e で純正エディタを開いて直す、という推敲ができます（純正エディタでは文書の先頭が開きます）。
- 準備として、`sudo apt install pomera-stock` を実行し、最初の 1 回だけ `sudo pomera-stock-setup` を実行します。純正のソフトウェアは配布していません。セットアップの時に、お使いのポメラ本体から取り出します。
- `pomera-stock` がない場合、Alt+e を押すと、一覧では外部のエディタ（Ctrl+e と同じ）、装丁本モードでは小説用エディタが開きます。
- コンソールの FDTP でだけ使えます（SSH で接続した端末からは使えません）。開けるのは、拡張子が 1〜3 文字の文書（`.txt`、`.md` など）で、ファイルサイズは 1.5MB までです。
- 保存せずに戻ると、変更は控えに残ります。同じファイルを Alt+e で開くと、続きから書けます。保存するまで、別のファイルは Alt+e で開けません。

**画面**
- ポメラの 1024x600 の画面では、85 桁 25 行です。広い画面では `--size auto` や `--size 160x45` で桁と行を増やせます。
- X11 のウィンドウでは、Alt+Enter か F11 で全画面になります（`--fullscreen` で始めから全画面）。

**ポメラ純正の電子辞書と ATOK の固有名詞**（1.18 から、ポメラ DM250 だけ）

- 小説用エディタで、ポメラ本体に入っている純正の電子辞書（角川類語新辞典・明鏡国語辞典・ジーニアス英和辞典・ジーニアス和英辞典）を引けます。Ctrl+j で選んだ語・カーソルの所の語を、F3 で打った語を引きます。
- ATOK のスポーツ・アニメ・エンタメ辞書の固有名詞を、日本語入力（Mozc）に足せます。
- 辞書は、ポメラ本体の内蔵メモリを読み取り専用でつないで、その場で読みます。読むのは Pomera 用の armhf の .deb に入っている `fdtp-dict`（バイナリだけで配布、AGPL の対象外）で、辞書の入ったポメラの上でだけ動きます。辞書のデータは、どこにも含めていません。
- 小説用エディタは、開いてから最初の保存の時に、元のファイルを `~/.fdtp/backup/` に控えます（3 世代）。

**X11 のウィンドウのマウス・複数の窓・ドラッグ＆ドロップ**（1.17 から）

X11 モードでマウスに対応しました。macOS 用である FDTM の複数ウィンドウ、ドラッグ＆ドロップにも対応しましたが、ポメラの画面サイズではその機能は難しいかもしれません（通常の Debian 13 で動かす場合は有効ですが）。

- クリックで選ぶ、ダブルクリックで開く、Ctrl+クリックで＊印を付ける・外す、Shift+クリックで範囲に＊印、ホイールで上下。
- Ctrl+n で、今のディレクトリでもう 1 つ FDTP を起動します（別のウィンドウ。2 つ目は画面の右端、3 つ目は左端に置きます）。X11 のウィンドウのファイラーでは、Ctrl+n は「窓を狭める」ではなくこちらです。
- ドラッグ＆ドロップ: FDTP のウィンドウどうし、ファイルマネージャー（Thunar など）、デスクトップとの間で、出す・受けるの両方。＊印の行をドラッグすると＊印の物を全部、それ以外の行ならその 1 つです。ディレクトリの行に落とすとその中へ。同じファイルシステムなら移動、違えばコピー。Ctrl でコピー、Shift で移動（X のファイルマネージャーと同じ）。一度に落とせるのは 1 つのディレクトリから出した物だけです。

```
fdtp [--kms|--x11] [--fullscreen] [--size auto|COLSxROWS] [DIRECTORY]
fdtp -v      # 版を出す
```

## 画面

小説用エディタ（ルビと傍点）と、F2 の変換の選択です。

| 横書き | 縦書き | F2 の変換 |
|---|---|---|
| ![横書きのエディタ](docs/images/novel-horizontal.png) | ![縦書きのエディタ](docs/images/novel-vertical.png) | ![変換の選択](docs/images/novel-convert.png) |

## 入れ方

### ポメラ DM250 では SD イメージをおすすめします

ポメラ DM250（日本語版）には、FDTP とおすすめの設定が最初から入った Debian 13 の SD イメージ（自前のカーネル pomera-kernel）を用意しています: https://github.com/yasoteien/pomera-dm250-image 。イメージの利用者は `./configure` を流す必要はありません。内蔵メモリと純正の電子辞書は最初の起動で自動で設定し、できなかった時はログインの時に `sudo fdtp-pomera-setup` を案内します。

FDTP が面倒を見るのは、このイメージ（pomera-kernel）だけです。ichinomoto 氏の Debian 13 イメージ（D250 用）のカーネル向けの対策（Wi-Fi の PIO・停止時の自動再起動、PD ハブ経由の充電、CVE-2026-98432 の対策）とその設問は、1.18 で凍結しました。1.18 はタグ `v1.18` と branch `ichinomoto-kernel` に残してあります。

- そのカーネルで 1.19 以降を入れると、`./configure`・`fdtp-pomera-setup`・.deb の導入は、ポメラの設定を何も聞かず何も変えず、その旨を出します。
- 1.18 までに入れた対策は、そのまま動きます。残っている物があれば、その一覧と、1.18 の台本での外し方を出します。

### リリースの .deb から

[Releases](https://github.com/yasoteien/fdtp/releases) に、ポメラ向け（armhf）と PC 向け（amd64）の `.deb` があります。

```sh
sudo apt install ./fdtp_1.01-1_armhf.deb   # PC は ./fdtp_1.01-1_amd64.deb
sudo fdtp-pomera-setup      # 任意。下に書いたポメラの設定
```

### ソースから

```sh
./configure
make -j4
sudo make install           # 消すときは sudo make uninstall
```

`./configure` は、ビルドに要るライブラリがあるかを調べます。足りない物があれば止まり、Debian のパッケージ名を入れた `sudo apt install` の行を出します。続けて、いくつか質問をします。どの質問も、先に何をするかと戻し方を短く説明してから聞きます。

1. **画面の言語**: 日本語・English・auto（`LANG` に従う）。あとから `z` でも変えられます。
2. **ポメラ DM250 で pomera-kernel の時だけ**: Wi-Fi の省電力（既定はオン）。「いいえ」でオフにします（`/etc/NetworkManager/conf.d/90-pomera-wifi-powersave.conf` を置きます）。戻すには `sudo sh scripts/pomera/pomera_wifi_ps.sh on` です。
3. **ポメラ DM250 で pomera-kernel の時だけ**: 内蔵メモリを `/mnt/pomera-internal` へつなぎます。読み取り専用（既定）・読み書き・マウントしない、の 3 つから選びます。場所が見つからない時は質問を飛ばし、前の設定を残します。やめるには `sudo sh scripts/pomera/pomera_mount_internal.sh unpersist` です。
   - 読み書きを選ぶと、注意を説明してもう一度確認します。止まった時に書いていたファイルは、元に戻らない事があります。
   - 起動時に使用中の印が残っていた時だけ、`dosfstools` の `fsck.fat -n` で点検します。自動修復はしません。問題があれば読み取り専用でつなぎ、ログイン時と FDTP の起動時に知らせます。
4. **ポメラ DM250 で pomera-kernel の時だけ**: `/etc/adjtime` が現地時間（LOCAL）の時、内蔵時計を UTC として読む設定に変えるかを聞きます。

ポメラ DM250 でほかのカーネル（ichinomoto 氏のイメージ）の時は、ポメラの質問はしません（上の「ポメラ DM250 では SD イメージをおすすめします」）。

オプション: `--yes`（既定の答えで進む）、`--lang=ja|en|auto`、`--prefix=DIR`（既定は `/usr/local`）、`--no-pomera`（ポメラの質問をしない）。`sudo make uninstall` はポメラの設定を戻しません。戻し方を表示します。

#### ビルドに要る物

C11 のコンパイラ（gcc か clang）、GNU make、Python 3（表の生成と試験に使います。標準ライブラリだけです）、pkg-config。ライブラリ（Debian のパッケージ名）は次のとおりです。

| 用途 | パッケージ |
|---|---|
| 画面（DRM/KMS・EGL・GLES2） | libdrm-dev libgbm-dev libegl-dev libgles-dev |
| X11 のウィンドウ（任意。無ければ DRM/KMS だけ） | libxcb1-dev |
| PDF・pptx | libmupdf-dev |
| 画像 | libjpeg-dev libpng-dev libgif-dev libwebp-dev |
| docx・xlsx・zip | zlib1g-dev libexpat1-dev |
| 装丁本モード（文字の組版・テキストシェイピング） | libfreetype-dev libharfbuzz-dev |
| 日本語入力（任意） | libuim-dev |
| 動画（任意。C++17 対応のコンパイラ） | g++ |
| LocalSend（任意） | libssl-dev |

HEIC を開く `libheif1`・`libheif-plugin-libde265` は、組み立てには要りません（開く時に読み込みます）。

実行時、アーカイブの操作には `zip`・`unzip`・`lhasa`・`tar` のコマンドを使います。装丁本モードには `fonts-noto-cjk` が必要です。.deb では推奨パッケージ（Recommends）として扱います。読み上げには `open-jtalk`・`open-jtalk-mecab-naist-jdic`・`alsa-utils` が必要で、Bluetooth で聞く時は `pipewire-bin` も必要です。.deb では `open-jtalk`・`open-jtalk-mecab-naist-jdic`・`alsa-utils` の 3 つを依存パッケージ（Depends）、`pipewire-bin` を推奨パッケージとして扱います。依存パッケージがない場合、読み上げのキーは無効になり、ヘルプにも表示されません。

#### ポメラ用のクロスビルド

ポメラの上でもビルドできますが、時間がかかります。amd64 の Debian 13 では次のとおりです。

1. `gcc-arm-linux-gnueabihf` を入れ、`dpkg --add-architecture armhf` を済ませます（ここだけ root が要ります）。
2. `tools/make_sysroot.sh` を流すと、armhf のライブラリを `~/work/sysroot-armhf` に集めます（root は要りません）。
3. `make CROSS=arm-linux-gnueabihf-` で `build-arm-linux-gnueabihf/fdtp` ができます。

#### 試験

`make check` は、画面を使わずに（`--headless`）テストを実行します。macOS でも実行できます。macOS では `make preview DIR=~ OUT=preview.ppm` で画面を画像に書き出せます（Homebrew の `jpeg-turbo libpng giflib webp freetype harfbuzz` が要ります）。機能ごとのテストは `tests/check_*.py --build build` です。`check_novel_format.py` は、このリポジトリに無い原稿と突き合わせるテストなので、原稿が無ければスキップします。`check_pdf.py` は、ssh でポメラの実機を使います。装丁本モードのテスト（`check_book_font.py`・`check_book_layout.py`・`check_book_view.py`）は、`--font` に Noto Serif CJK JP などのフォントのファイルを渡します。

## 版を上げる

前の版を消さず、新しい版を上に入れます。今の版は `fdtp -v` で確かめられます。

FDTP の apt リポジトリを設定してある環境（ポメラ DM250 の SD イメージなど）では、次のコマンドで更新できます。1.21 の読み上げに必要なパッケージ（`open-jtalk` など）も一緒にインストールされます。

```sh
sudo apt update && sudo apt upgrade
```

ポメラ DM250 用の apt リポジトリでは、2027 年 1 月 1 日に、署名鍵の Ed25519 から RSA 4096 への移行を開始しました。2027 年中は両方の鍵で署名し、Ed25519 の鍵による署名は 2027 年 12 月 31 日で終了する予定です。**2027 年のうちに、一度は上のコマンドで更新してください。** 新しい公開鍵は、パッケージ `pomera-archive-keyring` として自動的にインストールされます。詳しくは [pomera-kernel の README](https://github.com/yasoteien/pomera-kernel#readme) の「apt リポジトリの署名の鍵」を参照してください。

.deb で入れた時は、新しい .deb を `sudo apt install ./fdtp_<新しい版>-1_armhf.deb` で入れます。ソースから入れた時は、新しいソースを取得して `./configure`、`make -j4`、`sudo make install` を流します。

本体・補助プログラム・メニュー・マニュアルは新しくなります。`~/.fdtprc`、入力履歴、LocalSend の証明書は残ります。`/etc/fdtprc` は言語の行だけ変わります。ポメラの設定は、違う答えを選ぶと入れ替わり、質問を飛ばすと残ります。

## 電池について

FDTP は GPU で画面を描くので、キングジムの標準のエディタ（ポメラのモード）より電池を多く使います。長い時間書く時は、使い分けをお勧めします。

Debian のカーネルは、0.2 秒使わないと GPU を休ませます。このため、間を置いてからキーを押すと、画面の反応が遅れます。FDTP では次の 2 つで対処しています。

- **AWAKE_MINUTES**（既定 15。0 で使わない）: 最後のキーからこの分のあいだ、DRM/KMS の画面で GPU と画面を起こしたままにします。`~/.fdtprc` か `z` で変えられます。
- **GPU が休むまでの時間**（任意。root が要ります）: 0.2 秒を 15 分にするには、次の 1 行を `/etc/udev/rules.d/91-pomera-gpu.rules` に書き、再起動します。
  ```
  ACTION=="add", SUBSYSTEM=="platform", KERNEL=="10090000.gpu", ATTR{power/autosuspend_delay_ms}="900000"
  ```

どちらも、今の値を Alt+i で見られます。

## ほかのソフトの起動

FDTP はランチャーとしても使えます。rmp-jukebox（Retro MIDI Player）のように DRM/KMS で描くほかのソフトを起動する時は、FDTP が画面を明け渡し、そのソフトが終わると画面を取り戻します。互いに邪魔をしません。

- `.mid`・`.rcp`・`.r36`・`.g36` のファイルで Enter か `v` を押すと、rmp-jukebox が起動します。Ctrl+p か Alt+r なら、どのファイルでも rmp-jukebox で開きます。
- `~/.fdtprc` の `launch` の行で、拡張子とコマンドを結び付けられます。例: `launch .ext "command %C"`（`%C` がファイルです）。
- 1.23 から、好きなキーにソフトを割り当てられます。`~/.fdtprc` に `bind @t EXEC "x68"` のように書くと、ファイル一覧で Alt+t（`@t`）を押した時にそのソフトが起動し、終わると一覧に戻ります。`EXEC` は、画面に直接描画するソフト（ゲーム、エミュレーター、メディアプレーヤーなど）のための指定です。`df -h` のように結果を文字で出力するコマンドは、`EXEC` を付けずに `bind @d "df -h"` と書きます。

![FDTP から起動した rmp-jukebox](docs/images/rmp-jukebox.jpg)

iOS 版は [Retro MIDI Player Mobile](https://apps.apple.com/jp/app/retro-midi-player-mobile/id6802171148) として App Store にあります。

## 動作を確かめた範囲

確かめたのは、日本語版のポメラ DM250 と PC だけです。

- **ポメラ DM250US**（US 版）: 確かめていません。キーは US 配列で、矢印キーの並びも違います。Alt と右 Shift が同じ経路（gpio-keys）で来るか、内蔵メモリが同じ位置にあるかも分かっていません。
- **ポメラ DM200**: 確かめていません。SoC（Rockchip RK3128）と 1024x600 の画面は同じですが、DM200 用の Debian 13 で DRM/KMS が使えるかは分かりません。メモリも 512MB です。`./configure` が Pomera の設定を聞くのは DM250 の時だけです。
- **Raspberry Pi など**、DRM/KMS が使える Debian 13 の機械: 動くと見込んでいますが、実機では確かめていません。
- ポメラ DM250 は、自前の SD イメージ（pomera-kernel）で確かめています。ichinomoto 氏のイメージのカーネルでの確認は 1.18 までです。

FDTP は無保証です（AGPL の 15 条・16 条）。お使いの機械で動かない所があれば、ご自分の手元で直していただいてかまいません。

## 不具合の報告

不具合の報告は Issues で歓迎します。次の事を書いてください。

- 機械（日本語版 DM250・DM250US・PC・Raspberry Pi など）と Debian の版
- `fdtp -v` の出力
- 画面の言語と、DRM/KMS か X11 か
- 再現の手順、期待した事、実際に起きた事
- できれば画面の写真

**Pull request は受け付けていません。** FDTP を変えたい方は、AGPL の下でフォークして、ご自分の版を作ってください。英語の文言も同じです。言い回しを変えたい方は、ご自分の版を作っていただければと思います。

## ライセンス

FDTP は **GNU Affero General Public License v3.0 以降（AGPL-3.0-or-later）** で配布します。全文は [LICENSE](LICENSE) にあります。PDF に使う MuPDF と jbig2dec が AGPL-3.0-or-later なので、これと組み合わせて配れるライセンスにしています。

使っているライブラリとそのライセンスは [NOTICE.md](NOTICE.md) にまとめています。装丁本モードの画像（`data/book/art/`）は AGPL の対象ではなく、FDTP の一部として使う場合に限り、使用・再配布できます（NOTICE.md）。読み上げの音声（`data/voices/`）は CC BY 3.0 です（NOTICE.md）。

## 名前と見た目について

FDTP は、MS-DOS・PC-98 のファイラー FD（出射厚氏の作品）の操作と画面を手本にした、別の作者の作品です。FD とも FDclone とも関係はありません。FD の文章やメッセージは写していません。FDTP の文言は、すべて新しく書いた物です。

「ポメラ」「pomera」は株式会社キングジムの商標です。FDTP は非公式の物で、キングジムとは関係ありません。

## 謝辞

- 手本にした FD（出射厚氏）。内部コマンドとキーの対応は、FDclone の man も参考にしました。
- 東雲フォントの作者の方々。装丁本モードを除き、画面の文字はすべて東雲フォントです。
- 装丁本モードのフォント Noto Serif CJK（Adobe・Google）の作者の方々。
- MuPDF（Artifex）、expat、zlib、libjpeg-turbo、libpng、giflib、libwebp、FreeType、HarfBuzz、uim、lhasa、Info-ZIP の作者の方々。
- 読み上げに使う Open JTalk・hts_engine API および音声 Mei・タクミ（MMDAgent_Example、名古屋工業大学）の作者の方々。
- ポメラ DM250 に Debian を入れる道を開いた方々。

## 作者

yasoteien
