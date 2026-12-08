/* ink_version.h —— 固件标识
 * 版本号同时进 OTA 清单与 NVM，升级前后不一致会被 bootloader 拒绝。
 */
#ifndef INK601_INK_VERSION_H
#define INK601_INK_VERSION_H

#define INK_FW_CODE "INK601"
#define INK_FW_NAME_CN "墨芯"
#define INK_FW_VERSION_MAJOR 1
#define INK_FW_VERSION_MINOR 0
#define INK_FW_VERSION_PATCH 0
#define INK_FW_VERSION_HEX \
    ((INK_FW_VERSION_MAJOR << 16) | (INK_FW_VERSION_MINOR << 8) | INK_FW_VERSION_PATCH)

#define INK_STR_HELPER(x) #x
#define INK_STR(x) INK_STR_HELPER(x)

#define INK_FW_VERSION_STR \
    INK_STR(INK_FW_VERSION_MAJOR) "." INK_STR(INK_FW_VERSION_MINOR) "." INK_STR(INK_FW_VERSION_PATCH)

/* 目标板名，写进启动日志与 OTA 清单的 target 字段。 */
#define INK_FW_TARGET "bc_601"

/* 数据格式版本：.inkmeta / TLV / INKP 的格式演进都靠它做兼容判断。 */
#define INK_FMT_VERSION 1u

#endif /* INK601_INK_VERSION_H */
