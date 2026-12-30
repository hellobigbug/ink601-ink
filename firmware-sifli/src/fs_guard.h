#ifndef FS_GUARD_H
#define FS_GUARD_H

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 写入内部根分区前先问一句空间够不够。
 * 根分区只有约 3 MB，写满之后 FAT 写入会触发断言，整机会崩。
 * 查不到剩余空间时按“不够”处理，宁可少写一个缓存文件，也不能把分区写满。
 * need 是这次要写的字节数，reserve 是写完之后还要给别的文件留的余量。 */
bool fs_guard_room(size_t need, size_t reserve);

/* 同上，但量指定挂载点。/cache 是独立的 32 MB 卷，TF 卡是 /sdcard，
 * 写哪个卷就必须量哪个卷，否则守卫形同虚设。 */
bool fs_guard_room_at(const char *mount, size_t need, size_t reserve);

/* 原子写小文件（配置用）：先把完整内容写到 path.tmp 并确认写满、关闭成功，
 * 再把旧文件改名为 path.bak、把 tmp 改名为 path，最后删 bak。
 * 任一步失败都保留/恢复旧文件，不会出现“旧配置已被截断、新配置只写一半”。
 * 断电恰好落在两次改名之间时 path 可能缺失、bak 还在，配置加载方应回退读 bak。
 * 调用方仍要先用 fs_guard_room 确认空间（tmp 与旧文件会短暂并存）。 */
bool fs_atomic_write(const char *path, const void *buf, size_t len);

#ifdef __cplusplus
}
#endif

#endif /* FS_GUARD_H */
