/* SPDX-License-Identifier: MIT
 * Pomera DM250（RK3128）の VOP（画面を出す回路）に面を直接出す部品。GPU も X も使わない。libdrm だけに依存。
 * 面 0: RGB565・XRGB8888・NV12 など。1/8〜8 倍の拡大・縮小（双線形、VOP が行う）。透明は効かない。
 * 面 1: 面 0 の上。RGB だけ、等倍だけ。ARGB8888 なら画素ごとの透明。
 *       色には透明度を掛けない（回路が掛ける）。GL で描いた「掛けてある」絵をそのまま出すと、半透明の所が暗くなる。
 * 使い方と注意は docs/hwaccel/COMMON.md。戻り値はどれも 0 以上 = 成功、負 = -errno。1 つの vop は 1 つの糸から使う。
 */
#ifndef POMERA_VOP_H
#define POMERA_VOP_H
#include <stdint.h>
#include <drm_fourcc.h>
#include <xf86drmMode.h>
#ifdef __cplusplus
extern "C" {
#endif

struct vop;

struct vop_buf {
	uint32_t fb, handle, fourcc;
	int w, h;
	uint32_t pitch[2], offset[2];	/* NV12 は [1] が色差 */
	uint64_t size;
	uint8_t *map;			/* vop_buf_new で作った物だけ。書き込みは速く、読み出しは遅い（キャッシュなし） */
	int owned;			/* 部品の内側で使う */
};

/* fd = -1: 画面の装置を自分で開く。0 以上: 渡された fd を使う（GBM と同じ fd にする時。閉じない）。
 * 今の画面を覚え、vop_close で戻す。ほかのプログラムが画面を持っている時は -EACCES か -EBUSY。 */
int vop_open(struct vop **out, int fd);
void vop_close(struct vop *v);		/* 完了を待ち、元の絵とモードに戻す。v が NULL でもよい */

int vop_restore(struct vop *v);		/* 元の絵とモードに戻すだけ。面を vop_buf_free する前に呼ぶと、画面が切れない */
/* 仮想端末の切り替え用。suspend: 元の画面に戻して権利を手放す。resume: 取り直す（両方の面を vop_plane で決め直してから commit） */
int vop_suspend(struct vop *v);
int vop_resume(struct vop *v);

int vop_fd(const struct vop *v);	/* poll に入れる fd。POLLIN が来たら vop_dispatch */
int vop_width(const struct vop *v);
int vop_height(const struct vop *v);
double vop_hz(const struct vop *v);	/* 今のモードの周波数（59.993 など。モードの値から計算） */

/* 液晶の周波数を変える。画素クロックは変えず、縦（足りなければ横）の総数で合わせる。次の vop_commit で効く。
 * その commit だけは完了まで待つ（表示が一瞬切れる）。hz = 0 で元に戻す。 */
int vop_set_hz(struct vop *v, double hz);

/* 面のメモリ。new は連続メモリ（CMA、全体で 64MB）を取る。 */
int vop_buf_new(struct vop *v, int w, int h, uint32_t fourcc, struct vop_buf *b);
/* dmabuf（VPU・RGA・GBM の出力）を面にする。連続メモリでなければ -EINVAL。dfd は呼んだ側が閉じる。
 * NV12 で pitch[1] = 0 なら、色差は offset[1]（0 なら pitch[0] × h）に pitch[0] で並ぶと見る。 */
int vop_buf_import(struct vop *v, int dfd, int w, int h, uint32_t fourcc,
		   const uint32_t pitch[2], const uint32_t offset[2], struct vop_buf *b);
/* 同じ fd の GEM ハンドル（gbm_bo_get_handle）を面にする。ハンドルは閉じない。 */
int vop_buf_wrap(struct vop *v, uint32_t handle, int w, int h, uint32_t fourcc,
		 const uint32_t pitch[2], const uint32_t offset[2], struct vop_buf *b);
int vop_buf_export(struct vop *v, const struct vop_buf *b);	/* dmabuf の fd を返す（RGA・VPU・EGL へ渡す） */
void vop_buf_free(struct vop *v, struct vop_buf *b);	/* 画面に出ている面を消すと、その面は消える */
/* 画面に出ている・出す途中・次に出す予定なら 1。0 になるまで書き換えない。 */
int vop_buf_busy(const struct vop *v, const struct vop_buf *b);

/* 大きなメモリの塗りつぶし。memset で 256KB 以上を一気に塗ると（約 1.9GB/秒）、VOP が行を読めず、動画の面が一瞬ずれる
 * （docs/hwaccel/COMMON.md 12 節）。これは 4KB ごとに 1 マイクロ秒空ける。面のメモリにも普通のメモリにも使える。 */
void vop_fill(void *dst, int byte, uint64_t size);

struct vop_rect { int x, y, w, h; };
/* 次の commit で出す内容を決める。src・dst は NULL なら全体。変えない面は呼ばなくてよい（前の絵が残る）。
 * 面 1 は src と dst の大きさが同じ事。 */
int vop_plane(struct vop *v, int plane, const struct vop_buf *b, const struct vop_rect *src, const struct vop_rect *dst);
int vop_plane_off(struct vop *v, int plane);
/* 面 0 の YUV の種類。bt709 = 1 で BT.709、full = 1 で 0〜255 の範囲（BT.601）。次の commit で効く。
 * 今のカーネルには口が無く -ENOTSUP（BT.601・16〜235 のまま）。その時は RGA か CPU で直す。 */
int vop_yuv(struct vop *v, int bt709, int full);

/* 面 1 の色に透明度を掛けてあるか。premul = 0（初めの値）は掛けていない形。1 は GL などの掛けてある形で、
 * 今のカーネルには口が無く -ENOTSUP。その時は描く側で掛けない形にする。次の commit で効く。 */
int vop_alpha(struct vop *v, int premul);

/* 決めた内容を次の vsync で一度に出す。待たずに戻る。前の commit が終わっていなければ -EBUSY（vop_wait の後に呼ぶ）。
 * 失敗した時は決めた内容を捨て、画面は前のまま。変わった所が無ければ何もせず 0（vop_pending も 0 のまま）。 */
int vop_commit(struct vop *v);
int vop_pending(const struct vop *v);	/* 完了を待っている間 1 */
int vop_dispatch(struct vop *v);	/* 届いた完了を受け取る（待たない）。受け取った数 */
int vop_wait(struct vop *v, int timeout_ms);	/* 完了まで待つ。時間切れは -ETIMEDOUT。待つ物が無ければすぐ 0 */
/* 最後の完了の vsync の番号と時刻（CLOCK_MONOTONIC、マイクロ秒）。番号の差 - 1 が取りこぼした vsync の数 */
void vop_last_flip(const struct vop *v, uint32_t *seq, int64_t *us);

/* sw×sh を縦横比のまま画面の中央に一番大きく置く場所 */
struct vop_rect vop_fit(const struct vop *v, int sw, int sh);

#ifdef __cplusplus
}
#endif
#endif
