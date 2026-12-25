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

#ifdef __cplusplus
}
#endif

#endif /* FS_GUARD_H */
