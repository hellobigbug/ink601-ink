#include <rtthread.h>
#include "epd_configs.h"
#include "mem_section.h"
#include "string.h"
#include <stdlib.h>
#include <dfs_posix.h>
#if defined(LCD_USING_OPM060D)

/* 水波纹清屏改为直接旧→新揭示（不再先整屏推白），见 epd_display.c 的 want_wipe。 */
int epd_wave_wipe_direct;
/* 1: 这一次水波纹是周期性整屏强清理（白底 1 推黑 + 5 推白交替维护）；
 * 0: 普通每页水波纹，直接用官方 partial 差分表（对角项为 0，白底不驱动）。 */
int epd_wave_wipe_clean;
/* 普通翻页（非水波纹）的清洁灰阶差分：官方部分差分表 + 白底维护（默认 1 推黑+5 推白），无水波纹分带。 */
int epd_wave_gl16_clean;
/* 1: 本次全刷走「先整屏推白、再按白→目标落位」的白场全刷表。
 * 官方 GC16 全刷的对角项是先推黑再推白（白底会黑闪一下），白场全刷把这一段
 * 换成先推白：白底/浅灰界面只轻微泛白，不黑闪，残影同样清干净。 */
int epd_wave_full_white;
/* 普通灰阶差分（GL16）在不变白底/黑字上额外补的维护脉冲数，清理残影、压实黑字，
 * 不改变已变化像素的官方迁移脉冲。0 关闭；运行期可用 msh epdmaint 调。 */
/* White maintenance is off. Every idle polish drives all rows, and pushing white pixels in
 * one direction again and again built up charge: the paper started turning grey within
 * half a minute. Black keeps its two maintenance pulses; the paper is left alone. */
int epd_wave_maint_white = 0;
int epd_wave_maint_black = 2;
/* 水波纹清屏用更强的维护脉冲：仍只驱动目标白/目标黑，不整屏刷白。 */
/* 白底维护：每页把纸面重新推到纯白，避免上一页黑字的白色浮影。
 * 默认 1 黑 + 5 白（共 6 帧，净推白 +4，与 5 黑+9 白 相同），排成「白 黑 白 白 白 白」：
 * 只有一帧推黑且夹在推白之间，纸面最多暗约 30ms 就被推白拉回，几乎看不出闪。 */
int epd_wave_wipe_white = 6;      /* 白底维护总帧数 */
int epd_wave_wipe_black = 3;      /* 0->0 黑字保持的推黑帧数 */
int epd_wave_paper_black = 1;     /* 白底维护里的推黑帧数（0=只推白，长期有电荷累积风险） */
/* 白底维护脉冲的排法：
 *   0 = 连续推黑再推白（旧行为，整屏黑闪明显）
 *   1 = 推白/推黑交替（默认：先推白，推黑隔帧插入，剩余推白收尾）
 *   2 = 只推白（不推黑，无闪；长期有电荷累积变灰风险） */
int epd_wave_paper_pattern = 1;
/* 清屏时对角维护脉冲的起始帧。官方差分表里白与黑的驱动集中在第 13 到 26 帧，
 * 放在这一段两遍清扫就叠成一遍；设成 -1 回到放在驱动末尾的老行为。 */
int epd_wave_wipe_diag_at = 5;
/* 波形末尾保留的保持帧数（官方 partial32 末尾有 4 帧全零保持）。
 * 之前按过渡裁剪会把保持帧一并裁掉，扫描停在驱动相，墨粒回弹会让字发虚变细。 */
int epd_wave_trail_hold = 3;

#ifndef EPD_WAVEFORM_USE_BIN
/* 官方同款 YZC085 波形：14 个温度档。
 * mode0 = GC16（32 帧，整屏清屏，会闪）；mode1 = GL16（32 帧，灰阶差分，
 * 未变化像素的对角项全为 0，不闪）。另保留 EPD_Reader 的 12 帧黑白表作“极速”。 */

static const int yzc085_temp_min[14] = {0,3,6,9,12,15,18,21,24,27,30,33,38,43};
static const int yzc085_temp_max[14] = {3,6,9,12,15,18,21,24,27,30,33,38,43,60};

/* 32 帧波形表来自官方 v2.4.1 CSV（WAVEFORM_FILE_LOAD_MODE=2）：
 *   full    <- /epdui/epdui_config/waveform/epd_waveform.csv
 *   partial <- /epdui/epdui_config/waveform/epd_waveform_partial32.csv
 * 由 tools/gen_wave_tables.py 自动生成，14 个温区内容一致。 */
#include "epd_wave_tables_32.h"

/* 快速差分表：12 帧窗口、尾对齐；极性 2=推向白(15)，1=推向黑(0)，0=不驱动。对角全 0。
 * 驱动层只把「纯黑白 → 纯黑白」的帧交给快速表（见 epd_display.c 的 fast_ok），
 * 所以这里真正被用到的是两条纯黑白过渡。
 *
 * bw10（默认）：纯黑白过渡直接取官方 partial32 表自身的脉冲标定——
 *   15→0：连续 10 个推黑脉冲，与官方表 15→0（Bx10@18..27）完全一致，黑位不打折；
 *   0→15：连续 10 个推白脉冲。官方表是 15 个（Wx15@13..27），但按它自己的步进标定
 *         （0→14 为 10W+10B+7W，即从黑出发 7 个推白脉冲已到灰 14），10 个脉冲落在
 *         灰 14 上下，与 15 的差别肉眼不可辨；每 10 次刷新一次的隐形全刷会把它补满。
 *   两条都占第 2..11 帧，纯黑白帧经首尾裁剪后固定 10 帧（官方 GL16 文本翻页 27 帧）。
 *
 * 旧压缩表（fastwave 1）：官方 partial24 结构的 4/7 压缩——推白 a(old) + 推黑 4 + 推白 b(new)，
 * 净驱动按 4/7 缩放且保号。15→0 只剩 4 个净推黑脉冲（官方 10 个），按官方表的脉冲标定
 * 属于欠驱动，黑位会明显发灰；保留仅供真机对照。
 * 灰阶条目两张表都沿用旧压缩表的算法，只是兜底：含灰阶的帧不会走快速表。 */
static uint8_t yzc085_wave_fast_bw[12][256];
static uint8_t yzc085_wave_fast_bw10[12][256];
static uint8_t yzc085_wave_fast_bwq[12][256];   /* 任意旧灰阶 -> 纯黑白（抗锯齿快翻中间态） */
static int g_fast_wave_built = 0;   /* bit0 旧压缩表 bit1 bw10 bit2 bwq */
int epd_wave_fast_bw_quant;         /* 1: 新帧已量化成纯黑白，用 bwq 表 */
/* 纯黑白快翻脉冲数（运行期可调，msh fastpulse）。默认 10/10 与原版一致：
 * 推黑 10 = 官方 partial32 的 Bx10 满标定；推白官方 15，bw10 取 10。
 * 帧数由较长的一条过渡决定，减白脉冲不减帧；减黑脉冲才减帧，但会欠驱动生残影。 */
int epd_wave_fast_black = 10;
int epd_wave_fast_white = 10;
/* 灰阶差分表方向性推白增强（实验，msh whiteboost / 设置开关）：0=关（原版）。
 * >0 时在灰阶 partial 表的驱动段与保持尾段之间插入 N 个"推向白"相位，
 * 只驱动变白像素（new==15），黑/中灰与白→白保持。借鉴 kiikoread main_white_waveform，
 * 加强白底残影清理。改灰阶驱动需真机光学验收。 */
int epd_wave_white_boost = 0;
static uint8_t s_partial_boost[40][256];
static int s_boost_frames = 32;

/* 尾部全零保持相数（最多 4 相），官方 partial32 尾部有 4 帧。 */
static int wave_trailing_holds(const uint8_t *tbl, int frames)
{
    int holds = 0;
    while (holds < 4 && holds < frames)
    {
        const uint8_t *row = tbl + (frames - 1 - holds) * 256;
        int empty = 1;
        for (int i = 0; i < 256; i++) if (row[i]) { empty = 0; break; }
        if (!empty) break;
        holds++;
    }
    return holds;
}

/* 灰阶差分表（可叠加推白增强 + 对角维护）：
 *   white_boost: 变白像素额外插入的推白相位数（原实验开关，0=关）
 *   diag_white: 15->15（白底保持）在驱动段末尾补的推白脉冲数
 *   diag_black: 0->0（黑字保持）在驱动段末尾补的推黑脉冲数
 * 对角维护只写不变白/黑像素；已变化像素仍走官方表脉冲，残影靠白底补白、黑字压黑清掉，
 * 且两者都不会产生整屏白闪或黑闪。 */
static const uint8_t *build_partial_gl16(int bucket, int white_boost, int diag_white, int diag_black,
                                      int diag_at)
{
    const uint8_t *src = &yzc085_wave_partial[bucket][0][0];
    const int holds = wave_trailing_holds(src, 32);
    const int drive = 32 - holds;
    if (white_boost < 0) white_boost = 0;
    if (white_boost > 8) white_boost = 8;
    if (diag_white < 0) diag_white = 0;
    /* 白底维护最多 16 帧（默认 6 帧 = 1 推黑 + 5 推白，见 epd_wave_paper_black）。
     * 以前这里误钳到 8，旧的 14 帧配置实际只跑了 4 推黑 + 4 推白，白底落不到
     * 纯白，上一页黑字变白后就比纸面更亮，形成“白字浮影”。 */
    if (diag_white > 16) diag_white = 16;
    if (diag_black < 0) diag_black = 0;
    if (diag_black > 8) diag_black = 8;
    int total = drive + white_boost + holds;
    if (total > 40) total = 40;
    memset(s_partial_boost, 0, (size_t)total * 256);
    memcpy(s_partial_boost, src, (size_t)drive * 256);
    memcpy(s_partial_boost[drive + white_boost], src + (size_t)drive * 256,
           (size_t)holds * 256);
    /* 对角维护脉冲的位置：diag_at < 0 放在驱动段末尾（默认）；
     * diag_at >= 0 从这一帧起连续放，和主驱动叠在同一段时间里。
     * 清屏时条带是错相的，维护脉冲放在末尾就会在主驱动之后又扫过一遍，
     * 看上去像翻了两次；挪到主驱动那一段就叠成一遍。 */
    /* Ripple wipe only: every real transition is driven 8 frames earlier (the first frames
     * of the official table are idle for a page turn, so this only removes waiting time).
     * Ink lands together with the paper cleaning
     * Otherwise the strokes first appeared bold and the gray edges landed several frames
     * later, which looked like a second, smaller wave following the first one. Transitions to
     * white and the diagonal maintenance keep their official timing. */
    if (diag_at >= 0)
    {
        for (int idx = 0; idx < 256; idx++)
        {
            const int oldv = idx / 16, newv = idx % 16;
            if (newv == oldv) continue;   /* every real transition, to white included */
            uint8_t col[40];
            for (int f = 0; f < total; f++) col[f] = s_partial_boost[f][idx];
            for (int f = 0; f < total; f++)
                s_partial_boost[f][idx] = (f + 8 < total) ? col[f + 8] : 0;
        }
    }
    const int base = (diag_at >= 0) ? diag_at : (drive - 1);
    const int step = (diag_at >= 0) ? 1 : -1;
    /* 白底维护推黑帧数：夹在推白之间，保证至少留一帧推白收尾。 */
    int balanced_black = (diag_at >= 0) ? epd_wave_paper_black : 0;
    if (balanced_black < 0) balanced_black = 0;
    if (balanced_black * 2 >= diag_white) balanced_black = (diag_white - 1) / 2;
    if (balanced_black < 0) balanced_black = 0;
    for (int i = 0; i < diag_white; i++)
    {
        const int f = base + step * i;
        if (f < 0 || f >= drive) break;
        uint8_t pulse = 2;
        if (diag_at >= 0)
        {
            if (epd_wave_paper_pattern == 0)
            {
                /* 旧行为：先连续推黑再推白，整屏会黑闪一下 */
                if (i < balanced_black) pulse = 1;
            }
            else if (epd_wave_paper_pattern == 1)
            {
                /* 交替：0 白、1 黑、2 白、3 黑… 末尾剩余帧全是推白。
                 * 纸面最多只暗一帧（约 30ms）就被下一帧推白拉回，肉眼几乎不闪。 */
                if ((i & 1) == 1 && (i >> 1) < balanced_black) pulse = 1;
            }
            /* pattern == 2：全部推白 */
        }
        s_partial_boost[f][15 * 16 + 15] = pulse;
    }
    for (int i = 0; i < diag_black; i++)
    {
        const int f = base + step * i;
        if (f < 0 || f >= drive) break;
        s_partial_boost[f][0 * 16 + 0] = 1;
    }
    for (int w = 0; w < white_boost; w++)
    {
        uint8_t *row = s_partial_boost[drive + w];
        for (int old = 0; old < 15; old++) row[old * 16 + 15] = 2;   /* 变白推白；白→白不驱动 */
    }
    s_boost_frames = total;
    return &s_partial_boost[0][0];
}

void epd_wave_set_white_boost(int n)
{
    if (n < 0) n = 0;
    if (n > 8) n = 8;
    epd_wave_white_boost = n;
}

static void epd_wave_fast_build_one(uint8_t tbl[12][256], int bw10)
{
    static const uint8_t a[16] = {7,6,6,5,5,5,4,4,4,3,3,3,2,2,1,0};
    static const uint8_t b[16] = {0,1,1,2,2,2,3,3,3,4,4,4,5,5,7,9};
    memset(tbl, 0, 12 * 256);   /* 脉冲数改小后重建，清掉旧脉冲残留 */
    for (int old_g = 0; old_g < 16; old_g++)
    for (int new_g = 0; new_g < 16; new_g++)
    {
        int idx = old_g * 16 + new_g;
        if (old_g == new_g)
        {
            /* 等白/等黑补维护脉冲（放在驱动段末尾，后面留 2 帧保持）：
             * 白底补白清残影、黑字压黑，不改变字重目标。 */
            if (bw10 && (old_g == 0 || old_g == 15))
                for (int f = 8; f < 10; f++) tbl[f][idx] = (old_g == 15) ? 2 : 1;
            continue;
        }
        int seq[12]; int win = 0;
        const int pure_bw = (old_g == 0 || old_g == 15) && (new_g == 0 || new_g == 15);
        if (bw10 && pure_bw)
        {
            int n = (new_g == 15) ? epd_wave_fast_white : epd_wave_fast_black;
            if (n < 1) n = 1;
            if (n > 12) n = 12;
            for (int i = 0; i < n; i++) seq[win++] = (new_g == 15) ? 2 : 1;
        }
        else if (new_g == 15)
        {
            int n  = 9 - b[old_g];
            int np = (n * 8 + 7) / 14;          /* round(n*4/7)，n>=2 故 >=1 */
            int k  = (b[old_g] * 8 + 7) / 14;   /* round(b*4/7) */
            if (k < 1) k = 1;                   /* 保证推黑平衡脉冲 */
            for (int i = 0; i < k; i++)      seq[win++] = 1;
            for (int i = 0; i < np + k; i++) seq[win++] = 2;
        }
        else
        {
            int n  = a[old_g] + b[new_g] - 7;
            int an = n < 0 ? -n : n;
            int np = (n == 0) ? 0 : (an * 8 + 7) / 14;
            if (np < 1 && n != 0) np = 1;
            if (np > 4) np = 4;
            if (n < 0) np = -np;
            int ap = (a[old_g] * 8 + 7) / 14;   /* round(a*4/7) */
            int bp = np + 4 - ap;               /* 反解尾白，保证净驱动=np */
            int k  = 4;
            if (bp < 0) { ap += bp; bp = 0; }
            if (ap == 0 && bp == 0) { ap = 1; k = 5; }  /* 15->0：补推白平衡 */
            for (int i = 0; i < ap; i++) seq[win++] = 2;
            for (int i = 0; i < k;  i++) seq[win++] = 1;
            for (int i = 0; i < bp; i++) seq[win++] = 2;
        }
        /* 驱动段前置，尾部留出 2 帧保持（默认 10 脉冲占 0..9，10..11 保持），
         * 避免扫描停在驱动相导致墨粒回弹、字发虚。 */
        int start = 0;
        for (int f = 0; f < win; f++)
            tbl[start + f][idx] = (uint8_t)seq[f];
    }
}

static void epd_wave_fast_build_bwq(void)
{
    /* 抗锯齿页面快翻用：旧像素可能是任意灰阶，新像素已量化成纯黑/纯白。
     * 不管旧灰阶在哪，都按官方 bw10 标定给足 10 个推黑或推白脉冲，
     * 先快速把整页推到纯黑白目标；停顿后再用官方 GL16 把灰阶字缘补回来。 */
    memset(yzc085_wave_fast_bwq, 0, sizeof(yzc085_wave_fast_bwq));
    for (int old_g = 0; old_g < 16; old_g++)
    for (int new_g = 0; new_g < 16; new_g++)
    {
        int idx = old_g * 16 + new_g;
        if (new_g != 0 && new_g != 15) continue;
        if (old_g == new_g)
        {
            if (old_g == 0 || old_g == 15)
                for (int f = 8; f < 10; f++) yzc085_wave_fast_bwq[f][idx] = (old_g == 15) ? 2 : 1;
            continue;   /* 已经是目标纯黑白：只补维护脉冲 */
        }
        const uint8_t pulse = (new_g == 15) ? 2 : 1;
        int n = (new_g == 15) ? epd_wave_fast_white : epd_wave_fast_black;
        if (n < 1) n = 1;
        if (n > 12) n = 12;
        for (int f = 0; f < n; f++) yzc085_wave_fast_bwq[f][idx] = pulse;
    }
    g_fast_wave_built |= 4;
}

/* 调整纯黑白快翻脉冲数并令相关表下次重建。默认 10/10 行为不变。 */
void epd_wave_set_fast_pulses(int black, int white)
{
    if (black < 1) black = 1;
    if (black > 12) black = 12;
    if (white < 1) white = 1;
    if (white > 12) white = 12;
    epd_wave_fast_black = black;
    epd_wave_fast_white = white;
    g_fast_wave_built &= ~2;   /* bw10 重建 */
    g_fast_wave_built &= ~4;   /* bwq 重建 */
}

static const uint8_t *epd_wave_fast_build(int which)   /* 1 = 旧压缩表；2 = bw10；3 = bwq */
{
    if (which == 3)
    {
        if (!(g_fast_wave_built & 4)) epd_wave_fast_build_bwq();
        return &yzc085_wave_fast_bwq[0][0];
    }
    if (which == 2)
    {
        if (!(g_fast_wave_built & 2))
        {
            epd_wave_fast_build_one(yzc085_wave_fast_bw10, 1);
            g_fast_wave_built |= 2;
        }
        return &yzc085_wave_fast_bw10[0][0];
    }
    if (!(g_fast_wave_built & 1))
    {
        epd_wave_fast_build_one(yzc085_wave_fast_bw, 0);
        g_fast_wave_built |= 1;
    }
    return &yzc085_wave_fast_bw[0][0];
}

static const uint8_t *p_current_wave_from = NULL;
static int g_use_fast_wave;

/* 自定义灰阶差分波形实验（msh wavecal，默认关）。从文件载入 32×256 的 partial
 * 波形（每字节 0/1/2 极性），覆盖官方 partial 表。只影响灰阶差分刷新，不动全刷/快翻。
 * 波形直接驱动面板，错误表可能加重残影甚至损伤面板，务必真机光学验收后再用。 */
static uint8_t s_wavecal[32][256];
static int s_wavecal_active = 0;

void epd_wave_set_fast(int on) { g_use_fast_wave = on; }

void epd_wave_table(void)
{
}

static int yzc085_pick_bucket(int temperature)
{
    for (int i = 0; i < 14; i++)
        if (temperature >= yzc085_temp_min[i] && temperature < yzc085_temp_max[i])
            return i;
    return 8;   /* 默认 24-27℃ */
}

int epd_wave_gl16_once;   /* 一次性 GL16 请求（tab 切换清灰阶残影） */
int epd_wave_first_frame = 0;   /* 本轮波形从第几帧开始送 */
int epd_wave_last_frame = 0;    /* 本轮波形送到第几帧为止（不含）= 最后一个有驱动的帧 + 1 */

/* 本轮画面里实际出现的「旧灰度→新灰度」过渡：256 bit，bit(o*16+n)。
 * 面板只执行这些过渡，帧范围必须按它们裁剪：
 *   - 某帧对所有出现的过渡都是 0（不驱动）时整帧跳过，电气上与整帧推送完全等价；
 *   - 只看“纯黑白过渡”是不够的：新帧纯黑白而旧帧残留灰阶时（翻页后的文字边缘），
 *     这些像素需要更早的驱动帧，按纯黑白裁剪会少驱动并留下残影。
 * 默认全 1（不裁剪），刷新前由 epd_display 填入本帧真实出现的过渡。 */
static uint32_t g_wave_trans[8] = {
    0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu,
    0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu,
};
static int g_wave_trim = 1;   /* 0 = 关闭帧裁剪，整表 32 帧照送（真机对照用） */

void epd_wave_set_transitions(const uint32_t *mask)
{
    if (g_wave_trim)
        memcpy(g_wave_trans, mask, sizeof(g_wave_trans));
    else
        memset(g_wave_trans, 0xFF, sizeof(g_wave_trans));
}

/* 按本轮出现的过渡找出帧范围 [first, last)：范围外的帧对它们全是 0，整帧跳过。 */
static void wave_frame_range(const uint8_t *tbl, int frames)
{
    int first = frames, last = -1;
    for (int f = 0; f < frames; f++)
    {
        const uint8_t *row = tbl + f * 256;
        int driven = 0;
        for (int w = 0; w < 8 && !driven; w++)
        {
            uint32_t present = g_wave_trans[w];
            while (present)
            {
                int bit = __builtin_ctz(present);
                present &= present - 1;
                if (row[w * 32 + bit]) { driven = 1; break; }
            }
        }
        if (driven)
        {
            if (first > f) first = f;
            last = f;
        }
    }
    int end = first;
    if (last >= 0)
    {
        end = last + 1 + epd_wave_trail_hold;
        if (end > frames) end = frames;
        if (end < first) end = first;
    }
    epd_wave_first_frame = first;
    epd_wave_last_frame = end;   /* 无驱动：空区间；有驱动：尾部保留 hold 帧 */
}

/* 快速刷新波形来源：
 * 0 = 官方 partial32 表（32 帧）
 * 1 = 旧 12 帧 4/7 压缩表（黑位欠驱动，仅真机对照用）
 * 2 = bw10：纯黑白过渡按官方脉冲标定给足驱动，纯黑白帧固定 10 帧（默认）
 * 用 msh `fastwave 0|1|2` 切换做对照。 */
int epd_wave_fast_source = 2;
int epd_wave_fast_once;   /* 1: 本次即使非极速模式也强制走快速波形 */

/* ---- 白场全刷表 ----
 * 官方 GC16 全刷表的对角项是「先推黑再推白」（白底会黑闪一下），白场全刷改成
 * 「先整屏推白，再按白→目标落位」：白底与浅灰界面只轻微泛白，不黑闪。
 * 推白帧数取 15，与官方差分表 0→15 的 14 个推白脉冲同量级，足够把最黑拉到白附近。 */
/* 预推白帧数：运行期可用 msh whfpre 调（0..15）。
 * 15 帧时白底在官方表之外再吃 15 个推白，合计约 22 推白 / 10 推黑，推白过量；
 * 白底会在几秒内回弹成一层细密灰底。缩到 4 帧后合计约 11 推白 / 10 推黑，
 * 既压掉旧画面，又接近官方表 7 推白 / 10 推黑的白平衡。 */
#define WF_PRE_MAX 15
#define WF_FULL_ROWS (WF_PRE_MAX + 32)
int epd_wave_white_full_pre = 4;
static uint8_t s_white_full[WF_FULL_ROWS][256];
static int s_white_full_bucket = -1;
static int s_white_full_pre = -1;

static const uint8_t *build_white_full(int bucket)
{
    int pre = epd_wave_white_full_pre;
    if (pre < 0) pre = 0;
    if (pre > WF_PRE_MAX) pre = WF_PRE_MAX;
    if (s_white_full_bucket == bucket && s_white_full_pre == pre) return &s_white_full[0][0];
    const uint8_t *src = &yzc085_wave_partial[bucket][0][0];
    memset(s_white_full, 0, sizeof(s_white_full));
    for (int f = 0; f < pre; f++)
        memset(s_white_full[f], 2, 256);   /* 推白：不管旧状态是什么 */
    for (int i = 0; i < 256; i++)
    {
        /* 落位段一律按「旧=白」取官方差分序列，并把每条过渡前面的空帧掐掉，
         * 让驱动紧跟在推白段之后开始：整屏已经推到白附近，序列本来就是按白起算的。 */
        const int idx = 15 * 16 + (i % 16);
        int first = 0;
        while (first < 32 && src[first * 256 + idx] == 0) first++;
        int last = 31;
        while (last >= 0 && src[last * 256 + idx] == 0) last--;
        for (int f = 0; f < 32; f++)
        {
            const int sf = f + first;
            s_white_full[pre + f][i] = (sf <= last) ? src[sf * 256 + idx] : 0;
        }
    }
    s_white_full_bucket = bucket;
    s_white_full_pre = pre;
    return &s_white_full[0][0];
}

/* 全刷黑位增强：官方整表之后补 N 帧「目标为黑」的推黑脉冲。
 * 实测这块屏 00~04 五级在照片上完全没有区别（暗端驱动不足），补推黑把黑位压实。
 * 0 = 关闭（回到官方整表）。运行期可用 msh epdfullblack 调。 */
/* Extra rows leave room for the dark-end shaping (2 + 8 + 10 frames) plus the
 * trailing hold frames, so the scan never stops in the middle of a driving frame. */
#define WF_FULL_EXTRA_MAX 40
int epd_wave_full_black = 2;
int epd_wave_full_darkspread = 1;
/* 尾部推黑补偿。
 *
 * 官方整表每条过渡都以"推白"脉冲收尾（目标越亮尾部的推白越多），落定状态由最后
 * 几帧决定。本机面板对推白比表假设的更敏感，于是驱动过程中间几帧灰阶是对的，
 * 最后被尾部推白拉浅——表现为"整幅偏浅、过渡时有几帧正常"。
 *
 * 这里在整表之后按目标级的暗度补推黑帧：目标越暗补得越多，纯白不补。
 * 运行期 msh tailblack 调，0 = 关闭。 */
int epd_wave_tail_black = 8;   /* default keeps the previously tuned 8 tail frames */
int epd_wave_tail_black_max = 8;
L2_NON_RET_BSS_SECT(epd_fullwave, ALIGN(4) static uint8_t s_full_black[32 + WF_FULL_EXTRA_MAX][256]);
static int s_full_black_bucket = -1;
static int s_full_black_n = -1;
static int s_full_black_spread = -1;
static int s_full_black_tail = -1;
static int s_full_black_frames = 32;

/* ---- 照片帧的暗端整形 ----
 * 照片灰阶标定是在全刷下量的，全刷表后面补了 epd_wave_full_black /
 * epd_wave_full_darkspread 这两段整形脉冲；照片本身却走 GL16 差分，差分表没有
 * 整形。两条路径面板响应并不一样：差分路径的 1~4 级明显比量出来的暗，于是
 * 抖动按标定选级会整幅偏暗，暗部也仍然糊在一起。
 * 这里给照片帧的差分表后面补上同样两段整形，让两条路径一致，标定才成立。
 * 整形只作用于「目标为 0」和「目标为 1~4」的像素，纯黑白界面不受影响。 */
#define WF_PHOTO_EXTRA_MAX 20
static int s_photo_shape_req = 0;   /* 照片/缩略图页绘制时置 1，波形选完即清 */
/* 默认关：整形脉冲只看目标级别、不看旧状态，差分路径里会把本该不动的像素也驱动
 * 一遍，真机上出现过封面和插图发黑。留开关做 A/B，确认无害再默认打开。 */
static int s_photo_shape_enable = 0;
L2_NON_RET_BSS_SECT(epd_photowave, ALIGN(4) static uint8_t s_photo_wave[32 + WF_PHOTO_EXTRA_MAX][256]);
static int s_photo_bucket = -1;
static int s_photo_n = -1;
static int s_photo_spread = -1;
static int s_photo_frames = 32;

void epd_wave_request_photo_shape(void) { s_photo_shape_req = 1; }

void epd_wave_set_photo_shape(int on) { s_photo_shape_enable = on ? 1 : 0; }
int epd_wave_get_photo_shape(void) { return s_photo_shape_enable; }

static const uint8_t *build_partial_photo(int bucket)
{
    int extra = epd_wave_full_black;
    int spread = epd_wave_full_darkspread;
    if (extra < 0) extra = 0;
    if (spread < 0) spread = 0;
    if (spread > 3) spread = 3;
    int total = extra + spread * 10;
    if (total <= 0)
    {
        s_photo_frames = 32;
        return &yzc085_wave_partial[bucket][0][0];
    }
    if (total > WF_PHOTO_EXTRA_MAX) { extra = WF_PHOTO_EXTRA_MAX; spread = 0; }
    if (s_photo_bucket == bucket && s_photo_n == extra && s_photo_spread == spread)
        return &s_photo_wave[0][0];
    memcpy(s_photo_wave, &yzc085_wave_partial[bucket][0][0], (size_t)32 * 256);
    memset(&s_photo_wave[32], 0, (size_t)WF_PHOTO_EXTRA_MAX * 256);
    int f = 32;
    for (int k = 0; k < extra; k++, f++)
        for (int i = 0; i < 256; i++)
            s_photo_wave[f][i] = ((i % 16) == 0) ? 1 : 0;   /* 只有目标为黑的像素推黑 */
    for (int lv = 1; lv <= 4; lv++)
        for (int k = 0; k < lv * spread; k++, f++)
            for (int old = 0; old < 16; old++)
                s_photo_wave[f][old * 16 + lv] = 2;          /* 1~4 级按级别推白 */
    s_photo_bucket = bucket;
    s_photo_n = extra;
    s_photo_spread = spread;
    /* Same as the full refresh: leave hold frames after the last driving frame. */
    int ptotal = f + epd_wave_trail_hold;
    if (ptotal > 32 + WF_PHOTO_EXTRA_MAX) ptotal = 32 + WF_PHOTO_EXTRA_MAX;
    s_photo_frames = ptotal;
    return &s_photo_wave[0][0];
}

static const uint8_t *build_full_black(int bucket, int extra, int spread)
{
    if (extra < 0) extra = 0;
    if (spread < 0) spread = 0;
    if (spread > 3) spread = 3;
    int total = extra + spread * 10;
    if (total <= 0)
    {
        s_full_black_frames = 32;
        return &yzc085_wave_full[bucket][0][0];
    }
    if (total > WF_FULL_EXTRA_MAX) { extra = WF_FULL_EXTRA_MAX; spread = 0; }
    if (s_full_black_bucket == bucket && s_full_black_n == extra &&
        s_full_black_spread == spread && s_full_black_tail == epd_wave_tail_black)
        return &s_full_black[0][0];
    memcpy(s_full_black, &yzc085_wave_full[bucket][0][0], (size_t)32 * 256);
    memset(&s_full_black[32], 0, (size_t)WF_FULL_EXTRA_MAX * 256);
    int f = 32;
    for (int k = 0; k < extra; k++, f++)
        for (int i = 0; i < 256; i++)
            /* Push black on the black targets and, at the same time, hold the white paper
             * actively white. Driving black pixels while their white neighbours sit idle leaves
             * a gray fringe around thin text strokes (reported as blurry text). In the official
             * table the paper is driven white together with the black, and that looks crisp. */
            /* Level 0 (solid black, i.e. text and image blacks) is left alone: the official
             * table already ends every transition to level 0 with a full black drive. Pushing
             * it further made thin text strokes look smeared after the full refresh. Only the
             * dark grays 1..4 get the extra push here. */
            s_full_black[f][i] = (((i % 16) >= 1) && ((i % 16) <= 4)) ? 1 : 0;
    /* 尾部推黑：目标越暗补得越多，把被尾部推白拉浅的落定状态压回去。
     * 只在整表有余量时生效，避免挤掉官方表的帧。 */
    {
        int room = WF_FULL_EXTRA_MAX - (f - 32);
        /* Honour the tailblack knob (it used to be ignored and the maximum was always used). */
        int want = epd_wave_tail_black > epd_wave_tail_black_max ? epd_wave_tail_black_max : epd_wave_tail_black;
        int budget = room < want ? room : want;
        for (int k = 0; budget > 0 && k < budget; k++, f++)
        {
            /* 第 k 帧只推"足够暗"的目标，且越靠后覆盖的级别越少：
             * 最暗的级别每一帧都被推，纯白（15）永远不被推。
             * 原来的写法把方向弄反了，最后一帧覆盖到 15，把白底也推成了灰。 */
            /* 起推点抬到第 3 级：插图页的文字笔画落在 1~3 级，只推 0 级救不到，
             * 字会发虚。1~3 级在面板上本来就分不开，并成一档没有损失。 */
            int limit = 3 + (budget - 1 - k) * 12 / budget;
            if (limit > 14) limit = 14;
            for (int i = 0; i < 256; i++)
            {
                int newv = i % 16;
                s_full_black[f][i] = (newv >= 1 && newv <= limit) ? 1 : 0;   /* 最黑一级不补推，见上 */
            }
        }
    }
    /* 暗灰往上拉：级别越高补得越多，1 级最接近黑、4 级最亮，暗端重新分层 */
    for (int lv = 1; lv <= 4; lv++)
        for (int k = 0; k < lv * spread; k++, f++)
            for (int old = 0; old < 16; old++)
                s_full_black[f][old * 16 + lv] = 2;   /* 推白 */
    s_full_black_bucket = bucket;
    s_full_black_n = extra;
    s_full_black_spread = spread;
    s_full_black_tail = epd_wave_tail_black;
    /* After the last driving frame, keep scanning a few empty frames before power down.
     * On pages with an illustration the dark-end shaping fills the table to its last row,
     * so the frame range trimmer had no room for hold frames and the scan stopped while
     * the panel was still being driven. The ink rebounds and thin text strokes turn grey.
     * The rows behind f are already zero. */
    /* Finish with the text drive. The shaping frames above only touch the illustration, so
     * thin black text sat idle for more than twenty scanned frames before power down and
     * came out smeared. Repeat the tail of the official sequence for solid black and solid
     * white (paper pushed white, text pushed black at the same time) as the last driving
     * frames, so text ends exactly like it does on a plain text page. */
    for (int k = 0; k < 12 && f < 32 + WF_FULL_EXTRA_MAX; k++, f++)
        for (int i = 0; i < 256; i++)
        {
            const int newv = i % 16;
            s_full_black[f][i] = (newv == 15) ? ((k < 11) ? 2 : 0) : ((newv == 0 && k >= 2) ? 1 : 0);
        }
    int hold_total = f + epd_wave_trail_hold;
    if (hold_total > 32 + WF_FULL_EXTRA_MAX) hold_total = 32 + WF_FULL_EXTRA_MAX;
    s_full_black_frames = hold_total;
    return &s_full_black[0][0];
}

static int epdfullblack_cmd(int argc, char **argv)
{
    if (argc >= 2)
    {
        int v = atoi(argv[1]);
        if (v < 0) v = 0;
        if (v > WF_FULL_EXTRA_MAX) v = WF_FULL_EXTRA_MAX;
        epd_wave_full_black = v;
    }
    rt_kprintf("[epdfullblack] extra black pulses on full refresh = %d\n", epd_wave_full_black);
    return 0;
}
MSH_CMD_EXPORT(epdfullblack_cmd, epdfullblack <0-12> - extra push-black frames on full refresh);

static int tailblack_cmd(int argc, char **argv)
{
    if (argc >= 2)
    {
        int v = atoi(argv[1]);
        if (v < 0) v = 0;
        if (v > WF_FULL_EXTRA_MAX) v = WF_FULL_EXTRA_MAX;
        epd_wave_tail_black = v;
    }
    rt_kprintf("[tailblack] tail push-black budget = %d\n", epd_wave_tail_black);

    return 0;
}
MSH_CMD_EXPORT(tailblack_cmd, tailblack <0-8> - tail push-black frames to counter light drift);
MSH_CMD_EXPORT_ALIAS(tailblack_cmd, tailblack, tail push-black frames to counter light drift);

static int epddarkspread_cmd(int argc, char **argv)
{
    if (argc >= 2)
    {
        int v = atoi(argv[1]);
        if (v < 0) v = 0;
        if (v > 3) v = 3;
        epd_wave_full_darkspread = v;
    }
    rt_kprintf("[epddarkspread] dark-level spread on full refresh = %d\n", epd_wave_full_darkspread);
    return 0;
}
MSH_CMD_EXPORT(epddarkspread_cmd, epddarkspread <0-3> - lift levels 1..4 so the dark end keeps detail);

static int epdphotoshape_cmd(int argc, char **argv)
{
    if (argc >= 2) epd_wave_set_photo_shape(atoi(argv[1]));
    rt_kprintf("[epdphotoshape] dark-end shaping on photo frames = %d (0=off)\n",
               epd_wave_get_photo_shape());
    return 0;
}
MSH_CMD_EXPORT(epdphotoshape_cmd, epdphotoshape 0|1 - dark-end shaping on photo frames);

uint32_t epd_wave_table_get_frames(int temperature, EpdDrawMode mode)
{
    int b = yzc085_pick_bucket(temperature);
    /* 白场全刷：前 epd_wave_white_full_pre 帧不管旧状态一律推白（把任何残影推到白），
     * 之后按官方差分表的「白→目标」序列落位。 */
    if (epd_wave_full_white)
    {
        p_current_wave_from = build_white_full(b);
        {
            int pre = epd_wave_white_full_pre;
            if (pre < 0) pre = 0;
            if (pre > WF_PRE_MAX) pre = WF_PRE_MAX;
            const int wf_frames = pre + 32;
            if (g_wave_trim) wave_frame_range(p_current_wave_from, wf_frames);
            else { epd_wave_first_frame = 0; epd_wave_last_frame = wf_frames; }
            return wf_frames;
        }
    }
    /* 水波纹：普通每页只走官方差分表（对角项为 0，未变化的纸面不驱动），
     * 清晰、无黑闪；周期到期的强清屏才叠加白底维护和黑字维护清残影。 */
    if (epd_wave_wipe_direct)
    {
        if (epd_wave_wipe_clean)
        {
            p_current_wave_from = build_partial_gl16(b, 0, epd_wave_wipe_white, epd_wave_wipe_black,
                                                      epd_wave_wipe_diag_at);
            int n = s_boost_frames;
            if (g_wave_trim) wave_frame_range(p_current_wave_from, n);
            else { epd_wave_first_frame = 0; epd_wave_last_frame = n; }
            return n;
        }
        p_current_wave_from = &yzc085_wave_partial[b][0][0];
        if (g_wave_trim) wave_frame_range(p_current_wave_from, 32);
        else { epd_wave_first_frame = 0; epd_wave_last_frame = 32; }
        return 32;
    }
    /* 普通翻页的清洁灰阶差分：官方差分 + 白底维护（默认 1 推黑+5 推白交替，净推白 +4）。
     * 每次翻页都把白底重新落位，避免上一页黑字的白色痕迹和背景发灰。 */
    if (epd_wave_gl16_clean)
    {
        p_current_wave_from = build_partial_gl16(b, 0, epd_wave_wipe_white, epd_wave_wipe_black,
                                                 epd_wave_wipe_diag_at);
        int n = s_boost_frames;
        if (g_wave_trim) wave_frame_range(p_current_wave_from, n);
        else { epd_wave_first_frame = 0; epd_wave_last_frame = n; }
        return n;
    }
    /* 快速局刷：极速模式，或单次显式请求（灰阶翻页先快翻再润色） */
    if ((g_use_fast_wave || epd_wave_fast_once) && mode != EPD_DRAW_MODE_FULL &&
        !epd_wave_gl16_once && epd_wave_fast_source != 0)
    {
        p_current_wave_from = epd_wave_fast_build(epd_wave_fast_bw_quant ? 3 : epd_wave_fast_source);
        if (g_wave_trim) wave_frame_range(p_current_wave_from, 12);
        else { epd_wave_first_frame = 0; epd_wave_last_frame = 12; }
        return 12;
    }
    int n = 32;
    if (EPD_DRAW_MODE_FULL == mode)
    {
        /* 全刷黑位增强：官方整表之后补 N 帧「目标为黑」的推黑脉冲。
         * 实测这块屏 00~04 五级在照片上完全没有区别（暗端驱动不足），
         * 补推黑把黑位压实，暗端几级才拉得开。运行期可用 msh epdfullblack 调。 */
        p_current_wave_from = build_full_black(b, epd_wave_full_black, epd_wave_full_darkspread);
        n = s_full_black_frames;
    }
    else if (s_photo_shape_req && s_photo_shape_enable)
    {
        /* 照片/缩略图帧：差分表后面补暗端整形，和标定时用的全刷路径保持一致 */
        p_current_wave_from = build_partial_photo(b);
        n = s_photo_frames;
    }
    else if (s_wavecal_active)
    {
        p_current_wave_from = &s_wavecal[0][0];
        n = 32;
    }
    else if (epd_wave_white_boost > 0 || epd_wave_maint_white > 0 || epd_wave_maint_black > 0)
    {
        p_current_wave_from = build_partial_gl16(b, epd_wave_white_boost,
                                                  epd_wave_maint_white, epd_wave_maint_black, -1);
        n = s_boost_frames;
    }
    else
        p_current_wave_from = &yzc085_wave_partial[b][0][0];
    if (g_wave_trim) wave_frame_range(p_current_wave_from, n);
    else { epd_wave_first_frame = 0; epd_wave_last_frame = n; }
    s_photo_shape_req = 0;   /* 只作用于这一帧 */
    return n;
}

/* 每次切换条带（水波纹每步、每帧）都要调用：放内部 RAM（L1）执行，避免 Flash XIP 取指。 */
L1_RET_CODE_SECT(epd_codes, void epd_wave_table_fill_lut(uint32_t *p_epic_lut, uint32_t frame_num))
{
    const uint8_t *p_frame_wave = p_current_wave_from + (frame_num * 256);
    for (uint16_t i = 0; i < 256; i++)
        p_epic_lut[i] = p_frame_wave[i] << 3;
}

/* msh: fastwave <0|1|2> — 0=官方partial32(32帧) 1=旧12帧压缩表 2=bw10纯黑白10帧(默认) */
static int fastwave_cmd(int argc, char **argv)
{
    if (argc >= 2)
    {
        int v = argv[1][0] - '0';
        if (v >= 0 && v <= 2) epd_wave_fast_source = v;
    }
    rt_kprintf("fastwave source=%d (%s)\n", epd_wave_fast_source,
               epd_wave_fast_source == 2 ? "bw10" :
               (epd_wave_fast_source == 1 ? "legacy-12f-compressed" : "official-partial32"));
    return 0;
}
MSH_CMD_EXPORT(fastwave_cmd, fastwave 0=official partial 1=legacy fast12 2=bw10);

/* msh: fastpulse <黑> <白> — 纯黑白快翻脉冲数对照（默认 10/10，官方黑 10 白 15）。
 * 减黑脉冲可减帧提速，但欠驱动会生残影；务必配合 ghosttest 在真机验收。 */
static int fastpulse_cmd(int argc, char **argv)
{
    if (argc >= 3)
        epd_wave_set_fast_pulses(atoi(argv[1]), atoi(argv[2]));
    rt_kprintf("fastpulse black=%d white=%d (official black=10 white=15; default 10/10)\n",
               epd_wave_fast_black, epd_wave_fast_white);
    return 0;
}
MSH_CMD_EXPORT(fastpulse_cmd, fastpulse black white - BW fast pulse counts for A/B test);

/* msh: whiteboost <0..8> — 灰阶差分表插入的推白相位数（0=关）。加强白底残影清理，需真机验收。 */
static int whiteboost_cmd(int argc, char **argv)
{
    if (argc >= 2)
        epd_wave_set_white_boost(atoi(argv[1]));
    rt_kprintf("whiteboost = %d (0=off; inserts N white-push phases into gray partial)\n",
               epd_wave_white_boost);
    return 0;
}
MSH_CMD_EXPORT(whiteboost_cmd, whiteboost 0..8 - directional white-push phases for gray partial);

/* msh: wavetrim <0|1> — 0=整表照送（32帧） 1=按本帧出现的过渡裁掉首尾零驱动帧 */
static int wavetrim_cmd(int argc, char **argv)
{
    if (argc >= 2)
        g_wave_trim = (argv[1][0] == '1') ? 1 : 0;
    rt_kprintf("wavetrim = %d (%s)\n", g_wave_trim,
               g_wave_trim ? "trim leading/trailing idle frames" : "send all frames");
    return 0;
}
MSH_CMD_EXPORT(wavetrim_cmd, wavetrim 0=all frames 1=trim idle frames);

/* msh: wavecal load [path] | reset — 载入自定义 32×256 灰阶差分波形（实验，默认关）。
 * 文件格式 'WC32' + 8192 字节，每字节是极性 0/1/2（fill_lut 时 <<3）。
 * 仅覆盖灰阶差分表；全刷与纯黑白快翻不受影响。reset 恢复官方表。 */
static int wavecal_cmd(int argc, char **argv)
{
    if (argc >= 2 && strcmp(argv[1], "reset") == 0)
    {
        s_wavecal_active = 0;
        rt_kprintf("wavecal: reset to official partial waveform\n");
        return 0;
    }
    if (argc >= 2 && strcmp(argv[1], "load") == 0)
    {
        const char *path = (argc >= 3) ? argv[2] : "/wave.cal";
        int fd = open(path, O_RDONLY);
        if (fd < 0) { rt_kprintf("wavecal: open %s failed\n", path); return 0; }
        uint8_t magic[4];
        int hn = read(fd, magic, 4);
        if (hn != 4 || magic[0] != 'W' || magic[1] != 'C' || magic[2] != '3' || magic[3] != '2')
        {
            close(fd);
            rt_kprintf("wavecal: %s bad magic (need 'WC32' + 8192 bytes)\n", path);
            return 0;
        }
        int off = 0;
        while (off < (int)sizeof(s_wavecal))
        {
            int got = read(fd, s_wavecal + off, sizeof(s_wavecal) - off);
            if (got <= 0) break;
            off += got;
        }
        close(fd);
        if (off != (int)sizeof(s_wavecal))
        {
            rt_kprintf("wavecal: %s read %d, need 8192\n", path, off);
            return 0;
        }
        for (int i = 0; i < (int)sizeof(s_wavecal); i++)
        {
            if (s_wavecal[i] > 2)
            {
                rt_kprintf("wavecal: byte %d = %d > 2 (polarity must be 0/1/2)\n", i, s_wavecal[i]);
                return 0;
            }
        }
        s_wavecal_active = 1;
        rt_kprintf("wavecal: loaded %s (32x256 partial). EXPERIMENTAL - verify on panel.\n", path);
        return 0;
    }
    rt_kprintf("wavecal: active=%d\n", s_wavecal_active);
    rt_kprintf("usage: wavecal load [path=/wave.cal] | wavecal reset\n");
    return 0;
}
MSH_CMD_EXPORT(wavecal_cmd, wavecal load [path]|reset - experimental custom gray partial waveform);

#else /* EPD_WAVEFORM_USE_BIN */

#include "mem_map.h"
#include "epd_waveform_bin_reader.h"
#include "drv_flash.h"
#ifndef CUSTOM_EPD_WAVE_TABLE_START_ADDR
#error "CUSTOM_EPD_WAVE_TABLE_START_ADDR is not defined!!!"
#endif
void epd_wave_table(void)
{
    static uint8_t initialized = 0;

    if(0 == initialized)
    {
        int ret = waveform_bin_reader_init(CUSTOM_EPD_WAVE_TABLE_SIZE);

        if(ret != 0)
        {
            rt_kprintf("Failed to initialize custom EPD wave table reader! err=%d\n", ret);
        }
        else
        {
            initialized = 1;
        }
    }
}

uint32_t epd_wave_table_get_frames(int temperature, EpdDrawMode mode)
{
    uint32_t frames;

    //Convert EpdDrawMode to WAVE_TABLE_MODE_T
    WAVE_TABLE_MODE_T wave_table_mode;
    switch(mode) {
        case EPD_DRAW_MODE_FULL:
            wave_table_mode = WAVE_MODE_FULL;
            break;
        case EPD_DRAW_MODE_PARTIAL:
            wave_table_mode = WAVE_MODE_PARTIAL;
            break;
        default:
            rt_kprintf("Unknown EPD draw mode: %d, use WAVE_MODE_FULL mode\n", mode);
            wave_table_mode = WAVE_MODE_FULL;
            break;
    }

    frames = waveform_bin_reader_get_frames(temperature, wave_table_mode);
    return frames;
}

void epd_wave_table_fill_lut(uint32_t *p_epic_lut, uint32_t frame_num)
{
    waveform_bin_reader_fill_lut(p_epic_lut, frame_num);
}

int waveform_bin_reader_read_data(uint32_t offset, uint8_t *buf, uint32_t size)
{
    int read_size = 0;
    #ifdef BSP_USING_SPI_NAND
        read_size = rt_nand_read(CUSTOM_EPD_WAVE_TABLE_START_ADDR + offset,buf,size);
    #else
        read_size = rt_flash_read(CUSTOM_EPD_WAVE_TABLE_START_ADDR + offset,buf,size);
    #endif

    if (read_size != size) {
        rt_kprintf("Failed to read data at offset 0x%08X, expected %d bytes, got %zu bytes\n", offset, size, read_size);
        return -1;
    }

    return read_size;
}
void *waveform_bin_reader_malloc(size_t size)
{
    return rt_malloc(size);
}

void waveform_bin_reader_free(void *ptr)
{
    rt_free(ptr);
}

#endif /*EPD_WAVEFORM_USE_BIN*/

/* msh: epdmaint <gl_白> <gl_黑> [<wipe_白> <wipe_黑> [<hold>]]
 * 调灰阶差分/水波纹清屏的对角维护脉冲与尾部保持帧（真机 A/B 用）。
 * gl 默认 0/2，wipe 默认 6/3（白底 1 推黑+5 推白），hold 默认 3；均为 0 时关闭对应维护。 */
static int epdmaint_cmd(int argc, char **argv)
{
    if (argc >= 3)
    {
        int w = atoi(argv[1]), b = atoi(argv[2]);
        if (w < 0) w = 0;
        if (w > 8) w = 8;
        if (b < 0) b = 0;
        if (b > 8) b = 8;
        epd_wave_maint_white = w;
        epd_wave_maint_black = b;
    }
    if (argc >= 5)
    {
        int w = atoi(argv[3]), b = atoi(argv[4]);
        if (w < 0) w = 0;
        if (w > 16) w = 16;
        if (b < 0) b = 0;
        if (b > 8) b = 8;
        epd_wave_wipe_white = w;
        epd_wave_wipe_black = b;
    }
    if (argc >= 6)
    {
        int h = atoi(argv[5]);
        if (h < 0) h = 0;
        if (h > 4) h = 4;
        epd_wave_trail_hold = h;
    }
    if (argc >= 7) epd_wave_wipe_diag_at = atoi(argv[6]);
    rt_kprintf("epdmaint gl=%d/%d wipe=%d/%d hold=%d diag_at=%d\n",
               epd_wave_maint_white, epd_wave_maint_black,
               epd_wave_wipe_white, epd_wave_wipe_black, epd_wave_trail_hold,
               epd_wave_wipe_diag_at);
    return 0;
}
MSH_CMD_EXPORT(epdmaint_cmd, epdmaint gl_w gl_b [wipe_w wipe_b [hold [diag_at]]] - wave maintenance tuning);

/* msh: epdpaper <pattern> [black] [frames] — 白底维护脉冲排法/推黑帧数/总帧数 */
static int epdpaper_cmd(int argc, char **argv)
{
    if (argc >= 2 && argv[1][0] >= '0' && argv[1][0] <= '2')
        epd_wave_paper_pattern = argv[1][0] - '0';
    if (argc >= 3)
    {
        int b = atoi(argv[2]);
        if (b < 0) b = 0;
        if (b > 8) b = 8;
        epd_wave_paper_black = b;
    }
    if (argc >= 4)
    {
        int w = atoi(argv[3]);
        if (w < 2) w = 2;
        if (w > 16) w = 16;
        epd_wave_wipe_white = w;
    }
    rt_kprintf("epdpaper pattern=%d black=%d frames=%d (white=%d)\n",
               epd_wave_paper_pattern, epd_wave_paper_black, epd_wave_wipe_white,
               epd_wave_wipe_white - epd_wave_paper_black);
    return 0;
}
MSH_CMD_EXPORT(epdpaper_cmd, epdpaper [pattern] [black] [frames] - white-paper maintenance tuning);

/* msh: whfpre <0..15> — 白场全刷预推白帧数（默认 4）。越大旧画面压得越白，但白底回弹发灰风险越高。 */
static int whfpre_cmd(int argc, char **argv)
{
    if (argc >= 2)
    {
        int v = atoi(argv[1]);
        if (v < 0) v = 0;
        if (v > WF_PRE_MAX) v = WF_PRE_MAX;
        epd_wave_white_full_pre = v;
    }
    rt_kprintf("white_full pre frames=%d (paper drive %dW/%dB)\n",
               epd_wave_white_full_pre, epd_wave_white_full_pre + 7, 10);
    return 0;
}
MSH_CMD_EXPORT(whfpre_cmd, whfpre [0-15] - white full pre-push white frames);

uint16_t epd_get_vcom_voltage(void)
{
#if defined(LCD_USING_EPD_R7D005)
    return 2100;
#else
    return 1050;
#endif
}


const EPD_TimingConfig *epd_get_timing_config(void)
{
    /* 行时序改成运行期可调（msh epdline）：官方 OPM060DA 同分辨率面板用的是
     * LSL=1 / LBL=4 / LEL=9，本机原来写的是 0 / 0 / 1，行前导少了几拍，
     * 数据会整体晚落到可见区之外，屏幕最上边留一条不驱动（发白）的边。 */
    static EPD_TimingConfig timing_config = {
        .sclk_freq = 24,
#ifdef LCD_USING_EPD_R7D005
        .SDMODE = 1,
#else
        .SDMODE = 0,
#endif
        .LSL = 0,
        .LBL = 0,
        .LDL = LCD_HOR_RES_MAX/4,
        .LEL = 1,

        .fclk_freq = 83,
        .FSL = 1,
        .FBL = 3,
        .FDL = LCD_VER_RES_MAX,
        .FEL = 5,
    };

    return &timing_config;
}

/* msh: epdline [lsl lbl lel] —— 行时序现场调，用来对齐面板可见区。
 * 屏幕最上边留白边就是行前导不够：加大 lbl 数据会整体上移。
 * 改完下一次刷新生效；不带参数打印当前值。 */
static int epdline_cmd(int argc, char **argv)
{
    EPD_TimingConfig *c = (EPD_TimingConfig *)epd_get_timing_config();
    if (argc >= 4)
    {
        int lsl = atoi(argv[1]), lbl = atoi(argv[2]), lel = atoi(argv[3]);
        if (lsl < 0) lsl = 0;
        if (lsl > 16) lsl = 16;
        if (lbl < 0) lbl = 0;
        if (lbl > 64) lbl = 64;
        if (lel < 0) lel = 0;
        if (lel > 64) lel = 64;
        c->LSL = (uint32_t)lsl;
        c->LBL = (uint32_t)lbl;
        c->LEL = (uint32_t)lel;
    }
    rt_kprintf("[epdline] LSL=%u LBL=%u LDL=%u LEL=%u\n",
               (unsigned)c->LSL, (unsigned)c->LBL, (unsigned)c->LDL, (unsigned)c->LEL);
    return 0;
}
MSH_CMD_EXPORT(epdline_cmd, epdline [lsl lbl lel] - tune EPD line timing to align visible area);

#endif /*LCD_USING_OPM060D*/
