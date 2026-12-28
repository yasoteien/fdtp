#!/usr/bin/env python3
# This file is part of FDTP (File & Directory Tool for Pomera).
# SPDX-FileCopyrightText: 2026 yasoteien
# SPDX-License-Identifier: AGPL-3.0-or-later
"""動画を VPU でデコードして表示する、GStreamer のアプリの最小のサンプル。

  play_vpu.py movie.mp4                 画面に表示（X11 を起動していないコンソールで実行）
  play_vpu.py --plane 31 movie.mp4      出力するプレーンの番号を指定
  play_vpu.py --bench movie.mp4         画面に表示せず、デコードの速さだけを測定

GStreamer がどのデコーダーを選んだかを表示する。VPU のデコーダーの名前は v4l2sl で始まる。
必要なパッケージ: python3-gi gir1.2-gstreamer-1.0 gstreamer1.0-plugins-base
                gstreamer1.0-plugins-good gstreamer1.0-plugins-bad
"""
import argparse
import signal
import sys
import time

import gi

gi.require_version("Gst", "1.0")
from gi.repository import GLib, Gst  # noqa: E402


def main():
    ap = argparse.ArgumentParser(description="動画を VPU でデコードして表示する")
    ap.add_argument("file")
    ap.add_argument("--plane", type=int, default=-1, help="出力するプレーンの番号")
    ap.add_argument("--bench", action="store_true", help="画面に表示せず、デコードの速さを測定する")
    args = ap.parse_args()

    Gst.init(None)
    loop = GLib.MainLoop()
    pipe = Gst.Pipeline.new("player")
    src = Gst.ElementFactory.make("filesrc")
    dec = Gst.ElementFactory.make("decodebin3")     # 形式を調べ、優先順位の高いデコーダーを選ぶ
    sink = Gst.ElementFactory.make("fakesink" if args.bench else "kmssink")
    if not (src and dec and sink):
        sys.exit("GStreamer のプラグインが足りません（説明の「必要なパッケージ」を確かめてください）")
    src.set_property("location", args.file)
    if args.bench:
        sink.set_property("sync", False)
    else:
        sink.set_property("driver-name", "rockchip")
        if args.plane >= 0:
            sink.set_property("plane-id", args.plane)
    for e in (src, dec, sink):
        pipe.add(e)
    src.link(dec)

    state = {"decoder": None, "frames": 0, "first": 0.0, "last": 0.0, "error": None}

    def on_element(_bin, _sub, element):
        factory = element.get_factory()
        if factory and factory.list_is_type(
            Gst.ELEMENT_FACTORY_TYPE_DECODER | Gst.ELEMENT_FACTORY_TYPE_MEDIA_VIDEO
        ):
            state["decoder"] = factory.get_name()

    def on_buffer(_pad, _info):
        now = time.monotonic()
        state["first"] = state["first"] or now
        state["last"] = now
        state["frames"] += 1
        return Gst.PadProbeReturn.OK

    def on_pad(_dec, pad):
        target = sink.get_static_pad("sink")
        if not pad.get_name().startswith("video") or target.is_linked():
            return                                  # この例は映像だけを出す
        # 間に videoconvert や「video/x-raw,format=NV12」を挟まない。挟むとコピーが発生し、大幅に遅くなる
        if pad.link(target) != Gst.PadLinkReturn.OK:
            state["error"] = "デコーダーを出力先（シンク）に接続できません"
            loop.quit()

    def on_message(_bus, msg):
        if msg.type == Gst.MessageType.ERROR:
            state["error"] = msg.parse_error()[0].message
            loop.quit()
        elif msg.type == Gst.MessageType.EOS:
            loop.quit()

    pipe.connect("deep-element-added", on_element)
    dec.connect("pad-added", on_pad)
    sink.get_static_pad("sink").add_probe(Gst.PadProbeType.BUFFER, on_buffer)
    bus = pipe.get_bus()
    bus.add_signal_watch()
    bus.connect("message", on_message)
    for sig in (signal.SIGINT, signal.SIGTERM):
        GLib.unix_signal_add(GLib.PRIORITY_DEFAULT, sig, loop.quit)

    pipe.set_state(Gst.State.PLAYING)
    try:
        loop.run()
    finally:
        pipe.set_state(Gst.State.NULL)              # プレーンとデコーダーを必ず解放する

    if name := state["decoder"]:
        print(f"デコーダー: {name}（{'VPU' if name.startswith('v4l2sl') else 'CPU'}）")
    took = state["last"] - state["first"]
    if took > 0:
        print(f"{state['frames']} フレーム、{(state['frames'] - 1) / took:.1f} fps")
    if state["error"]:
        sys.exit(f"エラー: {state['error']}")


if __name__ == "__main__":
    main()
