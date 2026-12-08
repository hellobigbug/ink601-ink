/* ink_app_lockscreen.h —— 锁屏 = 内容展示面（ADR-19）
 *
 * 锁屏不是「黑屏 + 时间」，而是把书的内容与封面做成可分享的视觉卡片。
 * 锁屏**保留画面**，唤醒后回到锁屏前的使用状态（无密码时）。
 *
 * 透明书封的白底处理是本文件里唯一有算法含量的部分，做成可单测的纯函数：
 * 主机侧用合成位图就能钉住「只去掉与画布边缘相连的白色」这条规则。
 */
#ifndef INK601_APP_INK_APP_LOCKSCREEN_H
#define INK601_APP_INK_APP_LOCKSCREEN_H

#include "ink601/ink_types.h"
#include "ink601/ink_config.h"
#include "ink601/svc/ink_svc_fs.h"

/* 壁纸引用：NVM 里的权威形态（6 B）。 */
typedef struct {
    uint16_t index;    /* user/pictures 按文件名字节序排序后的序号 */
    uint32_t name_crc; /* 该项文件名的 CRC32，防序号漂移 */
} ink_lockscreen_wallpaper_ref_t;

typedef enum {
    INK_STANDBY_TICKET = 0,         /* 阅读票根：书封 + 书名 + 章节 + 进度 + 时间 */
    INK_STANDBY_HALFTONE,           /* 复古波点：封面转点阵/半调纹理 */
    INK_STANDBY_RINGS,              /* 水波环纹：封面转同心环纹 */
    INK_STANDBY_TRANSPARENT_COVER,  /* 透明书封：PNG 叠加在锁屏前的当前页面上 */
    INK_STANDBY_COLLAGE,            /* 书架拼贴：多本封面拼贴 */
    INK_STANDBY_WALLPAPER,          /* 自选壁纸：user/pictures/ 下的用户图片 */
    INK_STANDBY_STYLE_COUNT
} ink_standby_style_t;

typedef struct {
    ink_standby_style_t style;
    /* 运行期解析出的壁纸文件名（相对 INK_DIR_PICTURES）。
     * 它是**派生镜像**，不是 NVM 里的存储形态：NVM 只存 6 B 的
     * 「序号 + 文件名 CRC32」（ink_lockscreen_wallpaper_ref_t），
     * 因为 KV 单值上限 32 B 装不下 "user/pictures/" + 文件名。
     * 透明书封与自选壁纸共用同一个 user/pictures 条目，因此也共用这一个引用。 */
    char wallpaper[INK_LOCKSCREEN_WALLPAPER_MAX];
    /* NVM 里的权威引用。wallpaper 为空而 ref 有效时，
     * 说明上次解析失败（目录被改过），下次解析会重新列举目录并核对 CRC。 */
    ink_lockscreen_wallpaper_ref_t ref;
} ink_lockscreen_cfg_t;

void ink_lockscreen_default(ink_lockscreen_cfg_t *c);

/* 纯函数：样式名 / 合法性 / 吸附。NVM 里的野值不能变成「未知样式」。 */
const char *ink_standby_style_name(ink_standby_style_t s);
bool ink_standby_style_valid(uint8_t raw);
ink_standby_style_t ink_standby_style_snap(uint8_t raw);

/* 纯函数：装饰手法白名单。只有票根用邮票齿孔与虚线（ADR-11），
 * 其他样式一律不用 —— 齿孔与虚线在 16 灰阶上很抢眼，到处用会变成噪音。 */
bool ink_standby_uses_ticket_deco(ink_standby_style_t s);
/* 纯函数：透明书封样式才需要做白底处理。 */
bool ink_standby_needs_knockout(ink_standby_style_t s);

/* ---- 壁纸引用（序号 + 文件名 CRC32），全部是纯函数 ----
 *
 * NVM 里不存路径：KV 单值上限 32 B，而 "user/pictures/" 前缀就占 14 B。
 * 引用形态让 NVM 格式与文件系统布局解耦，代价是解析必须重新列举目录。
 * 序号按**文件名字节序**排序后计数，这样主机内存表（槽位序）与目标 FatFs
 * （目录项序）给出的序号一致，不依赖枚举顺序。 */
void ink_lockscreen_wallpaper_ref_none(ink_lockscreen_wallpaper_ref_t *r);
bool ink_lockscreen_wallpaper_ref_is_none(const ink_lockscreen_wallpaper_ref_t *r);
/* 6 B 线上格式 ↔ 引用。len 不足 6 返回 INK_ERR_RANGE。 */
ink_err_t ink_lockscreen_wallpaper_ref_encode(const ink_lockscreen_wallpaper_ref_t *r, uint8_t *out,
                                              uint16_t cap, uint16_t *out_len);
ink_err_t ink_lockscreen_wallpaper_ref_decode(const uint8_t *buf, uint16_t len,
                                              ink_lockscreen_wallpaper_ref_t *out);

/* 纯函数：把目录项按文件名字节序排序（插入排序）。 */
void ink_lockscreen_sort_entries(ink_stat_t *items, uint16_t n);
/* 纯函数：在已排序的目录项里按名字求序号；找不到返回 INK_ERR_NOT_FOUND。 */
ink_err_t ink_lockscreen_index_of_name(const ink_stat_t *sorted, uint16_t n, const char *name,
                                       uint16_t *out_index);
/* 纯函数：按引用取文件名并核对 CRC32；序号越界 / CRC 不符都返回 INK_ERR_NOT_FOUND
 * —— 「序号指到别的图」必须被当成没选壁纸，绝不能猜一张出来。 */
ink_err_t ink_lockscreen_pick_by_ref(const ink_stat_t *sorted, uint16_t n,
                                     const ink_lockscreen_wallpaper_ref_t *ref, char *out,
                                     size_t cap);

/* 落盘/解析：列举 INK_DIR_PICTURES 后调用上面两个纯函数。 */
ink_err_t ink_lockscreen_wallpaper_ref_make(const char *name,
                                            ink_lockscreen_wallpaper_ref_t *out);
ink_err_t ink_lockscreen_wallpaper_resolve(const ink_lockscreen_wallpaper_ref_t *ref, char *out,
                                           size_t cap);

/* 纯函数：壁纸完整路径（INK_DIR_PICTURES + 文件名）。
 * 文件名不安全（含 .. / 绝对路径）时返回 INK_ERR_PATH。
 * wallpaper 为空但 ref 有效时走目录解析；两者都没有返回 INK_ERR_EMPTY。 */
ink_err_t ink_lockscreen_wallpaper_path(const ink_lockscreen_cfg_t *c, char *out, size_t cap);

ink_err_t ink_lockscreen_load(ink_lockscreen_cfg_t *c);
ink_err_t ink_lockscreen_save(const ink_lockscreen_cfg_t *c);

/* ---- 透明书封白底处理（纯函数，主机侧用合成位图测试） ----
 *
 * 输入是 RGBA8888（4 B/px，行优先）。规则：
 *   1. has_alpha == true  → **一个字节都不改**，直接返回：已有 alpha 用原透明度；
 *   2. has_alpha == false → 从画布四条边上的「不透明白色」像素出发做 4 邻域泛洪，
 *      把连通的白色像素 alpha 置 0；**封闭图案内部的白色保留**。
 *
 * 为什么只去边缘连通的白色：图案内部的白（眼白、留白、纸张纹理）是画面的一部分，
 * 一刀切掉会把图案挖成筛子；而与画布边缘相连的白才是「PNG 的底」。
 *
 * visited / stack 由调用方提供，长度都必须 >= w*h：
 *   visited —— 每像素一个标记字节；stack —— 每个元素一个像素下标（uint32）。 */
#define INK_PNG_KNOCKOUT_WORK_PX(w, h) ((size_t)(w) * (size_t)(h))

ink_err_t ink_png_knockout_white_edge(uint8_t *rgba, int16_t w, int16_t h,
                                      uint8_t white_thresh, bool has_alpha, uint8_t *visited,
                                      uint32_t *stack);

#endif /* INK601_APP_INK_APP_LOCKSCREEN_H */
