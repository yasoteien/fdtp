#!/usr/bin/env python3
# This file is part of FDTP (File & Directory Tool for Pomera).
# SPDX-FileCopyrightText: 2027 yasoteien
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Tests of ./configure, mk/install.mk and pomera/ (with pomera_setup.sh, the .deb's
fdtp-pomera-setup; docs/FDTP_CONFIGURE.md).

    python3 -B tests/check_configure.py

Runs on macOS and Linux without root and without touching the machine:
configure's view of the machine (uname, /proc/device-tree, id -u, the
internal memory probe, pkg-config, the compiler) is replaced through its
FDTP_CONFIGURE_* variables, config.mk goes to a temporary directory, and
make install runs with DESTDIR (which also skips the Pomera part).
The scripts the own SD image runs on its first boot (install_pomera.sh,
pomera_mount_internal.sh, pomera_mount_dict.sh) are checked for the way it
calls them (test_image_contract).
"""
import os
import re
import shutil
import subprocess
import sys
import tempfile

APP = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CONFIGURE = os.path.join(APP, "configure")
# pomera/ here, scripts/pomera/ in the public copy (tools/make_public.sh).
POMERA = next((d for d in (os.path.join(APP, "scripts", "pomera"), os.path.join(APP, "pomera")) if os.path.isdir(d)),
              os.path.join(APP, "pomera"))
SHELLS = [s for s in ("sh", "dash") if shutil.which(s)]
FAILS = []
CHECKS = 0


def check(cond, what):
    global CHECKS
    CHECKS += 1
    if not cond:
        FAILS.append(what)
        print("  NG:", what)
    return cond


def run(args, env=None, stdin="", cwd=APP):
    p = subprocess.run(args, input=stdin, capture_output=True, text=True, encoding="utf-8", errors="replace", env=env, cwd=cwd)
    return p.returncode, p.stdout + p.stderr


def base_env(**extra):
    env = {k: v for k, v in os.environ.items()
           if not k.startswith(("LC_", "FDTP_", "POMERA_")) and k not in ("LANG", "LANGUAGE", "TERM", "PKG_CONFIG", "CC",
                                                                          "MAKEFLAGS", "MFLAGS", "MAKELEVEL", "PREFIX", "DESTDIR")}
    env.update(FDTP_CONFIGURE_DICT_PROBE="exit 1", FDTP_CONFIGURE_OWNKERNEL="no", FDTP_CONFIGURE_ADJTIME="/nonexistent/fdtp-adjtime")
    env.update(extra)
    return env


def read_mk(path):
    out = {}
    with open(path, encoding="utf-8") as f:
        for line in f:
            m = re.match(r"^([A-Z_]+) = (.*)$", line.rstrip("\n"))
            if m:
                out[m.group(1)] = m.group(2)
    return out


class Machine:
    """A fake machine in a temporary directory: device tree, pkg-config, cc."""

    def __init__(self, root):
        self.root = root
        self.dt = os.path.join(root, "dt")
        os.makedirs(self.dt, exist_ok=True)
        self.bin = os.path.join(root, "bin")
        os.makedirs(self.bin, exist_ok=True)
        self.pkg_config = os.path.join(self.bin, "fake-pkg-config")
        self.cc = os.path.join(self.bin, "fake-cc")
        with open(self.pkg_config, "w") as f:
            f.write('#!/bin/sh\n[ "$1" = --exists ] || exit 1\n'
                    'for m in $FAKE_PC; do [ "$m" = "$2" ] && exit 0; done\nexit 1\n')
        with open(self.cc, "w") as f:
            f.write('#!/bin/sh\nfor a; do case $a in -l*) case " $FAKE_LIBS " in *" ${a#-l} "*) ;; *) exit 1 ;; esac ;; esac; done\nexit 0\n')
        os.chmod(self.pkg_config, 0o755)
        os.chmod(self.cc, 0o755)
        self.out = os.path.join(root, "config.mk")

    def device(self, compatible=None, model=None):
        for name, value in (("compatible", compatible), ("model", model)):
            path = os.path.join(self.dt, name)
            if value is None:
                if os.path.exists(path):
                    os.remove(path)
            else:
                with open(path, "wb") as f:
                    f.write(value)

    def configure(self, *args, uname="Linux", uid="1000", probe=None, tty=None, stdin="", lang=None, term=None,
                  pc="libdrm gbm egl glesv2 xcb libjpeg libpng libwebp zlib expat freetype2 harfbuzz",
                  libs="gif mupdf uim uim-scm", shell="sh", heif="yes", apt=None, brew=None, ownkernel="no", adjtime=None, wifi_default=None, kernel_root=None, dict_probe="exit 1", legacy_root=None):
        if os.path.exists(self.out):
            os.remove(self.out)
        env = base_env(FDTP_CONFIG_MK=self.out, FDTP_CONFIGURE_UNAME=uname, FDTP_CONFIGURE_DT=self.dt,
                       FDTP_CONFIGURE_UID=uid, FDTP_CONFIGURE_OWNKERNEL=ownkernel,
                       FDTP_KERNEL_APT_ROOT=kernel_root or os.path.join(self.root, "no-kernel-source"),
                       FDTP_CONFIGURE_ADJTIME=adjtime or os.path.join(self.root, "no-adjtime"),
                       POMERA_WIFI_PS_DEFAULT=wifi_default or "y", PKG_CONFIG=self.pkg_config, CC=self.cc, FAKE_PC=pc, FAKE_LIBS=libs,
                       FDTP_CONFIGURE_PROBE=probe if probe is not None else "echo should-not-run; exit 1",
                       FDTP_CONFIGURE_DICT_PROBE=dict_probe, FDTP_CONFIGURE_HEIF=heif,
                       FDTP_LEGACY_ROOT=legacy_root or os.path.join(self.root, "no-legacy-root"), FDTP_CONFIGURE_BREW=brew or os.path.join(self.root, "no-brew"),
                       FDTP_CONFIGURE_APT=apt or "echo apt-should-not-run; false")
        if uname == "Darwin":
            env["CC"] = "cc"
        if tty:
            env["FDTP_CONFIGURE_TTY"] = tty
        if lang:
            env["LANG"] = lang
        if term:
            env["TERM"] = term
        code, text = run([shell, CONFIGURE] + list(args), env=env, stdin=stdin)
        mk = read_mk(self.out) if os.path.exists(self.out) else None
        return code, text, mk


POMERA_DT = b"kingjim,pomera-dm250\0rockchip,rk3128\0"


def test_syntax():
    print("== shell syntax")
    files = [CONFIGURE] + sorted(os.path.join(POMERA, f) for f in os.listdir(POMERA) if f.endswith(".sh"))
    for sh in SHELLS:
        for f in files:
            code, text = run([sh, "-n", f])
            check(code == 0, "%s -n %s: %s" % (sh, os.path.relpath(f, APP), text.strip()))
    check(os.access(CONFIGURE, os.X_OK), "configure is not executable")


def test_deps_cover_makefiles():
    """Every library the Makefiles use is in configure's list."""
    print("== configure's library list against Makefile, mk/*.mk and sources.mk")
    code, text = run(["sh", CONFIGURE, "--list-deps"])
    check(code == 0, "--list-deps failed")
    listed = set()
    for line in text.splitlines():
        kind, name = line.split()[:2]
        listed.add(name.split(":")[0] if kind == "lib" else name)
    files = [os.path.join(APP, "Makefile")] + [os.path.join(APP, "mk", f) for f in sorted(os.listdir(os.path.join(APP, "mk")))]
    # The platform layer: lib/rmp-platform in the public copy, port/app/platform beside fdtp/ here.
    sources = [s for s in (os.path.join(APP, "lib", "rmp-platform", "sources.mk"),
                           os.path.join(APP, "..", "port", "app", "platform", "sources.mk")) if os.path.exists(s)]
    check(sources, "the platform layer's sources.mk not found")
    files += sources[:1]
    used = set()
    for path in files:
        with open(path, encoding="utf-8") as f:
            text = f.read()
        for m in re.finditer(r"--(?:cflags|libs|exists)((?:\s+[a-z][\w.+-]*)+)", text):
            used.update(m.group(1).split())
        for m in re.finditer(r"PLATFORM_PKGS\s*:?\+?=([^\n]*)", text):
            used.update(m.group(1).split())
        for m in re.finditer(r"(?<![\w-])-l([a-z](?:[\w-]*\w)?)(?=[\s)]|$)", text):
            used.add("-l" + m.group(1))
    # -lNAME that a pkg-config module stands for (the Mac branches name the
    # libraries directly); libm and libdl are libc's.
    alias = {"-ljpeg": "libjpeg", "-lpng": "libpng", "-lwebp": "libwebp", "-lz": "zlib", "-lexpat": "expat",
             "-lssl": "openssl", "-lcrypto": "openssl", "-lfreetype": "freetype2", "-lharfbuzz": "harfbuzz"}
    for u in sorted(used):
        if u in ("-lm", "-ldl") or u.startswith("$"):
            continue
        name = alias.get(u, u[2:] if u.startswith("-l") else u)
        check(name in listed, "%s (from the Makefiles) is not in configure's list" % u)


def test_darwin(m):
    print("== macOS")
    code, text, mk = m.configure("--yes", "--no-pomera", "--prefix=/opt/fdtp/", uname="Darwin")
    check(code == 0, "Darwin --yes failed: " + text)
    check(mk == {"FDTP_CONFIGURED": "yes", "PREFIX": "/opt/fdtp", "FDTP_LANGUAGE": "auto",
                 "POMERA_INTERNAL": "keep", "POMERA_DICT": "keep", "POMERA_WIFI_PS": "keep",
                 "POMERA_RTC": "keep", "POMERA_KERNEL_APT": "keep", "HAVE_XCB": "no", "HAVE_UIM": "no"}, "Darwin config.mk: %s" % mk)
    check("Wi-Fi" not in text and "pkg-config" not in text, "Darwin asked about the Pomera or pkg-config")
    check("make install is for Linux" in text, "Darwin: no note that make install is for Linux")
    # The Pomera questions never come on the Mac, even with a DM250 tree.
    m.device(POMERA_DT)
    code, text, mk = m.configure("--yes", uname="Darwin")
    check(code == 0 and mk and mk["POMERA_WIFI_PS"] == "keep" and "Wi-Fi" not in text, "Darwin with a DM250 tree")
    code, text, mk = m.configure("--yes", uname="Darwin", ownkernel="yes")
    check(code == 0 and mk and mk["POMERA_WIFI_PS"] == "keep" and "Wi-Fi" not in text, "Darwin with a DM250 tree, pomera-kernel")
    m.device()
    env = base_env(FDTP_CONFIG_MK=m.out, FDTP_CONFIGURE_UNAME="Darwin", CC="no-such-cc-fdtp")
    os.path.exists(m.out) and os.remove(m.out)
    code, text = run(["sh", CONFIGURE, "--yes"], env=env)
    check(code == 1 and "no-such-cc-fdtp" in text and not os.path.exists(m.out), "Darwin without a compiler: %s" % text)


def test_linux_deps(m):
    print("== Linux: dependencies")
    m.device(b"raspberrypi,4-model-b\0brcm,bcm2711\0", b"Raspberry Pi 4 Model B Rev 1.4\0")
    code, text, mk = m.configure("--yes", "--prefix=/usr")
    check(code == 0, "all found: " + text)
    check(mk and mk["HAVE_XCB"] == "yes" and mk["HAVE_UIM"] == "yes" and "NOVEL_IME" not in mk and mk["PREFIX"] == "/usr",
          "all found: config.mk %s" % mk)
    check("Wi-Fi" not in text, "not a DM250 but the Pomera questions came")
    code, text, mk = m.configure("--yes", pc="gbm egl glesv2 xcb libjpeg libpng libwebp zlib expat freetype2 harfbuzz", libs="gif uim uim-scm")
    check(code == 1 and mk is None, "missing libdrm and libmupdf did not stop: %s" % text)
    check("sudo apt install libdrm-dev libmupdf-dev" in text, "missing: apt line wrong: " + text)
    code, text, mk = m.configure("--yes", libs="gif mupdf", pc="libdrm gbm egl glesv2 libjpeg libpng libwebp zlib expat freetype2 harfbuzz")
    check(code == 0 and mk and mk["HAVE_UIM"] == "no" and mk.get("NOVEL_IME") == "ime_none" and mk["HAVE_XCB"] == "no",
          "optional uim and xcb missing: %s %s" % (mk, text))
    check("libuim-dev" in text and "libxcb1-dev" in text, "optional ones missing: no warning")
    code, text, mk = m.configure("--yes", libs="gif mupdf uim")
    check(mk and mk["HAVE_UIM"] == "no" and mk.get("NOVEL_IME") == "ime_none", "uim without uim-scm counted as found")
    code, text, mk = m.configure("--yes", pc="libdrm gbm egl glesv2 libjpeg libpng libwebp zlib expat freetype2 harfbuzz")
    check(code == 0, "without xcb: " + text)
    env = base_env(FDTP_CONFIG_MK=m.out, FDTP_CONFIGURE_UNAME="Linux", FDTP_CONFIGURE_DT=m.dt, CC=m.cc,
                   PKG_CONFIG="no-such-pkg-config-fdtp")
    os.path.exists(m.out) and os.remove(m.out)
    code, text = run(["sh", CONFIGURE, "--yes"], env=env)
    check(code == 1 and "sudo apt install pkg-config" in text and not os.path.exists(m.out), "without pkg-config: " + text)


def test_options(m):
    print("== options")
    for args in (["--lang=fr"], ["--prefix=usr/local"], ["--prefix=/opt/my fdtp"], ["--prefix=/opt/$x"], ["--bogus"], ["--lang"]):
        code, text, mk = m.configure(*args)
        check(code == 2 and mk is None, "%s accepted: %s" % (args, text))
    code, text, mk = m.configure("--yes", "--lang", "en", "--prefix", "/opt/f")
    check(mk and mk["FDTP_LANGUAGE"] == "en" and mk["PREFIX"] == "/opt/f" and "Choose a number" not in text,
          "--lang en --prefix /opt/f: %s" % mk)
    code, text = run(["sh", CONFIGURE, "--help"])
    check(code == 0 and "--prefix" in text, "--help")


LEGACY_EN = "were frozen in FDTP 1.18"
LEGACY_JA = "FDTP 1.18 で凍結しました"


def test_pomera(m):
    print("== Pomera DM250")
    m.device(POMERA_DT, b"King Jim Pomera DM250\0")
    # Not pomera-kernel (ichinomoto's image): nothing asked, the notice instead.
    code, text, mk = m.configure("--yes")
    check(code == 0 and mk and mk["POMERA_INTERNAL"] == "keep" and mk["POMERA_WIFI_PS"] == "keep"
          and mk["POMERA_DICT"] == "keep" and mk["POMERA_KERNEL_APT"] == "keep" and mk["POMERA_RTC"] == "keep", "DM250 other kernel --yes: %s" % mk)
    for gone in ("POMERA_STABILITY", "POMERA_PDCHARGE", "POMERA_CVE", "POMERA_CLEAN_OLD"):
        check(gone not in mk, "config.mk still has " + gone)
    check(LEGACY_EN in text and "ichinomoto" in text and "pomera-dm250-image" in text and "tree/ichinomoto-kernel" in text,
          "other kernel: no frozen notice: " + text)
    check("Answer: [" not in text and "[1/2/3]" not in text and "should-not-run" not in text,
          "other kernel: something was asked: " + text)
    check("ichinomoto's image were frozen in FDTP 1.18" in text, "other kernel: summary line missing: " + text)
    code, text, mk = m.configure("--yes", uid="0", probe="echo vfat", adjtime=adjtime_local(m), lang="ja_JP.UTF-8")
    check(code == 0 and mk["POMERA_INTERNAL"] == "keep" and mk["POMERA_RTC"] == "keep" and LEGACY_JA in text and "ichinomoto 氏" in text,
          "other kernel, root, LOCAL: asked anyway: %s %s" % (mk, text))
    # The 1.18 leftovers are listed by their files, with the 1.18 command.
    lr = os.path.join(m.root, "legacy-root")
    for f in ("etc/systemd/system/pdcharge.service", "etc/nftables.d/fdtp-cve-2026-98432.nft",
              "etc/udev/rules.d/92-pomera-dma.rules", "etc/systemd/system.conf.d/90-pomera-watchdog.conf",
              "var/lib/fdtp/rsce-backup-20261101000000.bin", "var/lib/fdtp/rsce-backup-20261102000000.bin"):
        os.makedirs(os.path.dirname(os.path.join(lr, f)), exist_ok=True)
        open(os.path.join(lr, f), "w").close()
    code, text, mk = m.configure("--yes", legacy_root=lr)
    code2, text2, mk2 = m.configure("--yes", ownkernel="yes", legacy_root=lr)
    for want in ("pomera_pdcharge.sh remove", "pomera_cve_2026_98432.sh remove", "92-pomera-dma.rules",
                 "90-pomera-watchdog.conf", "pomera_stability.sh remove-old",
                 "(sudo sh pomera_dma_pio.sh restore /var/lib/fdtp/rsce-backup-20261102000000.bin)",
                 "git clone -b ichinomoto-kernel https://github.com/yasoteien/fdtp"):
        check(want in text, "other kernel leftovers lack %s: %s" % (want, text))
    check(code == 0 and code2 == 0 and "pomera_pdcharge.sh remove" in text2 and "pomera_dma_pio.sh restore" not in text2,
          "pomera-kernel leftovers (PIO backup only off pomera-kernel): " + text2)
    code, text, mk = m.configure("--yes", ownkernel="yes")
    check("Workarounds from FDTP 1.18" not in text and LEGACY_EN not in text, "pomera-kernel without leftovers: notice shown: " + text)
    # pomera-kernel: the questions of the own image.
    code, text, mk = m.configure("--yes", ownkernel="yes")
    check(code == 0 and mk and mk["POMERA_WIFI_PS"] == "on" and mk["POMERA_INTERNAL"] == "keep" and mk["POMERA_KERNEL_APT"] == "source",
          "DM250 pomera-kernel --yes: %s" % mk)
    check("Finding the internal memory needs root" in text and "should-not-run" not in text, "not root: probe not skipped")
    check("Enable Wi-Fi power saving?" in text and "PIO" not in text and "24 MiB" not in text and "nftables" not in text
          and "PD hub charging?" not in text, "pomera-kernel: an old question: " + text)
    # Only the model, upper case.
    m.device(None, b"KING JIM POMERA DM250\0")
    code, text, mk = m.configure("--yes", ownkernel="yes")
    check(mk and mk["POMERA_WIFI_PS"] == "on", "DM250 from the model only")
    m.device(POMERA_DT)
    code, text, mk = m.configure("--yes", "--no-pomera", ownkernel="yes")
    check(mk and mk["POMERA_WIFI_PS"] == "keep" and "Wi-Fi" not in text, "--no-pomera asked")
    # Root: the probe finds the FAT.
    code, text, mk = m.configure("--yes", uid="0", probe="echo vfat", ownkernel="yes")
    check(mk and mk["POMERA_INTERNAL"] == "ro", "root, vfat found: %s" % mk)
    i_notes, i_ask = text.find("To stop either setting:"), text.find("How should Linux use the Pomera internal documents (1 read only, default on Enter / 2 edit and save too / 3 remove automatic access at boot)? [1/2/3]")
    check(0 <= i_notes < i_ask and "unpersist" in text and "/etc/fstab" in text, "internal: undo instructions not before choice")
    code, text, mk = m.configure("--yes", uid="0", probe="echo ext4", ownkernel="yes")
    check(mk and mk["POMERA_INTERNAL"] == "keep" and "Mount the internal memory" not in text and "skipped" in text,
          "root, no FAT: %s" % text)
    code, text, mk = m.configure("--yes", uid="0", probe="exit 1", ownkernel="yes")
    check(mk and mk["POMERA_INTERNAL"] == "keep" and "skipped" in text, "root, probe failed")
    # Interactive, in Japanese: language 1 (after a wrong answer), Wi-Fi power saving no, internal default.
    code, text, mk = m.configure(uid="0", probe="echo exfat", tty="yes", stdin="9\n1\nn\n\n", lang="ja_JP.UTF-8", ownkernel="yes")
    check(code == 0 and mk and mk["FDTP_LANGUAGE"] == "ja" and mk["POMERA_WIFI_PS"] == "off" and mk["POMERA_INTERNAL"] == "ro",
          "interactive ja: %s %s" % (mk, text))
    check("Wi-Fi の省電力をオンにしますか？" in text and "1・2・3 のどれかで" in text, "ja messages")
    check(0 <= text.find("設定をやめるには:") < text.find("ポメラの内蔵文書を Linux でどう使いますか（1 読むだけ〈Enter 時の既定〉／2 編集・保存も行う／3 起動時に自動で使う設定を解除する）[1/2/3]"), "ja internal: undo instructions after choice")
    # Choose rw, decline its warning, and choose no; confirm rw; reject invalid input.
    for answers, expected in (("2\nn\n3\n", "no"), ("2\ny\n", "rw"), ("x\n1\n", "ro")):
        code, text, mk = m.configure("--lang=en", uid="0", probe="echo vfat", tty="yes", stdin="n\n" + answers, ownkernel="yes")
        check(code == 0 and mk and mk.get("POMERA_INTERNAL") == expected,
              "interactive internal %r: %s %s" % (answers, mk, text))
        if answers.startswith("2"):
            check("fsck.fat -n" in text and "Allow Linux to edit and save internal documents?\nIf yes: allow read-write access\nIf no: return to the access choices\nAnswer: [y/N]" in text,
                  "read-write warning missing: " + text)
            if expected == "no":
                check(text.count("How should Linux use the Pomera internal documents (1 read only, default on Enter / 2 edit and save too / 3 remove automatic access at boot)? [1/2/3]") >= 2, "declined read-write did not return to choice: " + text)
        if answers.startswith("x"):
            check("Please answer 1, 2 or 3." in text and text.count("How should Linux use the Pomera internal documents (1 read only, default on Enter / 2 edit and save too / 3 remove automatic access at boot)? [1/2/3]") >= 2, "invalid internal choice: " + text)
    # y/n: a wrong answer is asked again; EOF takes the default.
    code, text, mk = m.configure(tty="yes", stdin="2\nmaybe\nn\n", ownkernel="yes")
    check(mk and mk["FDTP_LANGUAGE"] == "en" and mk["POMERA_WIFI_PS"] == "off" and "Please answer y or n." in text,
          "interactive en: %s" % mk)
    code, text, mk = m.configure(tty="yes", stdin="", ownkernel="yes")
    check(mk and mk["FDTP_LANGUAGE"] == "auto" and mk["POMERA_WIFI_PS"] == "on", "interactive EOF: %s" % mk)
    # Not a terminal: the defaults, said so.
    code, text, mk = m.configure(tty="no", lang="ja_JP.UTF-8", ownkernel="yes")
    check(mk and mk["POMERA_WIFI_PS"] == "on" and "端末ではない" in text, "not a terminal")
    # The Linux console cannot show Japanese.
    code, text, mk = m.configure("--yes", lang="ja_JP.UTF-8", term="linux", ownkernel="yes")
    check("Enable Wi-Fi power saving?\nIf yes: also remove earlier power-saving-off settings\nIf no: turn power saving off\nAnswer:" in text and "cannot show Japanese" in text, "TERM=linux not in English")
    for sh in SHELLS:
        code, text, mk = m.configure("--yes", uid="0", probe="echo vfat", lang="ja_JP.UTF-8", shell=sh, ownkernel="yes")
        check(code == 0 and mk and mk["POMERA_INTERNAL"] == "ro", "%s: %s" % (sh, text))
        code, text, mk = m.configure("--yes", lang="ja_JP.UTF-8", shell=sh)
        check(code == 0 and LEGACY_JA in text, "%s other kernel: %s" % (sh, text))
    m.device()


def adjtime_local(m):
    path = os.path.join(m.root, "adjtime-local")
    with open(path, "w") as f:
        f.write("0.0 0 0.0\n0\nLOCAL\n")
    return path


def test_heif(m):
    """libheif (HEIC) is read by FDTP with dlopen: configure only tells or,
    as root, offers to install it with apt (FDTP_CONFIGURE_APT replaces it)."""
    print("== HEIC (libheif)")
    m.device(b"raspberrypi,4-model-b\0")
    log = os.path.join(m.root, "apt.log")
    fake_apt = os.path.join(m.bin, "fake-apt")
    with open(fake_apt, "w") as f:
        f.write('#!/bin/sh\necho "$*" >> "%s"\n[ -z "$FAKE_APT_FAIL" ]\n' % log)
    os.chmod(fake_apt, 0o755)
    code, text, mk = m.configure("--yes")
    check(code == 0 and "libheif is installed" in text and "HEIC (libheif): yes" in text, "heif found: " + text)
    # Not root: the apt line only, no question.
    code, text, mk = m.configure("--yes", heif="no")
    check(code == 0 and "To install it: sudo apt install libheif1 libheif-plugin-libde265" in text
          and "Install it?" not in text and "apt-should-not-run" not in text and "HEIC (libheif): no" in text,
          "heif missing, not root: " + text)
    # Root: what it does first, then [Y/n]; yes installs, no tells the line.
    if os.path.exists(log):
        os.remove(log)
    code, text, mk = m.configure("--yes", heif="no", uid="0", apt=fake_apt)
    i_notes, i_ask = text.find("To remove it: sudo apt remove"), text.find("Install libheif to open HEIC photos?\nIf yes: install through apt\nIf no: skip installation; HEIC cannot be opened\nAnswer: [Y/n]")
    check(code == 0 and 0 <= i_notes < i_ask and "HEIC (libheif): yes" in text, "heif root --yes: " + text)
    check(os.path.exists(log) and open(log).read() == "install -y libheif1 libheif-plugin-libde265\n", "heif: apt not run as expected")
    os.remove(log)
    code, text, mk = m.configure("--lang=en", heif="no", uid="0", apt=fake_apt, tty="yes", stdin="n\n", lang="ja_JP.UTF-8")
    check(code == 0 and "HEIC の写真を開く部品 libheif を入れますか？\nはいの場合：apt で導入\nいいえの場合：導入せず HEIC は開けない\n入力: [Y/n]" in text and "あとで入れるには: sudo apt install" in text
          and not os.path.exists(log), "heif root, answered no (ja): " + text)
    env_fail = dict(FAKE_APT_FAIL="1")
    os.environ.update(env_fail)
    try:
        code, text, mk = m.configure("--yes", heif="no", uid="0", apt=fake_apt)
    finally:
        os.environ.pop("FAKE_APT_FAIL")
    check(code == 0 and "It was not installed" in text and "HEIC (libheif): no" in text, "heif: apt failed: " + text)
    # The Mac: Homebrew's libheif or the brew line.
    code, text, mk = m.configure("--yes", uname="Darwin")
    check(code == 0 and "brew install libheif" in text, "Darwin without libheif: " + text)
    os.makedirs(os.path.join(m.root, "brew", "opt", "libheif"), exist_ok=True)
    code, text, mk = m.configure("--yes", uname="Darwin", brew=os.path.join(m.root, "brew"))
    check(code == 0 and "Homebrew's libheif is there" in text, "Darwin with libheif: " + text)
    m.device()


def make(args, env):
    return run(["make", "-s", "-C", APP] + args, env=env)


def test_install(m):
    print("== make install / uninstall (DESTDIR)")
    m.device()
    code, text, mk = m.configure("--yes", "--lang=ja", "--prefix=/opt/fdtp", "--no-pomera")
    check(code == 0, "configure for install: " + text)
    root = os.path.join(m.root, "dest")
    fake = os.path.join(m.root, "fake-fdtp")
    with open(fake, "w") as f:
        f.write("#!/bin/sh\necho fake\n")
    env = base_env()
    common = ["FDTP_CONFIG_MK=" + m.out, "INSTALL_EXE=" + fake, "DESTDIR=" + root]
    code, text = run(["make", "-n", "-C", APP, "install"] + common, env=env)
    for want in ("/opt/fdtp/bin/fdtp", "/opt/fdtp/share/applications/fdtp.desktop", "Exec=/opt/fdtp/bin/fdtp",
                 "/opt/fdtp/share/icons/hicolor/${s}x${s}/apps/fdtp.png", "/opt/fdtp/share/doc/fdtp/", "LANGUAGE=ja",
                 "/etc/fdtprc", "LICENSE", "README.md"):
        check(want in text, "make -n install lacks %s" % want)
    code, text = make(["install"] + common, env)
    check(code == 0, "make install: " + text)
    p = lambda *a: os.path.join(root, *a)
    check(os.access(p("opt/fdtp/bin/fdtp"), os.X_OK), "bin/fdtp")
    with open(p("opt/fdtp/share/applications/fdtp.desktop")) as f:
        desktop = f.read()
    check("Exec=/opt/fdtp/bin/fdtp\n" in desktop and "@HOME@" not in desktop, "desktop Exec")
    for s in (16, 32, 48, 64, 128):
        check(os.path.isfile(p("opt/fdtp/share/icons/hicolor/%dx%d/apps/fdtp.png" % (s, s))), "icon %d" % s)
    check(os.path.isfile(p("opt/fdtp/share/doc/fdtp/LICENSE")) and os.path.isfile(p("opt/fdtp/share/doc/fdtp/README.md")), "docs")
    rc = p("etc/fdtprc")
    with open(rc) as f:
        first = f.read()
    check(first.splitlines()[1:] == ["LANGUAGE=ja"] and first.startswith("# "), "new fdtprc: %r" % first)
    # An existing fdtprc keeps its other lines; only LANGUAGE changes.
    with open(rc, "w") as f:
        f.write("# mine\nSORTTYPE=2\n  LANGUAGE = en\nAWAKE=5")
    code, text = make(["install"] + common + ["FDTP_LANGUAGE=auto"], env)
    with open(rc) as f:
        check(f.read() == "# mine\nSORTTYPE=2\nLANGUAGE=auto\nAWAKE=5", "fdtprc with LANGUAGE: only that line")
    with open(rc, "w") as f:
        f.write("SORTTYPE=2")
    make(["install"] + common, env)
    with open(rc) as f:
        check(f.read() == "SORTTYPE=2\nLANGUAGE=ja\n", "fdtprc without LANGUAGE: appended")
    code, text = make(["install"] + common + ["FDTP_LANGUAGE=fr"], env)
    check(code != 0, "FDTP_LANGUAGE=fr installed")
    # Uninstall: the files go, an fdtprc with settings of its own stays.
    code, text = make(["uninstall"] + common, env)
    check(code == 0 and not os.path.exists(p("opt/fdtp/bin/fdtp")) and not os.path.exists(p("opt/fdtp/share/doc/fdtp"))
          and not os.path.exists(p("opt/fdtp/share/applications/fdtp.desktop"))
          and not os.path.exists(p("opt/fdtp/share/icons/hicolor/16x16/apps/fdtp.png")), "uninstall: " + text)
    check(os.path.exists(rc) and "kept" in text, "uninstall removed a user's fdtprc")
    os.remove(rc)
    make(["install"] + common, env)
    code, text = make(["uninstall"] + common, env)
    check(not os.path.exists(rc), "uninstall kept the fdtprc it made")
    # Without ./configure: no fdtprc.
    code, text = make(["install", "FDTP_CONFIG_MK=" + os.path.join(m.root, "none.mk"), "INSTALL_EXE=" + fake, "DESTDIR=" + root], env)
    check(code == 0 and not os.path.exists(rc), "install without config.mk wrote fdtprc")
    # Pomera answers: uninstall tells how to undo them.
    with open(m.out, "a") as f:
        f.write("POMERA_INTERNAL = ro\nPOMERA_WIFI_PS = off\nPOMERA_DICT = yes\n")
    code, text = make(["uninstall"] + common, env)
    check("pomera_wifi_ps.sh on" in text and "pomera_mount_internal.sh unpersist" in text and "pomera_mount_dict.sh unpersist" in text,
          "uninstall: how to undo the Pomera settings: " + text)
    for gone in ("pomera_stability.sh", "pomera_dma_pio.sh", "pomera_pdcharge.sh", "pomera_cve_2026_98432.sh"):
        check(gone not in text, "uninstall names a removed script: " + gone)
    code, text = run(["make", "-n", "-C", APP, "install"] + common, env=env)
    check("install_pomera.sh" in text, "make -n install: no Pomera part")
    # A config.mk from 1.18 with the old answers only: nothing to do, nothing passed.
    old = os.path.join(m.root, "old118.mk")
    with open(old, "w") as f:
        f.write("POMERA_STABILITY = yes\nPOMERA_PDCHARGE = yes\nPOMERA_CVE = yes\nPOMERA_CLEAN_OLD = yes\n")
    code, text = run(["make", "-n", "-C", APP, "install", "FDTP_CONFIG_MK=" + old, "INSTALL_EXE=" + fake, "UNAME=Linux"], env=env)
    check(code == 0 and not re.search(r"POMERA_(STABILITY|PDCHARGE|CVE|CLEAN_OLD)", text),
          "1.18 config.mk with old answers: " + text)
    # A legacy config containing only the old setting is translated for the installer.
    legacy = os.path.join(m.root, "legacy.mk")
    with open(legacy, "w") as f:
        f.write("POMERA_INTERNAL_RO = yes\n")
    code, text = run(["make", "-n", "-C", APP, "install", "FDTP_CONFIG_MK=" + legacy,
                      "INSTALL_EXE=" + fake, "UNAME=Linux"], env=env)
    check(code == 0 and re.search(r'POMERA_INTERNAL=["\']?ro["\']?', text) and "install_pomera.sh" in text,
          "legacy config did not pass ro to installer: " + text)
    # New answers are forwarded even when they are the only requested action.
    for key, value in (("POMERA_WIFI_PS", "off"), ("POMERA_WIFI_PS", "on"),
                       ("POMERA_RTC", "yes"),
                       ("POMERA_KERNEL_APT", "yes"), ("POMERA_KERNEL_APT", "source"),
                       ("POMERA_DICT", "yes"), ("POMERA_DICT", "no")):
        with open(legacy, "w") as f:
            f.write(key + " = " + value + "\n")
        code, text = run(["make", "-n", "-C", APP, "install", "FDTP_CONFIG_MK=" + legacy,
                          "INSTALL_EXE=" + fake, "UNAME=Linux"], env=env)
        check(code == 0 and key + '="' + value + '"' in text,
              "make did not forward %s: %s" % (key, text))
    if sys.platform == "darwin":
        code, text = make(["install", "FDTP_CONFIG_MK=" + m.out, "DESTDIR=" + root], env)
        check(code != 0 and "for Linux" in text, "make install on macOS not refused")
    shutil.rmtree(root, ignore_errors=True)


def test_make_reads_config(m):
    print("== Makefile with config.mk")
    # A makefile that includes ours and shows the variables (make 3.81, as
    # on macOS, has no --eval).
    show = os.path.join(m.root, "show-vars.mk")
    with open(show, "w") as f:
        f.write("include %s\nfdtp-show:\n\t@echo NOVEL_IME=$(NOVEL_IME) MODULES=$(MODULES) PREFIX=$(PREFIX)\n"
                % os.path.join(APP, "Makefile"))
    mk = os.path.join(m.root, "show.mk")
    with open(mk, "w") as f:
        f.write("PREFIX = /opt/q\nNOVEL_IME = ime_none\nFDTP_CONFIGURED = yes\n")
    env = base_env()
    vars_ = lambda *a: run(["make", "-s", "-f", show, "fdtp-show", "UNAME=Linux"] + list(a), env=env)[1]
    text = vars_("FDTP_CONFIG_MK=" + mk)
    check("NOVEL_IME=ime_none" in text and " ime_none" in text and "ime_uim" not in text and "PREFIX=/opt/q" in text,
          "config.mk not read: " + text)
    text = vars_("FDTP_CONFIG_MK=" + mk, "CROSS=arm-linux-gnueabihf-")
    check("NOVEL_IME=ime_uim" in text and "PREFIX=/usr/local" in text, "cross build read config.mk: " + text)
    text = vars_("FDTP_CONFIG_MK=" + os.path.join(m.root, "none.mk"))
    check("NOVEL_IME=ime_uim" in text and " ime_uim" in text, "without config.mk the build changed: " + text)
    code, text = make(["-n", "FDTP_CONFIG_MK=" + mk], env)
    check(code == 0, "make -n (all) with config.mk: " + text[-300:])


def test_install_pomera(m):
    print("== pomera/install_pomera.sh (without root)")
    script = os.path.join(POMERA, "install_pomera.sh")
    m.device(b"raspberrypi,4-model-b\0")
    env = base_env(FDTP_CONFIGURE_DT=m.dt, POMERA_WIFI_PS="off", POMERA_INTERNAL="ro", FDTP_MSG_LANG="en")
    code, text = run(["sh", script], env=env)
    check(code == 0 and "Not a Pomera DM250" in text, "not a DM250: " + text)
    code, text = run(["sh", script], env=base_env(FDTP_CONFIGURE_DT=m.dt))
    check(code == 0 and text == "", "both no: did something: " + text)
    # Only the answers of 1.18's workarounds: nothing to do, even on a DM250.
    m.device(POMERA_DT)
    code, text = run(["sh", script], env=base_env(FDTP_CONFIGURE_DT=m.dt, POMERA_STABILITY="yes", POMERA_PDCHARGE="yes",
                                                  POMERA_CVE="yes", POMERA_CLEAN_OLD="yes"))
    check(code == 0 and text == "", "1.18 answers only: did something: " + text)
    if os.geteuid() != 0:   # never run the real thing
        code, text = run(["sh", script], env=env)
        check(code == 1 and "need root" in text, "DM250 without root: " + text)
    # Copy the installer beside a harmless mount script and fake root identity.
    fake_dir = os.path.join(m.root, "fake-pomera")
    os.makedirs(fake_dir, exist_ok=True)
    shutil.copy(script, os.path.join(fake_dir, "install_pomera.sh"))
    log = os.path.join(m.root, "persist-args")
    with open(os.path.join(fake_dir, "pomera_mount_internal.sh"), "w") as f:
        f.write('#!/bin/sh\nprintf "%s\\n" "$@" > "$FAKE_PERSIST_LOG"\n')
    with open(os.path.join(m.bin, "id"), "w") as f:
        f.write('#!/bin/sh\necho 0\n')
    os.chmod(os.path.join(m.bin, "id"), 0o755)
    m.device(POMERA_DT)
    env = base_env(FDTP_CONFIGURE_DT=m.dt, POMERA_INTERNAL="rw", FDTP_MSG_LANG="en",
                   FAKE_PERSIST_LOG=log, PATH=m.bin + os.pathsep + os.environ.get("PATH", ""))
    code, text = run(["sh", os.path.join(fake_dir, "install_pomera.sh")], env=env)
    args = open(log).read().splitlines() if os.path.exists(log) else []
    check(code == 0 and args == ["persist", "rw"], "installer rw persist: %s %s" % (args, text))
    # The answer changed since an earlier install (revision 1 §9): 3 removes a
    # mount set up before, and only then; a skipped question (keep) leaves it.
    with open(os.path.join(fake_dir, "pomera_mount_internal.sh"), "w") as f:
        f.write('#!/bin/sh\necho "$*" >> "$FAKE_PERSIST_LOG"\n'
                '[ "$1" != persisted ] || [ "$FAKE_PERSISTED" = yes ]\n')
    for internal, persisted, want in (("no", "yes", ["persisted", "unpersist"]), ("no", "no", ["persisted"]),
                                      ("keep", "yes", [])):
        if os.path.exists(log):
            os.remove(log)
        env.update(POMERA_INTERNAL=internal, FAKE_PERSISTED=persisted)
        code, text = run(["sh", os.path.join(fake_dir, "install_pomera.sh")], env=env)
        args = open(log).read().splitlines() if os.path.exists(log) else []
        check(code == 0 and args == want, "installer %s (persisted %s): %s %s" % (internal, persisted, args, text))
    # Wi-Fi power saving goes to pomera_wifi_ps.sh.
    ps_log = os.path.join(m.root, "wifi-ps-args")
    with open(os.path.join(fake_dir, "pomera_wifi_ps.sh"), "w") as f:
        f.write('#!/bin/sh\necho "$*" >> "$FAKE_PS_LOG"\n')
    env.update(POMERA_INTERNAL="keep", FAKE_PS_LOG=ps_log)
    for answer, want in (("off", ["off"]), ("on", ["on"]), ("keep", [])):
        if os.path.exists(ps_log):
            os.remove(ps_log)
        env["POMERA_WIFI_PS"] = answer
        code, text = run(["sh", os.path.join(fake_dir, "install_pomera.sh")], env=env)
        got = open(ps_log).read().splitlines() if os.path.exists(ps_log) else []
        check(code == 0 and got == want, "installer Wi-Fi power saving %s: %s %s" % (answer, got, text))
    m.device()


def test_wifi_ps(m):
    print("== pomera/pomera_wifi_ps.sh (sandbox root, fake iw/systemctl)")
    root = os.path.join(m.root, "wifi-ps")
    os.makedirs(root, exist_ok=True)
    log = os.path.join(root, "calls")
    for name, body in (("iw", 'echo "iw $*" >> "$PS_LOG"'), ("systemctl", 'echo "ctl $*" >> "$PS_LOG"')):
        with open(os.path.join(root, name), "w") as f:
            f.write("#!/bin/sh\n" + body + "\n")
        os.chmod(os.path.join(root, name), 0o755)
    script = os.path.join(POMERA, "pomera_wifi_ps.sh")
    # The file of 1.18's pomera_stability.sh install-ps, so a setting made then is seen.
    conf = os.path.join(root, "etc/NetworkManager/conf.d/90-pomera-wifi-powersave.conf")
    env = base_env(FDTP_WIFI_PS_ROOT=root, FDTP_WIFI_PS_IW=os.path.join(root, "iw"),
                   FDTP_WIFI_PS_SYSTEMCTL=os.path.join(root, "systemctl"), FDTP_CONFIGURE_UID="0", PS_LOG=log)
    for shell in SHELLS:
        open(log, "w").close()
        code, text = run([shell, script, "status"], env=env)
        check(code == 1 and text == "", "status without the file: %d %r" % (code, text))
        code, text = run([shell, script, "off"], env=env)
        check(code == 0 and "wifi.powersave = 2" in open(conf).read(), "off: " + text)
        code, text = run([shell, script, "status"], env=env)
        check(code == 0 and text.strip() == conf, "status with the file: " + text)
        code, text = run([shell, script, "on"], env=env)
        check(code == 0 and not os.path.exists(conf), "on: " + text)
        check(open(log).read().splitlines() == ["iw dev wlan0 set power_save off", "ctl reload NetworkManager",
                                               "iw dev wlan0 set power_save on", "ctl reload NetworkManager"],
              "wifi ps commands: " + open(log).read())
        code, text = run([shell, script, "off"], env=dict(env, FDTP_CONFIGURE_UID="1000"))
        check(code == 1 and "sudo" in text and not os.path.exists(conf), "off without root: " + text)
        code, text = run([shell, script, "bogus"], env=env)
        check(code == 2, "unknown mode: " + text)


def test_image_contract(m):
    """What the own SD image calls from /usr/share/fdtp/pomera on its first
    boot (tools/image/firstboot/pomera-apply-internal of the Pomera tree,
    not in this repository): the names, the subcommands, and install_pomera.sh
    with the image's environment. Changing these breaks the image."""
    print("== the own SD image's first boot (install_pomera.sh as the image calls it)")
    for name in ("install_pomera.sh", "pomera_mount_internal.sh", "pomera_mount_dict.sh", "pomera_atok_mozc.py",
                 "pomera-kernel.asc", "pomera_setup.sh", "pomera_kernel_apt.sh", "pomera_questions.sh"):
        check(os.path.isfile(os.path.join(POMERA, name)), "image needs pomera/" + name)
    internal = open(os.path.join(POMERA, "pomera_mount_internal.sh"), encoding="utf-8").read()
    dictsh = open(os.path.join(POMERA, "pomera_mount_dict.sh"), encoding="utf-8").read()
    for word in ("fstype)", "persisted)", "persist)"):
        check(word in internal, "pomera_mount_internal.sh lacks " + word)
    for word in ("probe)", "persisted)", "persist)"):
        check(word in dictsh, "pomera_mount_dict.sh lacks " + word)
    deb = open(os.path.join(APP, "tools", "make_deb.sh"), encoding="utf-8").read()
    check('"/usr/share/fdtp/pomera/$b"' in deb and "/usr/sbin/fdtp-pomera-setup" in deb, "make_deb.sh: the image's paths")
    fake = os.path.join(m.root, "image-contract")
    os.makedirs(fake)
    shutil.copy(os.path.join(POMERA, "install_pomera.sh"), fake)
    log = os.path.join(fake, "calls")
    bodies = {
        "pomera_mount_internal.sh": 'echo "internal $*" >> "$IMG_LOG"\n',
        "pomera_mount_dict.sh": 'echo "dict $*" >> "$IMG_LOG"\n',
        "pomera_atok_mozc.py": '',
        "pomera_wifi_ps.sh": 'echo "UNEXPECTED ps $*" >> "$IMG_LOG"\n',
        "pomera_kernel_apt.sh": 'echo "UNEXPECTED kapt $*" >> "$IMG_LOG"\n',
    }
    for name, body in bodies.items():
        with open(os.path.join(fake, name), "w") as f:
            f.write("#!/bin/sh\n" + body)
    bindir = os.path.join(fake, "bin")
    os.makedirs(bindir)
    for name, body in (("id", "echo 0"),
                       ("getent", 'echo "$2:x:1000:1000::/srv/$2:/bin/bash"'),
                       ("runuser", '[ "$1" = -u ] || exit 9; echo "runuser $2" >> "$IMG_LOG"; shift 3; exec "$@"'),
                       ("python3", 'echo "atok $(basename "$1") $2 HOME=$HOME" >> "$IMG_LOG"'),
                       ("timedatectl", 'echo "UNEXPECTED timedatectl $*" >> "$IMG_LOG"')):
        with open(os.path.join(bindir, name), "w") as f:
            f.write("#!/bin/sh\n" + body + "\n")
        os.chmod(os.path.join(bindir, name), 0o755)
    m.device(POMERA_DT, b"King Jim Pomera DM250\0")
    # tools/image/firstboot/pomera-apply-internal, word for word (but the device tree).
    env = base_env(SUDO_USER="user1", POMERA_INTERNAL="ro", POMERA_DICT="yes", FDTP_CONFIGURE_OWNKERNEL="yes",
                   FDTP_MSG_LANG="ja", FDTP_CONFIGURE_DT=m.dt, IMG_LOG=log,
                   PATH=bindir + os.pathsep + os.environ.get("PATH", ""))
    for shell in SHELLS:
        open(log, "w").close()
        code, text = run([shell, os.path.join(fake, "install_pomera.sh")], env=env, stdin="")
        calls = open(log).read().splitlines()
        check(code == 0 and calls == ["internal persist", "dict persist", "runuser user1",
                                      "atok pomera_atok_mozc.py install HOME=/srv/user1"],
              "image first boot calls: %s %s" % (calls, text))
        check("読み取り専用マウント" in text and "ATOK" in text and "sudo reboot" not in text, "image first boot messages: " + text)
    m.device()


def test_setup(m):
    """pomera/pomera_setup.sh (the .deb's fdtp-pomera-setup) without root:
    the machine is replaced as for configure; nothing is set up."""
    print("== pomera/pomera_setup.sh (fdtp-pomera-setup; without root)")
    script = os.path.join(POMERA, "pomera_setup.sh")
    sandbox = os.path.join(m.root, "setup-sandbox")
    kroot = os.path.join(sandbox, "kernel")
    for f in ("usr/share/keyrings/pomera-kernel.asc", "etc/apt/sources.list.d/pomera-kernel.sources"):
        os.makedirs(os.path.dirname(os.path.join(kroot, f)), exist_ok=True)
        open(os.path.join(kroot, f), "w").close()

    def setup(*args, uid="1000", probe="echo should-not-run; exit 1", tty="no", stdin="", lang=None, heif="yes", own="no"):
        env = base_env(FDTP_CONFIGURE_DT=m.dt, FDTP_CONFIGURE_UID=uid, FDTP_CONFIGURE_PROBE=probe, FDTP_CONFIGURE_TTY=tty,
                       FDTP_CONFIGURE_HEIF=heif, FDTP_CONFIGURE_APT="echo apt-ran", FDTP_CONFIGURE_OWNKERNEL=own,
                       FDTP_KERNEL_APT_ROOT=kroot, FDTP_WIFI_PS_ROOT=os.path.join(sandbox, "ps"),
                       FDTP_LEGACY_ROOT=os.path.join(sandbox, "legacy"))
        if lang:
            env["LANG"] = lang
        return run(["sh", script] + list(args), env=env, stdin=stdin)

    code, text = setup("--help")
    check(code == 0 and "--undo" in text and "--status" in text and "FDTP_CONFIGURE_" not in text, "setup --help: " + text)
    code, text = setup("--bogus")
    check(code == 2 and "unknown option" in text and "--undo" in text, "setup --bogus: " + text)
    m.device(b"raspberrypi,4-model-b\0")
    code, text = setup()
    check(code == 1 and "Not a Pomera DM250" in text, "setup, not a DM250: " + text)
    code, text = setup("--status")
    check(code == 1 and text == "", "setup --status, not a DM250: %r" % text)
    m.device(POMERA_DT)
    code, text = setup()
    check(code == 1 and "needs root" in text and "Wi-Fi" not in text, "setup, DM250 without root: " + text)
    # Not pomera-kernel: the notice, nothing asked or changed.
    for lang, want, unchanged in ((None, LEGACY_EN, "Pomera-specific additional settings were not changed."),
                                  ("ja_JP.UTF-8", LEGACY_JA, "Pomera 固有の追加設定は変更しませんでした。")):
        code, text = setup(uid="0", probe="echo vfat", tty="yes", stdin="", lang=lang)
        check(code == 0 and want in text and unchanged in text and "[1/2/3]" not in text and "Answer: [" not in text and "入力: [" not in text,
              "setup, other kernel: " + text)
    # pomera-kernel, both answered so that nothing changes: instructions precede the questions, nothing run.
    code, text = setup(uid="0", probe="echo vfat", tty="yes", stdin="y\n3\n", own="yes")
    check(code == 0 and "Pomera-specific additional settings were not changed." in text, "setup y 3: " + text)
    check("Enable Wi-Fi power saving?" in text and "PIO" not in text and "nftables" not in text and "24 MiB" not in text,
          "setup: an old question: " + text)
    check(0 <= text.find("To stop either setting:") < text.find("How should Linux use the Pomera internal documents (1 read only, default on Enter / 2 edit and save too / 3 remove automatic access at boot)? [1/2/3]") and "unpersist" in text,
          "setup: internal undo instructions not before choice")
    # libheif missing: asked after the internal memory; n keeps it out.
    code, text = setup(uid="0", probe="echo vfat", tty="yes", stdin="y\n3\nn\n", heif="no", own="yes")
    check(code == 0 and 0 <= text.find("How should Linux use the Pomera internal documents (1 read only, default on Enter / 2 edit and save too / 3 remove automatic access at boot)? [1/2/3]") < text.find("Install libheif to open HEIC photos?\nIf yes: install through apt\nIf no: skip installation; HEIC cannot be opened\nAnswer: [Y/n]")
          and "apt-ran" not in text and "sudo apt install libheif1 libheif-plugin-libde265" in text, "setup heif n: " + text)
    code, text = setup(uid="0", probe="echo vfat", tty="no", heif="no")
    check("apt-ran install -y libheif1 libheif-plugin-libde265" in text, "setup heif default yes: " + text)
    code, text = setup(uid="0", probe="echo vfat", tty="yes", stdin="y\n3\n", lang="ja_JP.UTF-8", own="yes")
    check(code == 0 and "Pomera 固有の追加設定は変更しませんでした。" in text and "Wi-Fi の省電力をオンにしますか？" in text, "setup ja: " + text)
    m.device()


def test_own_kernel(m):
    print("== own kernel questions, RTC and defaults")
    m.device(POMERA_DT)
    adj = os.path.join(m.root, "adjtime")
    for shell in SHELLS:
        for lang in ("en", "ja"):
            for value, rtc in (("LOCAL", "yes"), ("UTC", "keep"), (None, "keep")):
                if value is None:
                    os.remove(adj)
                else:
                    with open(adj, "w") as f:
                        f.write("0.0 0 0.0\n0\n" + value + "\n")
                code, text, mk = m.configure("--yes", "--lang=" + lang, shell=shell, ownkernel="yes",
                                             adjtime=adj, lang=lang, uid="0", probe="echo vfat")
                check(code == 0 and all(mk.get(k) == v for k, v in {
                    "POMERA_WIFI_PS": "on", "POMERA_RTC": rtc, "POMERA_INTERNAL": "ro"}.items())
                      and not any(k in mk for k in ("POMERA_STABILITY", "POMERA_PDCHARGE", "POMERA_CVE", "POMERA_CLEAN_OLD")),
                      "own configure: %s %s" % (mk, text))
                question = "時刻のずれを直すため、内蔵時計を UTC として読み取る設定に変えますか？\nはいの場合：変更\nいいえの場合：現在の設定を残す\n入力:" if lang == "ja" else "Read the hardware clock as UTC to correct the time shift?\nIf yes: change\nIf no: keep the current setting\nAnswer:"
                check((question in text) == (rtc == "yes") and LEGACY_EN not in text and LEGACY_JA not in text,
                      "own configure questions: " + text)
            # Default remains a release-time choice.
            code, text, mk = m.configure("--yes", ownkernel="yes", wifi_default="n")
            check(code == 0 and mk.get("POMERA_WIFI_PS") == "off", "wifi default n: " + text)
    # Another kernel: the clock is not asked either.
    with open(adj, "w") as f:
        f.write("0\n0\nLOCAL\n")
    code, text, mk = m.configure("--lang=en", uid="0", probe="echo vfat", tty="yes", adjtime=adj, stdin="")
    check(code == 0 and mk.get("POMERA_RTC") == "keep" and "Read the hardware clock as UTC" not in text and LEGACY_EN in text,
          "other kernel RTC: " + text)
    m.device()


def test_own_setup_install(m):
    print("== own setup and install (fake helpers and commands)")
    fake = os.path.join(m.root, "own-setup")
    os.makedirs(fake, exist_ok=True)
    for name in ("pomera_questions.sh", "install_pomera.sh"):
        shutil.copy(os.path.join(POMERA, name), fake)
    log = os.path.join(fake, "calls")
    helpers = {
        "pomera_kernel_apt.sh": 'case "$1" in status) exit 0 ;; *) echo "kapt $*" >> "$OWN_LOG" ;; esac\n',
        "pomera_wifi_ps.sh": 'case "$1" in status) [ "$PS" = yes ] && echo /etc/NetworkManager/conf.d/90-pomera-wifi-powersave.conf ;; *) echo "ps $*" >> "$OWN_LOG" ;; esac\n',
        "pomera_mount_internal.sh": 'case "$1" in fstype|persisted) exit 1 ;; *) echo "UNEXPECTED mount $*" >> "$OWN_LOG"; exit 8 ;; esac\n',
        "id": 'echo 0\n',
        "timedatectl": 'echo "rtc $*" >> "$OWN_LOG"\n',
    }
    for name, body in helpers.items():
        with open(os.path.join(fake, name), "w") as f:
            f.write("#!/bin/sh\n" + body)
        os.chmod(os.path.join(fake, name), 0o755)
    adj = os.path.join(fake, "adjtime")
    with open(adj, "w") as f:
        f.write("0\n0\nLOCAL\n")
    legacy = os.path.join(fake, "legacy")
    for f in ("etc/systemd/system/pdcharge.service", "etc/udev/rules.d/92-pomera-dma.rules"):
        os.makedirs(os.path.dirname(os.path.join(legacy, f)), exist_ok=True)
        open(os.path.join(legacy, f), "w").close()
    env = base_env(FDTP_POMERA_DIR=fake, FDTP_CONFIGURE_DT=m.dt, FDTP_CONFIGURE_UID="0",
                   FDTP_CONFIGURE_OWNKERNEL="yes", FDTP_CONFIGURE_ADJTIME=adj,
                   FDTP_CONFIGURE_TTY="yes", FDTP_CONFIGURE_HEIF="yes", FDTP_MSG_LANG="en",
                   OWN_LOG=log, PS="no", PATH=fake + os.pathsep + os.environ.get("PATH", ""))
    m.device(POMERA_DT)
    setup = os.path.join(POMERA, "pomera_setup.sh")
    for shell in SHELLS:
        for ps, legacy_root, args, answers, want in (
                ("no", legacy, ["--yes"], "", ["rtc set-local-rtc 0"]),
                ("yes", legacy, ["--yes"], "", ["ps on", "rtc set-local-rtc 0"]),
                ("no", "", [], "n\nn\n", ["ps off"]),
                ("yes", "", [], "n\nn\n", [])):
            env.update(PS=ps, FDTP_LEGACY_ROOT=legacy_root or os.path.join(fake, "none"))
            open(log, "w").close()
            code, text = run([shell, setup] + args, env=env, stdin=answers)
            check(code == 0 and open(log).read().splitlines() == want,
                  "own setup calls %s %s: %s %s" % (ps, args, open(log).read(), text))
            listed = "pdcharge.service" in text and "92-pomera-dma.rules" in text and "git clone -b ichinomoto-kernel" in text
            check(listed == bool(legacy_root) and LEGACY_EN not in text, "leftovers list: " + text)
        env.update(PS="yes", FDTP_LEGACY_ROOT=legacy)
        open(log, "w").close()
        code, text = run([shell, setup, "--undo", "--yes"], env=env)
        check(code == 0 and open(log).read().splitlines() == ["ps on", "kapt remove"] and "PIO" not in text
              and "pomera_pdcharge.sh remove" in text, "own undo: %s %s" % (open(log).read(), text))
        code, text = run([shell, setup, "--status"], env=env)
        check(code == 0 and "Wi-Fi power-saving-off setting: present" in text and "pdcharge" not in text, "own status: " + text)
        # Stale answers cannot reapply the old workarounds.
        open(log, "w").close()
        stale = dict(env, POMERA_STABILITY="yes", POMERA_PDCHARGE="yes", POMERA_CVE="yes", POMERA_CLEAN_OLD="yes")
        code, text = run([shell, os.path.join(fake, "install_pomera.sh")], env=stale)
        check(code == 0 and not open(log).read(), "stale own install: " + text)
        for name, value, want in (("POMERA_WIFI_PS", "off", "ps off\n"),
                                  ("POMERA_WIFI_PS", "on", "ps on\n"),
                                  ("POMERA_RTC", "yes", "rtc set-local-rtc 0\n")):
            open(log, "w").close()
            code, text = run([shell, os.path.join(fake, "install_pomera.sh")], env=dict(env, **{name: value}))
            check(code == 0 and open(log).read() == want, "isolated install %s: %s" % (name, text))
    m.device()


def test_kernel_apt(m):
    print("== kernel apt: source/remove/status, the key the image's fdtp.sources uses, key validation")
    m.device(POMERA_DT)
    fake = os.path.join(m.root, "kernel-apt")
    os.makedirs(fake)
    for name in ("pomera_questions.sh", "pomera_kernel_apt.sh", "pomera-kernel.asc", "install_pomera.sh"):
        shutil.copy(os.path.join(POMERA, name), fake)
    # macOS mktemp -d can choose its OS-managed temp directory even with TMPDIR.
    # Keep gpg's throwaway directory inside this test's sandbox on every platform.
    helper_copy = os.path.join(fake, "pomera_kernel_apt.sh")
    with open(helper_copy) as f:
        helper_source = f.read()
    with open(helper_copy, "w") as f:
        f.write(helper_source.replace('gpghome=$(mktemp -d)',
                                     'gpghome=$(mktemp -d "$FDTP_KERNEL_APT_ROOT/../gpg.XXXXXXXX")'))
    log = os.path.join(fake, "calls")
    root = os.path.join(fake, "root")
    os.makedirs(root)
    key = os.path.join(root, "usr/share/keyrings/pomera-kernel.asc")
    source = os.path.join(root, "etc/apt/sources.list.d/pomera-kernel.sources")
    # The own SD image's FDTP source (tools/image/build_image.sh write_sources): signed with the same key.
    fdtp_sources = os.path.join(root, "etc/apt/sources.list.d/fdtp.sources")
    fdtp_text = ("Types: deb\nURIs: https://yasoteien.github.io/fdtp-apt/\nSuites: stable\nComponents: main\n"
                 "Architectures: armhf\nSigned-By: /usr/share/keyrings/pomera-kernel.asc\n")
    for name, body in {
        "id": "echo 0\n",
        "apt": 'echo "$*" >> "$APT_LOG"; exit 0\n',
        "pomera_wifi_ps.sh": 'case "$1" in on|off) exit 0 ;; *) exit 1 ;; esac\n',
        "pomera_mount_internal.sh": 'exit 1\n',
    }.items():
        path = os.path.join(fake, name)
        with open(path, "w") as f:
            f.write("#!/bin/sh\n" + body)
        os.chmod(path, 0o755)
    env = base_env(FDTP_POMERA_DIR=fake, FDTP_KERNEL_APT_ROOT=root, FDTP_CONFIGURE_UID="0",
                   FDTP_CONFIGURE_DT=m.dt, FDTP_CONFIGURE_TTY="yes", FDTP_CONFIGURE_HEIF="yes",
                   FDTP_CONFIGURE_PROBE="exit 1", FDTP_CONFIGURE_APT=os.path.join(fake, "apt"),
                   POMERA_KERNEL_APT_URL="http://apt.example.invalid/kernel/", APT_LOG=log,
                   FDTP_MSG_LANG="en", PATH=fake + os.pathsep + os.environ.get("PATH", ""))
    own = dict(env, FDTP_CONFIGURE_OWNKERNEL="yes")
    setup = os.path.join(POMERA, "pomera_setup.sh")
    helper = os.path.join(fake, "pomera_kernel_apt.sh")
    installer = os.path.join(fake, "install_pomera.sh")
    bundled = open(os.path.join(fake, "pomera-kernel.asc"), "rb").read()
    expected = ("Types: deb\nURIs: http://apt.example.invalid/kernel/\nSuites: stable\n"
                "Components: main\nArchitectures: armhf\nSigned-By: /usr/share/keyrings/pomera-kernel.asc\n")

    def clean():
        for f in (key, source, fdtp_sources, log):
            if os.path.exists(f):
                os.remove(f)

    for shell in SHELLS:
        clean()
        # Another kernel: nothing asked, nothing installed (1.18 offered pomera-kernel on ichinomoto's image).
        for lang in ("en", "ja"):
            code, text, mk = m.configure("--yes", "--lang=" + lang, shell=shell, lang=lang)
            check(code == 0 and mk.get("POMERA_KERNEL_APT") == "keep" and "Install pomera-kernel" not in text,
                  "kernel apt configure, other kernel: " + text)
        question_body = '. "$PDIR/pomera_questions.sh"; msg_init; tty_init 1; ask_kernel_apt; echo "RESULT=$KERNEL_APT"'
        code, text = run([shell, "-c", question_body], env=dict(env, PDIR=fake))
        check(code == 0 and text == "RESULT=keep\n" and not os.path.exists(key), "kernel apt, other kernel: " + text)
        code, text = run([shell, setup, "--yes"], env=env)
        check(code == 0 and not os.path.exists(key) and not os.path.exists(log) and LEGACY_EN in text,
              "kernel apt setup, other kernel, did something: " + text)
        # install is gone: the helper and a 1.18 config.mk's yes only point to the new image.
        for args, want_code in (([helper, "install"], 2), ([installer], 0)):
            code, text = run([shell] + args, env=dict(env, POMERA_KERNEL_APT="yes"))
            check(code == want_code and "dropped in FDTP 1.19" in text and "pomera-dm250-image" in text
                  and not os.path.exists(key) and not os.path.exists(source) and not os.path.exists(log)
                  and "sudo reboot" not in text, "kernel apt install dropped %s: %s" % (args[-1], text))
        code, text = run([shell, helper], env=env)
        check(code == 2 and "usage" in text, "kernel apt without a mode: " + text)
        for mode in ("no", "keep"):
            code, text = run([shell, installer], env=dict(env, POMERA_KERNEL_APT=mode))
            check(code == 0 and not os.path.exists(log) and not os.path.exists(key), "kernel apt no/keep: " + text)
        # pomera-kernel: the source is added when missing, then left alone.
        for want in ("source", "keep"):
            code, text, mk = m.configure("--yes", ownkernel="yes", kernel_root=root, shell=shell)
            check(code == 0 and mk.get("POMERA_KERNEL_APT") == want, "own apt configure: " + text)
            code, text = run([shell, "-c", question_body], env=dict(own, PDIR=fake))
            check(code == 0 and text == "RESULT=" + want + "\n", "own apt question: " + text)
            code, text = run([shell, setup, "--yes"], env=own)
            check(code == 0 and os.path.exists(key) and open(key, "rb").read() == bundled
                  and open(source).read() == expected and os.stat(key).st_mode & 0o777 == 0o644
                  and os.stat(source).st_mode & 0o777 == 0o644 and not os.path.exists(log), "own apt setup: " + text)
        # --status and --undo with only the kernel source (no other user of the key): both go.
        for lang, label in (("en", "apt distribution source registration / signature verification key for pomera-kernel (test release)"), ("ja", "pomera-kernel（試験版）を apt で入れるための配布元の登録・署名確認用の鍵")):
            code, text = run([shell, setup, "--status"], env=dict(own, FDTP_MSG_LANG=lang))
            check(code == 0 and label in text, "kernel apt setup status: " + text)
        code, text = run([shell, setup, "--undo", "--yes"], env=own)
        check(code == 0 and "kernel stays installed" in text and not os.path.exists(key)
              and not os.path.exists(source), "kernel apt undo: " + text)
        # The own SD image: fdtp.sources is signed with the same key. --undo removes the
        # kernel source only and keeps the key; afterwards nothing is listed any more.
        code, text = run([shell, helper, "source"], env=env)
        with open(fdtp_sources, "w") as f:
            f.write(fdtp_text)
        code, text = run([shell, helper, "status"], env=env)
        check(code == 0, "image: kernel source there, status: " + text)
        code, text = run([shell, setup, "--undo", "--yes"], env=own)
        check(code == 0 and not os.path.exists(source) and os.path.exists(key) and open(key, "rb").read() == bundled
              and open(fdtp_sources).read() == fdtp_text and "is kept" in text, "image undo kept the key: " + text)
        code, text = run([shell, helper, "status"], env=env)
        check(code == 1, "image: only the key used by fdtp.sources is left, status: %d %s" % (code, text))
        code, text = run([shell, setup, "--status"], env=own)
        check(code == 1 and "apt distribution source" not in text, "image: setup --status lists the key: " + text)
        code, text = run([shell, helper, "remove"], env=env)
        check(code == 0 and os.path.exists(key), "image: remove again kept the key: " + text)
        # The same with the old one-line list (sources.list) naming the key.
        os.remove(fdtp_sources)
        lst = os.path.join(root, "etc/apt/sources.list")
        with open(lst, "w") as f:
            f.write("deb [signed-by=/usr/share/keyrings/pomera-kernel.asc] https://yasoteien.github.io/fdtp-apt/ stable main\n")
        code, text = run([shell, helper, "remove"], env=env)
        check(code == 0 and os.path.exists(key), "sources.list user kept the key: " + text)
        os.remove(lst)
        # The key file belongs to the package pomera-archive-keyring (it may hold newer
        # keys): source and remove leave it alone, status does not list it.
        owner = os.path.join(root, "var/lib/dpkg/info/pomera-archive-keyring.list")
        os.makedirs(os.path.dirname(owner), exist_ok=True)
        open(owner, "w").close()
        with open(key, "w") as f:
            f.write("a newer key file\n")
        code, text = run([shell, helper, "source"], env=env)
        check(code == 0 and os.path.exists(source) and open(key).read() == "a newer key file\n", "packaged key, source: " + text)
        code, text = run([shell, helper, "remove"], env=env)
        check(code == 0 and not os.path.exists(source) and open(key).read() == "a newer key file\n", "packaged key, remove: " + text)
        code, text = run([shell, helper, "status"], env=env)
        check(code == 1, "packaged key, status: " + text)
        # Installed but the key file is gone: put the bundled one back.
        os.remove(key)
        code, text = run([shell, helper, "source"], env=env)
        check(code == 0 and open(key, "rb").read() == bundled, "packaged key missing, source: " + text)
        os.remove(owner)
        code, text = run([shell, helper, "remove"], env=env)
        check(code == 0 and not os.path.exists(key), "no other user: key removed: " + text)
        # Either our source or an unused key means status=true.
        code, text = run([shell, helper, "source"], env=env)
        os.remove(key)
        code, text = run([shell, helper, "status"], env=env)
        check(code == 0, "kernel source-only status: " + text)
        code, text = run([shell, helper, "source"], env=env)
        os.remove(source)
        code, text = run([shell, helper, "status"], env=env)
        check(code == 0, "kernel key-only status: " + text)
        code, text = run([shell, helper, "remove"], env=env)
        code, text = run([shell, helper, "status"], env=env)
        check(code == 1, "kernel apt empty status: " + text)
        code, text = run([shell, helper, "remove"], env=dict(env, FDTP_CONFIGURE_UID="1000"))
        check(code == 1 and "need root" in text, "kernel apt remove without root: " + text)
        # Missing gpg must stop before placing either file.
        nogpg = os.path.join(fake, "nogpg")
        os.makedirs(nogpg, exist_ok=True)
        if not os.path.exists(os.path.join(nogpg, "dirname")):
            os.symlink(shutil.which("dirname"), os.path.join(nogpg, "dirname"))
        code, text = run([shutil.which(shell), helper, "source"], env=dict(env, PATH=nogpg))
        check(code == 1 and "needs gpg" in text and not os.path.exists(key)
              and not os.path.exists(source), "kernel apt missing gpg: " + text)
        code, text = run([shell, helper, "source"], env=dict(env, POMERA_KERNEL_APT_URL=""))
        check(code == 0 and "URIs: https://yasoteien.github.io/pomera-kernel-apt/\n" in open(source).read(),
              "kernel apt default URL: " + text)
        code, text = run([shell, helper, "remove"], env=env)
        # Fake gpg reports a different primary fingerprint without importing keys.
        badbin = os.path.join(fake, "badbin")
        os.makedirs(badbin, exist_ok=True)
        with open(os.path.join(badbin, "gpg"), "w") as f:
            f.write("#!/bin/sh\nprintf 'pub::::::::::\\nfpr:::::::::0000000000000000000000000000000000000000:\\n'\n")
        os.chmod(os.path.join(badbin, "gpg"), 0o755)
        code, text = run([shell, helper, "source"], env=dict(env, PATH=badbin + os.pathsep + env["PATH"]))
        check(code == 1 and "fingerprint mismatch" in text and not os.path.exists(key)
              and not os.path.exists(source), "kernel apt wrong fingerprint: " + text)
        # An unreadable key stops before placing anything.
        with open(os.path.join(fake, "pomera-kernel.asc"), "w") as f:
            f.write("invalid public key\n")
        code, text = run([shell, helper, "source"], env=env)
        check(code != 0 and not os.path.exists(key) and not os.path.exists(source), "kernel apt invalid key: " + text)
        with open(os.path.join(fake, "pomera-kernel.asc"), "wb") as f:
            f.write(bundled)
        check(not os.path.exists(log), "apt was run: " + (open(log).read() if os.path.exists(log) else ""))
        check(not any(f.endswith((".gpg", ".kbx")) for f in os.listdir(fake)), "gpg wrote a keyring/trustdb")
    m.device()



def test_wording_regressions(m):
    print("== wording: configured ro/rw, clock-only undo, declined undo, reboot and post-kernel instructions")
    fake = os.path.join(m.root, "wording")
    os.makedirs(fake)
    shutil.copy(os.path.join(POMERA, "pomera_questions.sh"), fake)
    source = open(os.path.join(POMERA, "pomera_mount_internal.sh")).read()
    source = source.replace("/etc/", fake + "/etc/")
    # The original helper requires root and an eMMC device even for persisted.
    # Remove only those two guards in the sandbox copy; exercise the real readers.
    source = source.replace('[ "$(id -u)" = 0 ] || { echo "run with sudo" >&2; exit 1; }', ':')
    source = source.replace('[ -b $DEV ] || { echo "$DEV is missing: no internal eMMC here" >&2; exit 1; }', ':')
    with open(os.path.join(fake, "pomera_mount_internal.sh"), "w") as f:
        f.write(source)
    os.makedirs(os.path.join(fake, "etc/systemd/system"))
    fstab = os.path.join(fake, "etc/fstab")
    unit = os.path.join(fake, "etc/systemd/system/pomera-internal.service")
    with open(fstab, "w") as f:
        f.write("/dev/fake /mnt/pomera-internal vfat ro 0 0\n")
    log = os.path.join(fake, "calls")
    helpers = {
        "pomera_wifi_ps.sh": 'case "$1" in status) [ "$PS" = yes ] || exit 1; echo /etc/NetworkManager/conf.d/90-pomera-wifi-powersave.conf ;; on) echo ps >> "$WORD_LOG"; exit "${REMOVE_FAIL:-0}" ;; *) exit 1 ;; esac\n',
        "pomera_kernel_apt.sh": 'case "$1" in status) [ "$APT_SET" = yes ] ;; remove) echo apt >> "$WORD_LOG" ;; *) exit 1 ;; esac\n',
    }
    for name, body in helpers.items():
        with open(os.path.join(fake, name), "w") as f:
            f.write("#!/bin/sh\n" + body)
    adj = os.path.join(fake, "adjtime")
    with open(adj, "w") as f:
        f.write("0\n0\nLOCAL\n")
    m.device(POMERA_DT)
    env = base_env(FDTP_POMERA_DIR=fake, FDTP_CONFIGURE_DT=m.dt, FDTP_CONFIGURE_UID="0",
                   FDTP_CONFIGURE_ADJTIME=adj, FDTP_CONFIGURE_TTY="yes", WORD_LOG=log,
                   PS="no", APT_SET="no", FDTP_LEGACY_ROOT=os.path.join(fake, "no-legacy"))
    setup = os.path.join(POMERA, "pomera_setup.sh")
    mount = os.path.join(fake, "pomera_mount_internal.sh")
    for shell in SHELLS:
        for lang, ro, rw, clock, none in (
                ("ja", "内蔵文書：読み取り専用で使う設定", "内蔵文書：読み書きで使う設定", "時計の読み取り設定は対象外", "このコマンドで解除できる追加設定はありません"),
                ("en", "Internal documents: read-only access configured", "Internal documents: read-write access configured", "Hardware clock interpretation is outside", "There are no additional settings this command can remove")):
            env["FDTP_MSG_LANG"] = lang
            for mode, want, absent in (("ro", ro, rw), ("rw", rw, ro)):
                if mode == "rw":
                    open(unit, "w").close()
                code, text = run([shell, mount, "persisted-mode"], env=env)
                check(code == 0 and text.strip() == mode, "real configured-mode reader: " + text)
                code, text = run([shell, setup, "--status"], env=env)
                check(code == 0 and want in text and absent not in text, "configured status %s: %s" % (mode, text))
            os.remove(unit)
            # Read-write service alone is sufficient, independently of fstab.
            content = open(fstab).read()
            open(fstab, "w").close()
            open(unit, "w").close()
            code, text = run([shell, setup, "--status"], env=env)
            check(code == 0 and rw in text and ro not in text, "service-only rw status: " + text)
            os.remove(unit)
            code, text = run([shell, setup, "--undo", "--yes"], env=env)
            check(code == 0 and clock in text and none in text and "sudo reboot" not in text,
                  "clock-only undo: " + text)
            with open(fstab, "w") as f:
                f.write(content)
            # The removal question declined: no writes and no reboot advice.
            open(log, "w").close()
            code, text = run([shell, setup, "--undo"], env=dict(env, PS="yes"), stdin="n\n")
            check(code == 0 and "sudo reboot" not in text and not open(log).read(), "declined undo: " + text)
            check(text.count("大文字の方を選びます" if lang == "ja" else "Press Enter without typing") == 1,
                  "hint not shown exactly once: " + text)
            # Isolate each successful, failed, or immediate-only change.
            open(fstab, "w").close()
            for extra, answers, calls, reboot in (
                    ({"PS": "yes"}, "y\n", "ps\n", False),
                    ({"APT_SET": "yes"}, "y\n", "apt\n", False)):
                open(log, "w").close()
                code, text = run([shell, setup, "--undo"], env=dict(env, **extra), stdin=answers)
                check(code == 0 and open(log).read() == calls and ("sudo reboot" in text) == reboot,
                      "conditional reboot %s: %s" % (extra, text))
            with open(fstab, "w") as f:
                f.write(content)
    m.device()



def test_review2_wording(m):
    print("== review 2: summary meanings, login mount state and public help")
    m.device(POMERA_DT)
    for lang in ("ja", "en"):
        code, text, mk = m.configure("--yes", "--lang=" + lang, uid="0", probe="echo vfat", lang=lang, ownkernel="yes")
        summary = text.split("== 設定（" if lang == "ja" else "== Settings (", 1)[1]
        check(("起動時に読み取り専用で自動利用" if lang == "ja" else "automatic read-only access at boot") in summary
              and ("配布元の登録のみ" if lang == "ja" else "register distribution source only") in summary,
              "summary meanings " + lang + ": " + summary)
    fake = os.path.join(m.root, "review2")
    os.makedirs(fake)
    source = open(os.path.join(POMERA, "pomera_mount_internal.sh")).read()
    profile = source.split("cat > $PROFILE <<'PROFILE_END'\n", 1)[1].split("\nPROFILE_END", 1)[0]
    statefile = os.path.join(fake, "check")
    profile = profile.replace("/var/lib/pomera-internal/check", statefile)
    for shell in SHELLS:
        for lang in ("ja", "en"):
            for mount, expected, absent in (
                    ("ro", "読み取り専用で利用できます。" if lang == "ja" else "Available read-only.", "現在は利用できません。" if lang == "ja" else "Currently unavailable."),
                    ("none", "現在は利用できません。" if lang == "ja" else "Currently unavailable.", "読み取り専用で利用できます。" if lang == "ja" else "Available read-only.")):
                with open(statefile, "w") as f:
                    f.write("state=damaged\nmount=" + mount + "\n")
                code, text = run([shell, "-c", profile], env=base_env(LANG=lang))
                check(code == 0 and expected in text and absent not in text
                      and ("読み書きできることを確認できませんでした。" if lang == "ja" else "could not confirm that internal documents") in text,
                      "login mount state %s %s: %s" % (lang, mount, text))
        code, help_text = run([shell, os.path.join(POMERA, "pomera_setup.sh"), "--help"])
        check("pomera-kernel" in help_text and "1.18" in help_text
              and not re.search(r"own kernel|自前|作者|FDTP_CONFIGURE_", help_text, re.I), "public help: " + help_text)
    m.device()

def test_dict(m):
    print("== stock dictionary questions, setup status/undo and install forwarding")
    for shell in SHELLS:
        for lang, question in (("ja", "純正の電子辞書を FDTP で使えるようにしますか？"),
                               ("en", "Make the stock electronic dictionaries available to FDTP?")):
            m.device(POMERA_DT)
            code, text, mk = m.configure("--yes", uid="0", shell=shell, lang=lang,
                                         dict_probe="exit 0", ownkernel="yes")
            check(code == 0 and mk.get("POMERA_DICT") == "yes" and question in text
                  and text.index("fstab.bak-dict") < text.index(question)
                  and "unpersist" in text and "umount" in text, "dictionary default/intro: " + text)
            code, text, mk = m.configure("--lang=" + lang, uid="0", tty="yes", stdin="n\nn\n", shell=shell,
                                         lang=lang, dict_probe="exit 0", ownkernel="yes")
            check(code == 0 and mk.get("POMERA_DICT") == "no", "dictionary no: " + text)
            for opts in ({"uid": "1000"}, {"uid": "0", "dict_probe": "exit 1"},
                         {"uid": "0", "uname": "Darwin", "dict_probe": "exit 0"}):
                code, text, mk = m.configure("--yes", shell=shell, lang=lang, ownkernel="yes", **opts)
                check(code == 0 and mk.get("POMERA_DICT") == "keep" and question not in text,
                      "dictionary skipped: " + text)
            m.device(b"ordinary,pc\0")
            code, text, mk = m.configure("--yes", uid="0", shell=shell, dict_probe="exit 0", ownkernel="yes")
            check(code == 0 and mk.get("POMERA_DICT") == "keep" and question not in text,
                  "dictionary non-DM250: " + text)
            m.device(POMERA_DT)
            code, text, mk = m.configure("--yes", uid="0", shell=shell, lang=lang, dict_probe="exit 0")
            check(code == 0 and mk.get("POMERA_DICT") == "keep" and question not in text,
                  "dictionary on another kernel: " + text)
    fake = os.path.join(m.root, "dict-setup")
    os.makedirs(fake)
    shutil.copy(os.path.join(POMERA, "pomera_questions.sh"), fake)
    log = os.path.join(fake, "calls")
    helpers = {
        "pomera_mount_dict.sh": 'case "$1" in probe) exit 0 ;; persisted) [ "$FAKE_DICT_SET" = yes ] ;; *) echo "$1" >> "$DICT_LOG" ;; esac\n',
        "install_pomera.sh": 'echo "DICT=$POMERA_DICT" >> "$DICT_LOG"\n',
    }
    for name in ("pomera_wifi_ps.sh", "pomera_mount_internal.sh", "pomera_kernel_apt.sh"):
        helpers[name] = 'exit 1\n'
    for name, body in helpers.items():
        with open(os.path.join(fake, name), "w") as f:
            f.write("#!/bin/sh\n" + body)
    m.device(POMERA_DT)
    env = base_env(FDTP_POMERA_DIR=fake, FDTP_CONFIGURE_DT=m.dt, FDTP_CONFIGURE_UID="0",
                   FDTP_CONFIGURE_HEIF="yes", FDTP_CONFIGURE_OWNKERNEL="yes",
                   FDTP_CONFIGURE_DICT_PROBE="exit 0", FDTP_CONFIGURE_PROBE="exit 1",
                   FDTP_CONFIGURE_TTY="no", FAKE_DICT_SET="yes", DICT_LOG=log, FDTP_MSG_LANG="en")
    setup = os.path.join(POMERA, "pomera_setup.sh")
    for shell in SHELLS:
        code, text = run([shell, setup, "--status"], env=env)
        check(code == 0 and "Stock dictionaries: read-only access configured" in text, "dictionary status: " + text)
        open(log, "w").close()
        code, text = run([shell, setup, "--undo", "--yes"], env=env)
        check(code == 0 and open(log).read() == "unpersist\n", "dictionary undo: " + text)
        open(log, "w").close()
        code, text = run([shell, setup, "--yes"], env=env)
        check(code == 0 and open(log).read() == "DICT=yes\n", "dictionary setup forwarding: " + text)
    # Real installer, harmless helpers and fake id: only the dictionary action.
    shutil.copy(os.path.join(POMERA, "install_pomera.sh"), os.path.join(fake, "install_pomera.sh"))
    bindir = os.path.join(fake, "bin")
    os.makedirs(bindir)
    with open(os.path.join(bindir, "id"), "w") as f:
        f.write("#!/bin/sh\necho 0\n")
    os.chmod(os.path.join(bindir, "id"), 0o755)
    env.update(PATH=bindir + os.pathsep + env["PATH"])
    for shell in SHELLS:
        for answer, want in (("yes", "persist\n"), ("no", "unpersist\n"), ("keep", "")):
            open(log, "w").close()
            code, text = run([shell, os.path.join(fake, "install_pomera.sh")], env=dict(env, POMERA_DICT=answer))
            check(code == 0 and open(log).read() == want, "dictionary installer " + answer + ": " + text)
    # fdtp never links the gate or the reader (they are in fdtp-dict, a
    # program of its own); fdtp-dict is built on Linux only, and only where
    # its private source src/jds.c is.
    private = os.path.exists(os.path.join(APP, "src", "jds.c"))
    for uname in ("Linux", "Darwin"):
        code, text = run(["make", "-pn", "UNAME=" + uname], env=base_env())
        common = re.search(r"^COMMON = (.*)$", text, re.M)
        names = common.group(1).split() if common else []
        check(common and "dict_ui" in names and not {"dict_gate", "jds", "jds_main"} & set(names),
              "dictionary objects of fdtp " + uname)
        check(bool(re.search(r"^DICT_EXE :?= .*fdtp-dict$", text, re.M)) == (uname == "Linux" and private),
              "fdtp-dict built " + uname)
    m.device()


def test_private(tmp):
    """The checks of tools/make_public.sh on these files (when it is there:
    it is not in the public copy)."""
    print("== no private names")
    public = os.path.join(APP, "tools", "make_public.sh")
    if not os.path.exists(public):
        print("  (tools/make_public.sh not here: skipped)")
        return
    with open(public, encoding="utf-8") as f:
        m = re.search(r"^PRIVATE='([^']*)'", f.read(), re.M)
    check(m, "PRIVATE= not found in make_public.sh")
    if not m:
        return
    pattern = re.compile(m.group(1), re.I)
    files = [CONFIGURE, os.path.join(APP, "mk", "install.mk"), os.path.abspath(__file__),
             os.path.join(APP, "tools", "make_deb.sh"), os.path.join(APP, "tools", "make_sysroot.sh")]
    debian = os.path.join(APP, "packaging", "debian")
    if os.path.isdir(debian):
        files += [os.path.join(debian, f) for f in sorted(os.listdir(debian))]
    files += [os.path.join(POMERA, f) for f in sorted(os.listdir(POMERA)) if not f.startswith(".") and f != "__pycache__"]
    for path in files:
        if os.path.isdir(path):
            continue
        with open(path, encoding="utf-8", errors="replace") as f:
            for n, line in enumerate(f, 1):
                check(not pattern.search(line) and not pattern.search(os.path.basename(path)),
                      "%s:%d private: %s" % (os.path.relpath(path, APP), n, line.strip()[:80]))


def main():
    tmp = tempfile.mkdtemp(prefix="fdtp-configure-")
    try:
        m = Machine(tmp)
        for test, args in ((test_syntax, ()), (test_deps_cover_makefiles, ()), (test_darwin, (m,)),
                           (test_linux_deps, (m,)), (test_options, (m,)), (test_pomera, (m,)), (test_install, (m,)),
                           (test_make_reads_config, (m,)), (test_install_pomera, (m,)), (test_wifi_ps, (m,)),
                           (test_image_contract, (m,)), (test_setup, (m,)), (test_heif, (m,)),
                           (test_own_kernel, (m,)), (test_own_setup_install, (m,)),
                           (test_kernel_apt, (m,)), (test_wording_regressions, (m,)), (test_review2_wording, (m,)),
                           (test_dict, (m,)), (test_private, (tmp,))):
            try:
                test(*args)
            except Exception as e:  # a broken step is a failure, the others still run
                check(False, "%s: %s: %s" % (test.__name__, type(e).__name__, e))
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    if FAILS:
        print("check_configure: %d failure(s)" % len(FAILS))
        return 1
    print("check_configure: ok (%d checks)" % CHECKS)
    return 0


if __name__ == "__main__":
    sys.exit(main())
