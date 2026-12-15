#ifndef FLASH_FS_H
#define FLASH_FS_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FLASH_FS_NAME_MAX   64U
#define FLASH_FS_PATH_MAX   96U
#define FLASH_FS_KV_KEY_MAX 40U
#define FLASH_FS_KV_VAL_MAX 512U

typedef struct
{
    bool     mounted;
    uint32_t block_size;
    uint32_t total_blocks;
    uint32_t used_blocks;
    uint32_t free_blocks;
    uint32_t total_kb;
    uint32_t used_kb;
    uint32_t free_kb;
    uint32_t read_ops;
    uint32_t prog_ops;
    uint32_t erase_ops;
} FlashFS_Stats_t;

typedef struct
{
    char     name[FLASH_FS_NAME_MAX];
    uint32_t size;
    bool     is_dir;
} FlashFS_Entry_t;

typedef struct
{
    bool     passed;
    uint32_t elapsed_ms;
    uint32_t write_ms;
    uint32_t read_ms;
    uint32_t crc_expected;
    uint32_t crc_actual;
    char     detail[96];
} FlashFS_TestReport_t;

/* Lifecycle & SPI1 flash bus serialization */
bool FlashFS_Init(void);
bool FlashFS_IsMounted(void);
bool FlashFS_Mount(void);
void FlashFS_Unmount(void);
bool FlashFS_Format(void);
bool FlashFS_GetStats(FlashFS_Stats_t *out);
void FlashFS_LockBus(void);
void FlashFS_UnlockBus(void);

/* Filesystem operations (leading '/' is optional) */
int32_t FlashFS_ListDir(const char *path, FlashFS_Entry_t *entries, uint32_t max_entries);
int32_t FlashFS_ReadFile(const char *path, void *buf, uint32_t max_len);
int32_t FlashFS_WriteFile(const char *path, const void *buf, uint32_t len);
bool    FlashFS_Mkdir(const char *path);
bool    FlashFS_Remove(const char *path);
bool    FlashFS_Rename(const char *old_path, const char *new_path);
bool    FlashFS_Stat(const char *path, uint32_t *out_size, bool *out_is_dir);

/* Power-safe Key-Value store (backed by /kv/<key> with atomic rename) */
bool    FlashFS_KvSet(const char *key, const void *val, uint32_t len);
int32_t FlashFS_KvGet(const char *key, void *buf, uint32_t max_len);
bool    FlashFS_KvSetStr(const char *key, const char *val);
bool    FlashFS_KvGetStr(const char *key, char *buf, uint32_t buf_size);
bool    FlashFS_KvDel(const char *key);
int32_t FlashFS_KvList(FlashFS_Entry_t *entries, uint32_t max_entries);

/* VFS bridge between FatFs SD card and W25Q128 LittleFS */
int32_t FlashFS_CopyFromSD(const char *sd_path, const char *flash_path);
int32_t FlashFS_CopyToSD(const char *flash_path, const char *sd_path);

/* Pinned Games & Assets Library (/games/<app>.bin, .c, .bmp, and /games/<app>/ assets) */
bool    FlashFS_IsGamePinned(const char *filename);
bool    FlashFS_PinGameFromSD(const char *filename, uint32_t *out_total_bytes);
bool    FlashFS_UnpinGame(const char *filename);
int32_t FlashFS_ListPinnedGames(FlashFS_Entry_t *entries, uint32_t max_entries);

/* End-to-end hardware persistence self-test (write, remount, CRC verify, KV, cleanup) */
bool FlashFS_RunSelfTest(FlashFS_TestReport_t *report);

#ifdef __cplusplus
}
#endif

#endif /* FLASH_FS_H */
