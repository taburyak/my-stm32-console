#include "flash_fs.h"
#include "board_config.h"
#include "cmsis_os2.h"
#include "ff.h"
#include "lfs.h"
#include "main.h"
#include "sdcard_fatfs.h"
#include "status_led.h"
#include "w25qxx.h"
#include <stdio.h>
#include <string.h>

/* Guarantee strict separation between the 15 MB LittleFS volume and 1 MB SDK Flash window */
_Static_assert((BOARD_FLASH_LFS_BASE + BOARD_FLASH_LFS_SIZE) <= BOARD_FLASH_SDK_BASE,
               "LittleFS partition overlaps SDK Flash partition");
_Static_assert((BOARD_FLASH_LFS_BLOCK_SIZE % 256UL) == 0UL,
               "LittleFS block size must be a multiple of W25Q page size");

#define FLASH_PAGE_BYTES       256UL
#define LFS_CACHE_BYTES        256UL
#define LFS_LOOKAHEAD_BYTES    64UL
#define FLASH_FS_KV_DIR        "/kv"
#define FLASH_FS_KV_TMP        "/kv/.tmp"
#define FLASH_FS_GAMES_DIR     "/games"
#define FLASH_FS_TEST_FILE     "/selftest.bin"
#define FLASH_FS_TEST_BYTES    (16UL * 1024UL) /* Spans 4 x 4 KB sectors */
#define FLASH_FS_TEST_KV_KEY   "_selftest_kv"

extern IWDG_HandleTypeDef hiwdg;

/* Static LittleFS state and buffers (LFS_NO_MALLOC: zero heap allocations) */
static lfs_t s_lfs;
static bool  s_mounted     = false;
static bool  s_initialized = false;

static uint8_t s_lfs_read_buf[LFS_CACHE_BYTES];
static uint8_t s_lfs_prog_buf[LFS_CACHE_BYTES];
static uint8_t s_lfs_lookahead_buf[LFS_LOOKAHEAD_BYTES];
static uint8_t s_lfs_file_buf[LFS_CACHE_BYTES];
static uint8_t s_prog_stage[FLASH_PAGE_BYTES];
static uint8_t s_io_buf[512];

static uint32_t s_read_ops  = 0UL;
static uint32_t s_prog_ops  = 0UL;
static uint32_t s_erase_ops = 0UL;

static osMutexId_t s_fs_mutex  = NULL;
static osMutexId_t s_spi_mutex = NULL;

/* ---- Lock helpers (strict order: s_fs_mutex -> s_spi_mutex) ---- */

static void flashfs_lock_fs(void)
{
    if (s_fs_mutex != NULL)
    {
        (void)osMutexAcquire(s_fs_mutex, osWaitForever);
    }
}

static void flashfs_unlock_fs(void)
{
    if (s_fs_mutex != NULL)
    {
        (void)osMutexRelease(s_fs_mutex);
    }
}

void FlashFS_LockBus(void)
{
    if (s_spi_mutex != NULL)
    {
        (void)osMutexAcquire(s_spi_mutex, osWaitForever);
    }
}

void FlashFS_UnlockBus(void)
{
    if (s_spi_mutex != NULL)
    {
        (void)osMutexRelease(s_spi_mutex);
    }
}

/* ---- W25Q128 hardware presence check ---- */

static bool flashfs_hw_ready(void)
{
    return (w25qxx.SectorSize == BOARD_FLASH_LFS_BLOCK_SIZE) &&
           (w25qxx.PageSize == FLASH_PAGE_BYTES) &&
           (w25qxx.CapacityInKiloByte >= ((BOARD_FLASH_LFS_BASE + BOARD_FLASH_LFS_SIZE) / 1024UL));
}

/* ---- LittleFS block device callbacks (bounds-checked to 0x00000000..0x00EFFFFF) ---- */

static int bd_read(const struct lfs_config *c, lfs_block_t block, lfs_off_t off, void *buffer, lfs_size_t size)
{
    if (c == NULL || buffer == NULL || block >= c->block_count ||
        off > c->block_size || size > (c->block_size - off))
    {
        return LFS_ERR_INVAL;
    }
    if (size == 0U)
    {
        return LFS_ERR_OK;
    }

    uint32_t addr = BOARD_FLASH_LFS_BASE + ((uint32_t)block * c->block_size) + (uint32_t)off;
    (void)HAL_IWDG_Refresh(&hiwdg);

    FlashFS_LockBus();
    StatusLED_Set(STATUS_LED_DISK, STATUS_LED_ON);
    W25qxx_ReadBytes((uint8_t *)buffer, addr, (uint32_t)size);
    StatusLED_Set(STATUS_LED_DISK, STATUS_LED_OFF);
    s_read_ops++;
    FlashFS_UnlockBus();
    return LFS_ERR_OK;
}

static int bd_prog(const struct lfs_config *c, lfs_block_t block, lfs_off_t off, const void *buffer, lfs_size_t size)
{
    if (c == NULL || buffer == NULL || block >= c->block_count ||
        off > c->block_size || size > (c->block_size - off))
    {
        return LFS_ERR_INVAL;
    }
    if (size == 0U)
    {
        return LFS_ERR_OK;
    }

    const uint8_t *src  = (const uint8_t *)buffer;
    uint32_t       addr = BOARD_FLASH_LFS_BASE + ((uint32_t)block * c->block_size) + (uint32_t)off;
    uint32_t       left = (uint32_t)size;

    FlashFS_LockBus();
    StatusLED_Set(STATUS_LED_DISK, STATUS_LED_ON);
    while (left > 0UL)
    {
        uint32_t page_off = addr % FLASH_PAGE_BYTES;
        uint32_t chunk    = FLASH_PAGE_BYTES - page_off;
        if (chunk > left)
        {
            chunk = left;
        }
        memcpy(s_prog_stage, src, chunk);
        W25qxx_WritePage(s_prog_stage, addr / FLASH_PAGE_BYTES, page_off, chunk);
        (void)HAL_IWDG_Refresh(&hiwdg);
        src  += chunk;
        addr += chunk;
        left -= chunk;
    }
    StatusLED_Set(STATUS_LED_DISK, STATUS_LED_OFF);
    s_prog_ops++;
    FlashFS_UnlockBus();
    return LFS_ERR_OK;
}

static int bd_erase(const struct lfs_config *c, lfs_block_t block)
{
    if (c == NULL || block >= c->block_count)
    {
        return LFS_ERR_INVAL;
    }

    uint32_t sector_idx = (BOARD_FLASH_LFS_BASE / BOARD_FLASH_LFS_BLOCK_SIZE) + (uint32_t)block;
    (void)HAL_IWDG_Refresh(&hiwdg);

    FlashFS_LockBus();
    StatusLED_Set(STATUS_LED_DISK, STATUS_LED_ON);
    W25qxx_EraseSector(sector_idx);
    StatusLED_Set(STATUS_LED_DISK, STATUS_LED_OFF);
    s_erase_ops++;
    FlashFS_UnlockBus();
    return LFS_ERR_OK;
}

static int bd_sync(const struct lfs_config *c)
{
    (void)c;
    return LFS_ERR_OK;
}

static const struct lfs_config s_lfs_cfg = {
    .read             = bd_read,
    .prog             = bd_prog,
    .erase            = bd_erase,
    .sync             = bd_sync,
    .read_size        = FLASH_PAGE_BYTES,
    .prog_size        = FLASH_PAGE_BYTES,
    .block_size       = BOARD_FLASH_LFS_BLOCK_SIZE,
    .block_count      = BOARD_FLASH_LFS_BLOCK_COUNT,
    .cache_size       = LFS_CACHE_BYTES,
    .lookahead_size   = LFS_LOOKAHEAD_BYTES,
    .block_cycles     = 500,
    .read_buffer      = s_lfs_read_buf,
    .prog_buffer      = s_lfs_prog_buf,
    .lookahead_buffer = s_lfs_lookahead_buf,
    .name_max         = FLASH_FS_NAME_MAX - 1U,
};

/* ---- Path & KV validation helpers ---- */

static bool flashfs_norm_path(const char *in, char *out, size_t out_size)
{
    if (out == NULL || out_size < 2U)
    {
        return false;
    }
    if (in == NULL || in[0] == '\0')
    {
        out[0] = '/';
        out[1] = '\0';
        return true;
    }

    size_t pos = 0U;
    if (in[0] != '/')
    {
        out[pos++] = '/';
    }

    for (size_t i = 0U; in[i] != '\0'; i++)
    {
        char c = (in[i] == '\\') ? '/' : in[i];
        /* Collapse consecutive slashes */
        if (c == '/' && pos > 0U && out[pos - 1U] == '/')
        {
            continue;
        }
        if (pos + 1U >= out_size)
        {
            return false;
        }
        out[pos++] = c;
    }

    /* Strip trailing slash unless root "/" */
    while (pos > 1U && out[pos - 1U] == '/')
    {
        pos--;
    }
    out[pos] = '\0';
    return true;
}

static bool flashfs_kv_path(const char *key, char *out, size_t out_size)
{
    if (key == NULL || key[0] == '\0' || key[0] == '.')
    {
        return false;
    }
    size_t len = strlen(key);
    if (len >= FLASH_FS_KV_KEY_MAX)
    {
        return false;
    }
    for (size_t i = 0U; i < len; i++)
    {
        char c = key[i];
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                  (c >= '0' && c <= '9') || (c == '_') || (c == '-') || (c == '.');
        if (!ok)
        {
            return false;
        }
    }
    int n = snprintf(out, out_size, "%s/%s", FLASH_FS_KV_DIR, key);
    return (n > 0) && ((size_t)n < out_size);
}

static void flashfs_ensure_kv_dir_locked(void)
{
    if (!s_mounted)
    {
        return;
    }
    int err = lfs_mkdir(&s_lfs, FLASH_FS_KV_DIR);
    (void)err; /* LFS_ERR_EXIST is normal */
}

static uint32_t flashfs_crc32_update(uint32_t crc, const uint8_t *buf, uint32_t len)
{
    crc = ~crc;
    for (uint32_t i = 0UL; i < len; i++)
    {
        crc ^= buf[i];
        for (uint8_t b = 0U; b < 8U; b++)
        {
            crc = (crc & 1UL) ? ((crc >> 1) ^ 0xEDB88320UL) : (crc >> 1);
        }
    }
    return ~crc;
}

/* ---- Internal locked mount/format ---- */

static bool flashfs_mount_locked(void)
{
    if (!flashfs_hw_ready())
    {
        return false;
    }
    if (s_mounted)
    {
        return true;
    }
    int err = lfs_mount(&s_lfs, &s_lfs_cfg);
    if (err == LFS_ERR_OK)
    {
        s_mounted = true;
        flashfs_ensure_kv_dir_locked();
        return true;
    }
    return false;
}

static void flashfs_unmount_locked(void)
{
    if (s_mounted)
    {
        (void)lfs_unmount(&s_lfs);
        s_mounted = false;
    }
}

static bool flashfs_format_locked(void)
{
    if (!flashfs_hw_ready())
    {
        return false;
    }
    flashfs_unmount_locked();

    int err = lfs_format(&s_lfs, &s_lfs_cfg);
    if (err != LFS_ERR_OK)
    {
        printf("[FLASHFS] Format failed (err=%d)\r\n", err);
        return false;
    }
    err = lfs_mount(&s_lfs, &s_lfs_cfg);
    if (err != LFS_ERR_OK)
    {
        printf("[FLASHFS] Mount after format failed (err=%d)\r\n", err);
        return false;
    }
    s_mounted = true;
    flashfs_ensure_kv_dir_locked();
    return true;
}

/* ---- Public Lifecycle API ---- */

bool FlashFS_Init(void)
{
    if (s_spi_mutex == NULL)
    {
        s_spi_mutex = osMutexNew(NULL);
    }
    if (s_fs_mutex == NULL)
    {
        s_fs_mutex = osMutexNew(NULL);
    }
    s_initialized = true;

    if (!flashfs_hw_ready())
    {
        printf("[FLASHFS] W25Q128 not ready (cap=%lu KB, sec=%lu B)\r\n",
               (unsigned long)w25qxx.CapacityInKiloByte,
               (unsigned long)w25qxx.SectorSize);
        return false;
    }

    flashfs_lock_fs();
    bool ok = flashfs_mount_locked();
    if (!ok)
    {
        printf("[FLASHFS] Unformatted W25Q128 partition detected; formatting 15 MB LittleFS...\r\n");
        ok = flashfs_format_locked();
    }
    flashfs_unlock_fs();

    if (ok)
    {
        FlashFS_Stats_t st;
        if (FlashFS_GetStats(&st))
        {
            printf("[FLASHFS] Mounted W25Q128 LittleFS: %lu / %lu KB free (%lu/%lu blocks)\r\n",
                   (unsigned long)st.free_kb, (unsigned long)st.total_kb,
                   (unsigned long)st.used_blocks, (unsigned long)st.total_blocks);
        }
    }
    return ok;
}

bool FlashFS_IsMounted(void)
{
    return s_mounted;
}

bool FlashFS_Mount(void)
{
    if (!s_initialized)
    {
        return FlashFS_Init();
    }
    flashfs_lock_fs();
    bool ok = flashfs_mount_locked();
    flashfs_unlock_fs();
    return ok;
}

void FlashFS_Unmount(void)
{
    flashfs_lock_fs();
    flashfs_unmount_locked();
    flashfs_unlock_fs();
}

bool FlashFS_Format(void)
{
    if (!s_initialized)
    {
        if (s_spi_mutex == NULL) s_spi_mutex = osMutexNew(NULL);
        if (s_fs_mutex == NULL)  s_fs_mutex  = osMutexNew(NULL);
        s_initialized = true;
    }
    flashfs_lock_fs();
    bool ok = flashfs_format_locked();
    flashfs_unlock_fs();
    return ok;
}

bool FlashFS_GetStats(FlashFS_Stats_t *out)
{
    if (out == NULL)
    {
        return false;
    }
    memset(out, 0, sizeof(*out));
    out->block_size   = BOARD_FLASH_LFS_BLOCK_SIZE;
    out->total_blocks = BOARD_FLASH_LFS_BLOCK_COUNT;
    out->total_kb     = (BOARD_FLASH_LFS_BLOCK_COUNT * BOARD_FLASH_LFS_BLOCK_SIZE) / 1024UL;
    out->read_ops     = s_read_ops;
    out->prog_ops     = s_prog_ops;
    out->erase_ops    = s_erase_ops;

    flashfs_lock_fs();
    if (!s_mounted)
    {
        flashfs_unlock_fs();
        return false;
    }
    lfs_ssize_t used = lfs_fs_size(&s_lfs);
    out->mounted     = true;
    out->read_ops    = s_read_ops;
    out->prog_ops    = s_prog_ops;
    out->erase_ops   = s_erase_ops;
    flashfs_unlock_fs();

    if (used < 0)
    {
        return false;
    }
    out->used_blocks = (uint32_t)used;
    out->free_blocks = (out->total_blocks > out->used_blocks) ? (out->total_blocks - out->used_blocks) : 0UL;
    out->used_kb     = (out->used_blocks * out->block_size) / 1024UL;
    out->free_kb     = (out->free_blocks * out->block_size) / 1024UL;
    return true;
}

/* ---- Filesystem Operations ---- */

int32_t FlashFS_ListDir(const char *path, FlashFS_Entry_t *entries, uint32_t max_entries)
{
    char norm[FLASH_FS_PATH_MAX];
    if (!flashfs_norm_path(path, norm, sizeof(norm)))
    {
        return LFS_ERR_INVAL;
    }

    flashfs_lock_fs();
    if (!s_mounted)
    {
        flashfs_unlock_fs();
        return LFS_ERR_IO;
    }

    lfs_dir_t dir;
    int err = lfs_dir_open(&s_lfs, &dir, norm);
    if (err < 0)
    {
        flashfs_unlock_fs();
        return (int32_t)err;
    }

    struct lfs_info info;
    uint32_t        count = 0UL;
    for (;;)
    {
        int res = lfs_dir_read(&s_lfs, &dir, &info);
        if (res < 0)
        {
            (void)lfs_dir_close(&s_lfs, &dir);
            flashfs_unlock_fs();
            return (int32_t)res;
        }
        if (res == 0)
        {
            break;
        }
        if (strcmp(info.name, ".") == 0 || strcmp(info.name, "..") == 0)
        {
            continue;
        }
        if (entries != NULL && count < max_entries)
        {
            snprintf(entries[count].name, sizeof(entries[count].name), "%.*s",
                     (int)(sizeof(entries[count].name) - 1U), info.name);
            entries[count].size   = (info.type == LFS_TYPE_REG) ? (uint32_t)info.size : 0UL;
            entries[count].is_dir = (info.type == LFS_TYPE_DIR);
            count++;
        }
        else if (entries == NULL)
        {
            count++;
        }
    }

    (void)lfs_dir_close(&s_lfs, &dir);
    flashfs_unlock_fs();
    return (int32_t)count;
}

static int32_t flashfs_read_file_locked(const char *norm_path, void *buf, uint32_t max_len)
{
    if (!s_mounted || buf == NULL)
    {
        return LFS_ERR_INVAL;
    }

    lfs_file_t             file;
    struct lfs_file_config fcfg = { .buffer = s_lfs_file_buf };
    int err = lfs_file_opencfg(&s_lfs, &file, norm_path, LFS_O_RDONLY, &fcfg);
    if (err < 0)
    {
        return (int32_t)err;
    }

    lfs_ssize_t n = lfs_file_read(&s_lfs, &file, buf, (lfs_size_t)max_len);
    (void)lfs_file_close(&s_lfs, &file);
    return (int32_t)n;
}

static int32_t flashfs_write_file_locked(const char *norm_path, const void *buf, uint32_t len)
{
    if (!s_mounted || (buf == NULL && len > 0UL))
    {
        return LFS_ERR_INVAL;
    }

    lfs_file_t             file;
    struct lfs_file_config fcfg = { .buffer = s_lfs_file_buf };
    int err = lfs_file_opencfg(&s_lfs, &file, norm_path, LFS_O_WRONLY | LFS_O_CREAT | LFS_O_TRUNC, &fcfg);
    if (err < 0)
    {
        return (int32_t)err;
    }

    lfs_ssize_t written = 0;
    if (len > 0UL)
    {
        written = lfs_file_write(&s_lfs, &file, buf, (lfs_size_t)len);
    }
    int cerr = lfs_file_close(&s_lfs, &file);
    if (written < 0)
    {
        return (int32_t)written;
    }
    if (cerr < 0)
    {
        return (int32_t)cerr;
    }
    return (int32_t)written;
}

int32_t FlashFS_ReadFile(const char *path, void *buf, uint32_t max_len)
{
    char norm[FLASH_FS_PATH_MAX];
    if (!flashfs_norm_path(path, norm, sizeof(norm)) || buf == NULL)
    {
        return LFS_ERR_INVAL;
    }
    flashfs_lock_fs();
    int32_t res = flashfs_read_file_locked(norm, buf, max_len);
    flashfs_unlock_fs();
    return res;
}

int32_t FlashFS_WriteFile(const char *path, const void *buf, uint32_t len)
{
    char norm[FLASH_FS_PATH_MAX];
    if (!flashfs_norm_path(path, norm, sizeof(norm)))
    {
        return LFS_ERR_INVAL;
    }
    flashfs_lock_fs();
    int32_t res = flashfs_write_file_locked(norm, buf, len);
    flashfs_unlock_fs();
    return res;
}

bool FlashFS_Mkdir(const char *path)
{
    char norm[FLASH_FS_PATH_MAX];
    if (!flashfs_norm_path(path, norm, sizeof(norm)))
    {
        return false;
    }
    flashfs_lock_fs();
    bool ok = false;
    if (s_mounted)
    {
        int err = lfs_mkdir(&s_lfs, norm);
        ok      = (err == LFS_ERR_OK || err == LFS_ERR_EXIST);
    }
    flashfs_unlock_fs();
    return ok;
}

bool FlashFS_Remove(const char *path)
{
    char norm[FLASH_FS_PATH_MAX];
    if (!flashfs_norm_path(path, norm, sizeof(norm)))
    {
        return false;
    }
    flashfs_lock_fs();
    bool ok = s_mounted && (lfs_remove(&s_lfs, norm) == LFS_ERR_OK);
    flashfs_unlock_fs();
    return ok;
}

bool FlashFS_Rename(const char *old_path, const char *new_path)
{
    char n_old[FLASH_FS_PATH_MAX];
    char n_new[FLASH_FS_PATH_MAX];
    if (!flashfs_norm_path(old_path, n_old, sizeof(n_old)) ||
        !flashfs_norm_path(new_path, n_new, sizeof(n_new)))
    {
        return false;
    }
    flashfs_lock_fs();
    bool ok = s_mounted && (lfs_rename(&s_lfs, n_old, n_new) == LFS_ERR_OK);
    flashfs_unlock_fs();
    return ok;
}

bool FlashFS_Stat(const char *path, uint32_t *out_size, bool *out_is_dir)
{
    char norm[FLASH_FS_PATH_MAX];
    if (!flashfs_norm_path(path, norm, sizeof(norm)))
    {
        return false;
    }
    flashfs_lock_fs();
    if (!s_mounted)
    {
        flashfs_unlock_fs();
        return false;
    }
    struct lfs_info info;
    int err = lfs_stat(&s_lfs, norm, &info);
    flashfs_unlock_fs();

    if (err != LFS_ERR_OK)
    {
        return false;
    }
    if (out_size != NULL)
    {
        *out_size = (info.type == LFS_TYPE_REG) ? (uint32_t)info.size : 0UL;
    }
    if (out_is_dir != NULL)
    {
        *out_is_dir = (info.type == LFS_TYPE_DIR);
    }
    return true;
}

/* ---- Power-Safe Key-Value Store (/kv/<key>, atomic temp + rename) ---- */

bool FlashFS_KvSet(const char *key, const void *val, uint32_t len)
{
    char kv_path[FLASH_FS_PATH_MAX];
    if (!flashfs_kv_path(key, kv_path, sizeof(kv_path)) ||
        len > FLASH_FS_KV_VAL_MAX || (val == NULL && len > 0UL))
    {
        return false;
    }

    flashfs_lock_fs();
    if (!s_mounted)
    {
        flashfs_unlock_fs();
        return false;
    }
    flashfs_ensure_kv_dir_locked();

    int32_t wr = flashfs_write_file_locked(FLASH_FS_KV_TMP, val, len);
    bool    ok = false;
    if (wr == (int32_t)len)
    {
        ok = (lfs_rename(&s_lfs, FLASH_FS_KV_TMP, kv_path) == LFS_ERR_OK);
        if (!ok)
        {
            (void)lfs_remove(&s_lfs, FLASH_FS_KV_TMP);
        }
    }
    flashfs_unlock_fs();
    return ok;
}

int32_t FlashFS_KvGet(const char *key, void *buf, uint32_t max_len)
{
    char kv_path[FLASH_FS_PATH_MAX];
    if (!flashfs_kv_path(key, kv_path, sizeof(kv_path)) || buf == NULL)
    {
        return LFS_ERR_INVAL;
    }
    flashfs_lock_fs();
    int32_t res = flashfs_read_file_locked(kv_path, buf, max_len);
    flashfs_unlock_fs();
    return res;
}

bool FlashFS_KvSetStr(const char *key, const char *val)
{
    if (val == NULL)
    {
        return false;
    }
    return FlashFS_KvSet(key, val, (uint32_t)strlen(val));
}

bool FlashFS_KvGetStr(const char *key, char *buf, uint32_t buf_size)
{
    if (buf == NULL || buf_size == 0UL)
    {
        return false;
    }
    int32_t n = FlashFS_KvGet(key, buf, buf_size - 1UL);
    if (n < 0)
    {
        buf[0] = '\0';
        return false;
    }
    buf[(uint32_t)n] = '\0';
    return true;
}

bool FlashFS_KvDel(const char *key)
{
    char kv_path[FLASH_FS_PATH_MAX];
    if (!flashfs_kv_path(key, kv_path, sizeof(kv_path)))
    {
        return false;
    }
    return FlashFS_Remove(kv_path);
}

int32_t FlashFS_KvList(FlashFS_Entry_t *entries, uint32_t max_entries)
{
    return FlashFS_ListDir(FLASH_FS_KV_DIR, entries, max_entries);
}

/* ---- SD Card <-> W25Q128 LittleFS VFS Bridge ---- */

int32_t FlashFS_CopyFromSD(const char *sd_path, const char *flash_path)
{
    if (!SDCard_IsMounted() || sd_path == NULL || sd_path[0] == '\0')
    {
        return LFS_ERR_INVAL;
    }

    char norm[FLASH_FS_PATH_MAX];
    if (!flashfs_norm_path(flash_path, norm, sizeof(norm)))
    {
        return LFS_ERR_INVAL;
    }

    static FIL sd_file;
    if (f_open(&sd_file, sd_path, FA_READ) != FR_OK)
    {
        return LFS_ERR_NOENT;
    }

    flashfs_lock_fs();
    if (!s_mounted)
    {
        flashfs_unlock_fs();
        (void)f_close(&sd_file);
        return LFS_ERR_IO;
    }

    lfs_file_t             lfs_f;
    struct lfs_file_config fcfg = { .buffer = s_lfs_file_buf };
    int err = lfs_file_opencfg(&s_lfs, &lfs_f, norm, LFS_O_WRONLY | LFS_O_CREAT | LFS_O_TRUNC, &fcfg);
    if (err < 0)
    {
        flashfs_unlock_fs();
        (void)f_close(&sd_file);
        return (int32_t)err;
    }

    uint32_t total = 0UL;
    int32_t  ret   = 0;
    for (;;)
    {
        UINT br = 0U;
        if (f_read(&sd_file, s_io_buf, sizeof(s_io_buf), &br) != FR_OK)
        {
            ret = LFS_ERR_IO;
            break;
        }
        if (br == 0U)
        {
            break;
        }
        lfs_ssize_t wr = lfs_file_write(&s_lfs, &lfs_f, s_io_buf, (lfs_size_t)br);
        if (wr != (lfs_ssize_t)br)
        {
            ret = (wr < 0) ? (int32_t)wr : LFS_ERR_NOSPC;
            break;
        }
        total += (uint32_t)br;
        (void)HAL_IWDG_Refresh(&hiwdg);
    }

    int cerr = lfs_file_close(&s_lfs, &lfs_f);
    flashfs_unlock_fs();
    (void)f_close(&sd_file);

    if (ret < 0)
    {
        return ret;
    }
    if (cerr < 0)
    {
        return (int32_t)cerr;
    }
    return (int32_t)total;
}

int32_t FlashFS_CopyToSD(const char *flash_path, const char *sd_path)
{
    if (!SDCard_IsMounted() || sd_path == NULL || sd_path[0] == '\0')
    {
        return LFS_ERR_INVAL;
    }

    char norm[FLASH_FS_PATH_MAX];
    if (!flashfs_norm_path(flash_path, norm, sizeof(norm)))
    {
        return LFS_ERR_INVAL;
    }

    flashfs_lock_fs();
    if (!s_mounted)
    {
        flashfs_unlock_fs();
        return LFS_ERR_IO;
    }

    lfs_file_t             lfs_f;
    struct lfs_file_config fcfg = { .buffer = s_lfs_file_buf };
    int err = lfs_file_opencfg(&s_lfs, &lfs_f, norm, LFS_O_RDONLY, &fcfg);
    if (err < 0)
    {
        flashfs_unlock_fs();
        return (int32_t)err;
    }

    static FIL sd_file;
    if (f_open(&sd_file, sd_path, FA_WRITE | FA_CREATE_ALWAYS) != FR_OK)
    {
        (void)lfs_file_close(&s_lfs, &lfs_f);
        flashfs_unlock_fs();
        return LFS_ERR_IO;
    }

    uint32_t total = 0UL;
    int32_t  ret   = 0;
    for (;;)
    {
        lfs_ssize_t rd = lfs_file_read(&s_lfs, &lfs_f, s_io_buf, sizeof(s_io_buf));
        if (rd < 0)
        {
            ret = (int32_t)rd;
            break;
        }
        if (rd == 0)
        {
            break;
        }
        UINT bw = 0U;
        if (f_write(&sd_file, s_io_buf, (UINT)rd, &bw) != FR_OK || bw != (UINT)rd)
        {
            ret = LFS_ERR_IO;
            break;
        }
        total += (uint32_t)bw;
        (void)HAL_IWDG_Refresh(&hiwdg);
    }

    (void)f_close(&sd_file);
    (void)lfs_file_close(&s_lfs, &lfs_f);
    flashfs_unlock_fs();

    return (ret < 0) ? ret : (int32_t)total;
}

/* ---- Pinned Games & Assets Library (/games/ on W25Q128 LittleFS) ---- */

static bool flashfs_ends_with_ci(const char *s, const char *suffix)
{
    if (s == NULL || suffix == NULL)
    {
        return false;
    }
    size_t ls = strlen(s);
    size_t lf = strlen(suffix);
    if (ls < lf)
    {
        return false;
    }
    const char *p = s + (ls - lf);
    for (size_t i = 0U; i < lf; i++)
    {
        char a = (p[i] >= 'A' && p[i] <= 'Z') ? (char)(p[i] + 32) : p[i];
        char b = (suffix[i] >= 'A' && suffix[i] <= 'Z') ? (char)(suffix[i] + 32) : suffix[i];
        if (a != b)
        {
            return false;
        }
    }
    return true;
}

static bool flashfs_extract_base_name(const char *filename, char *base_out, size_t base_size)
{
    if (filename == NULL || filename[0] == '\0' || base_out == NULL || base_size < 2U)
    {
        return false;
    }
    if (strchr(filename, '/') != NULL || strchr(filename, '\\') != NULL)
    {
        return false;
    }
    const char *dot = strrchr(filename, '.');
    if (dot == NULL || dot == filename)
    {
        return false;
    }
    size_t len = (size_t)(dot - filename);
    if (len >= base_size)
    {
        return false;
    }
    memcpy(base_out, filename, len);
    base_out[len] = '\0';
    return true;
}

static void flashfs_remove_dir_recursive_locked(const char *dir_path)
{
    lfs_dir_t dir;
    if (lfs_dir_open(&s_lfs, &dir, dir_path) < 0)
    {
        return;
    }

    /* Collect up to 32 children per pass and delete them (res: folders are 1-level) */
    char child_names[16][FLASH_FS_NAME_MAX];
    for (;;)
    {
        uint32_t        batch = 0UL;
        struct lfs_info info;
        while (batch < 16UL)
        {
            int res = lfs_dir_read(&s_lfs, &dir, &info);
            if (res <= 0)
            {
                break;
            }
            if (strcmp(info.name, ".") == 0 || strcmp(info.name, "..") == 0)
            {
                continue;
            }
            snprintf(child_names[batch], sizeof(child_names[batch]), "%.*s",
                     (int)(sizeof(child_names[batch]) - 1U), info.name);
            batch++;
        }
        (void)lfs_dir_close(&s_lfs, &dir);

        if (batch == 0UL)
        {
            break;
        }
        for (uint32_t i = 0UL; i < batch; i++)
        {
            char child_path[FLASH_FS_PATH_MAX];
            snprintf(child_path, sizeof(child_path), "%.44s/%.48s", dir_path, child_names[i]);
            (void)lfs_remove(&s_lfs, child_path);
            (void)HAL_IWDG_Refresh(&hiwdg);
        }
        if (lfs_dir_open(&s_lfs, &dir, dir_path) < 0)
        {
            return;
        }
    }
    (void)lfs_remove(&s_lfs, dir_path);
}

bool FlashFS_IsGamePinned(const char *filename)
{
    if (!s_mounted || filename == NULL || filename[0] == '\0' ||
        strchr(filename, '/') != NULL || strchr(filename, '\\') != NULL)
    {
        return false;
    }
    char path[FLASH_FS_PATH_MAX];
    snprintf(path, sizeof(path), "%s/%.63s", FLASH_FS_GAMES_DIR, filename);

    uint32_t sz     = 0UL;
    bool     is_dir = false;
    return FlashFS_Stat(path, &sz, &is_dir) && !is_dir && (sz > 0UL);
}

bool FlashFS_PinGameFromSD(const char *filename, uint32_t *out_total_bytes)
{
    if (out_total_bytes != NULL)
    {
        *out_total_bytes = 0UL;
    }
    if (!s_mounted || !SDCard_IsMounted() || filename == NULL || filename[0] == '\0')
    {
        return false;
    }
    if (!flashfs_ends_with_ci(filename, ".bin") && !flashfs_ends_with_ci(filename, ".c"))
    {
        return false;
    }

    char base[FLASH_FS_NAME_MAX];
    if (!flashfs_extract_base_name(filename, base, sizeof(base)))
    {
        return false;
    }

    if (!FlashFS_Mkdir(FLASH_FS_GAMES_DIR))
    {
        return false;
    }

    /* 1. Copy the main game binary (.bin) or C-script (.c) */
    char sd_path[FLASH_FS_PATH_MAX];
    char fl_path[FLASH_FS_PATH_MAX];
    snprintf(sd_path, sizeof(sd_path), "games/%.63s", filename);
    snprintf(fl_path, sizeof(fl_path), "%s/%.63s", FLASH_FS_GAMES_DIR, filename);

    int32_t main_bytes = FlashFS_CopyFromSD(sd_path, fl_path);
    if (main_bytes <= 0)
    {
        return false;
    }
    uint32_t total = (uint32_t)main_bytes;

    /* 2. Copy optional 64x64 .bmp icon if present on SD */
    static FILINFO s_pin_fno;
    snprintf(sd_path, sizeof(sd_path), "games/%.56s.bmp", base);
    if (f_stat(sd_path, &s_pin_fno) == FR_OK && ((s_pin_fno.fattrib & AM_DIR) == 0U))
    {
        snprintf(fl_path, sizeof(fl_path), "%s/%.56s.bmp", FLASH_FS_GAMES_DIR, base);
        int32_t icon_bytes = FlashFS_CopyFromSD(sd_path, fl_path);
        if (icon_bytes > 0)
        {
            total += (uint32_t)icon_bytes;
        }
    }

    /* 3. Copy optional per-app res: asset directory SD:/games/<base>/ (1-level files) */
    snprintf(sd_path, sizeof(sd_path), "games/%.56s", base);
    if (f_stat(sd_path, &s_pin_fno) == FR_OK && ((s_pin_fno.fattrib & AM_DIR) != 0U))
    {
        static DIR s_pin_dir;
        if (f_opendir(&s_pin_dir, sd_path) == FR_OK)
        {
            char fl_res_dir[FLASH_FS_PATH_MAX];
            snprintf(fl_res_dir, sizeof(fl_res_dir), "%s/%.56s", FLASH_FS_GAMES_DIR, base);
            if (FlashFS_Mkdir(fl_res_dir))
            {
                for (;;)
                {
                    FRESULT fres = f_readdir(&s_pin_dir, &s_pin_fno);
                    if (fres != FR_OK || s_pin_fno.fname[0] == '\0')
                    {
                        break;
                    }
                    if ((s_pin_fno.fattrib & AM_DIR) != 0U)
                    {
                        continue;
                    }
                    char sd_asset[FLASH_FS_PATH_MAX];
                    char fl_asset[FLASH_FS_PATH_MAX];
                    snprintf(sd_asset, sizeof(sd_asset), "games/%.36s/%.44s", base, s_pin_fno.fname);
                    snprintf(fl_asset, sizeof(fl_asset), "%s/%.36s/%.44s",
                             FLASH_FS_GAMES_DIR, base, s_pin_fno.fname);
                    int32_t ab = FlashFS_CopyFromSD(sd_asset, fl_asset);
                    if (ab > 0)
                    {
                        total += (uint32_t)ab;
                    }
                    (void)HAL_IWDG_Refresh(&hiwdg);
                }
            }
            (void)f_closedir(&s_pin_dir);
        }
    }

    if (out_total_bytes != NULL)
    {
        *out_total_bytes = total;
    }
    return true;
}

bool FlashFS_UnpinGame(const char *filename)
{
    if (!s_mounted || filename == NULL || filename[0] == '\0')
    {
        return false;
    }
    char base[FLASH_FS_NAME_MAX];
    if (!flashfs_extract_base_name(filename, base, sizeof(base)))
    {
        return false;
    }

    char path[FLASH_FS_PATH_MAX];
    snprintf(path, sizeof(path), "%s/%.63s", FLASH_FS_GAMES_DIR, filename);
    bool removed = FlashFS_Remove(path);

    /* Remove optional icon only if neither <base>.bin nor <base>.c remains pinned */
    char other_bin[FLASH_FS_PATH_MAX];
    char other_scr[FLASH_FS_PATH_MAX];
    snprintf(other_bin, sizeof(other_bin), "%.56s.bin", base);
    snprintf(other_scr, sizeof(other_scr), "%.56s.c", base);
    if (!FlashFS_IsGamePinned(other_bin) && !FlashFS_IsGamePinned(other_scr))
    {
        snprintf(path, sizeof(path), "%s/%.56s.bmp", FLASH_FS_GAMES_DIR, base);
        (void)FlashFS_Remove(path);

        snprintf(path, sizeof(path), "%s/%.56s", FLASH_FS_GAMES_DIR, base);
        flashfs_lock_fs();
        if (s_mounted)
        {
            flashfs_remove_dir_recursive_locked(path);
        }
        flashfs_unlock_fs();
    }

    return removed;
}

int32_t FlashFS_ListPinnedGames(FlashFS_Entry_t *entries, uint32_t max_entries)
{
    flashfs_lock_fs();
    if (!s_mounted)
    {
        flashfs_unlock_fs();
        return LFS_ERR_IO;
    }

    lfs_dir_t dir;
    int err = lfs_dir_open(&s_lfs, &dir, FLASH_FS_GAMES_DIR);
    if (err == LFS_ERR_NOENT)
    {
        flashfs_unlock_fs();
        return 0; /* No pinned games directory yet */
    }
    if (err < 0)
    {
        flashfs_unlock_fs();
        return (int32_t)err;
    }

    struct lfs_info info;
    uint32_t        count = 0UL;
    for (;;)
    {
        int res = lfs_dir_read(&s_lfs, &dir, &info);
        if (res < 0)
        {
            (void)lfs_dir_close(&s_lfs, &dir);
            flashfs_unlock_fs();
            return (int32_t)res;
        }
        if (res == 0)
        {
            break;
        }
        if (info.type != LFS_TYPE_REG)
        {
            continue;
        }
        if (!flashfs_ends_with_ci(info.name, ".bin") && !flashfs_ends_with_ci(info.name, ".c"))
        {
            continue;
        }
        if (entries != NULL && count < max_entries)
        {
            snprintf(entries[count].name, sizeof(entries[count].name), "%.*s",
                     (int)(sizeof(entries[count].name) - 1U), info.name);
            entries[count].size   = (uint32_t)info.size;
            entries[count].is_dir = false;
            count++;
        }
        else if (entries == NULL)
        {
            count++;
        }
    }

    (void)lfs_dir_close(&s_lfs, &dir);
    flashfs_unlock_fs();
    return (int32_t)count;
}

/* ---- End-to-End Hardware Persistence Self-Test ---- */

bool FlashFS_RunSelfTest(FlashFS_TestReport_t *report)
{
    FlashFS_TestReport_t local;
    memset(&local, 0, sizeof(local));

    uint32_t t_start = HAL_GetTick();

    if (!s_mounted)
    {
        snprintf(local.detail, sizeof(local.detail), "LittleFS not mounted");
        if (report != NULL) *report = local;
        return false;
    }

    /* Stage 1: Write a 16 KB deterministic pattern across 4 erase sectors */
    uint32_t t_wr0   = HAL_GetTick();
    uint32_t exp_crc = 0UL;

    flashfs_lock_fs();
    lfs_file_t             file;
    struct lfs_file_config fcfg = { .buffer = s_lfs_file_buf };
    int err = lfs_file_opencfg(&s_lfs, &file, FLASH_FS_TEST_FILE,
                               LFS_O_WRONLY | LFS_O_CREAT | LFS_O_TRUNC, &fcfg);
    if (err < 0)
    {
        flashfs_unlock_fs();
        snprintf(local.detail, sizeof(local.detail), "Open for write failed (%d)", err);
        if (report != NULL) *report = local;
        return false;
    }

    uint32_t prng = 0xA51C9E37UL;
    for (uint32_t off = 0UL; off < FLASH_FS_TEST_BYTES; off += sizeof(s_io_buf))
    {
        for (uint32_t i = 0UL; i < sizeof(s_io_buf); i++)
        {
            prng ^= prng << 13;
            prng ^= prng >> 17;
            prng ^= prng << 5;
            s_io_buf[i] = (uint8_t)(prng ^ (off + i));
        }
        exp_crc        = flashfs_crc32_update(exp_crc, s_io_buf, sizeof(s_io_buf));
        lfs_ssize_t wr = lfs_file_write(&s_lfs, &file, s_io_buf, sizeof(s_io_buf));
        if (wr != (lfs_ssize_t)sizeof(s_io_buf))
        {
            (void)lfs_file_close(&s_lfs, &file);
            flashfs_unlock_fs();
            snprintf(local.detail, sizeof(local.detail), "Write failed @%lu (%ld)",
                     (unsigned long)off, (long)wr);
            if (report != NULL) *report = local;
            return false;
        }
        (void)HAL_IWDG_Refresh(&hiwdg);
    }
    err = lfs_file_close(&s_lfs, &file);
    local.write_ms = HAL_GetTick() - t_wr0;

    if (err < 0)
    {
        flashfs_unlock_fs();
        snprintf(local.detail, sizeof(local.detail), "Close after write failed (%d)", err);
        if (report != NULL) *report = local;
        return false;
    }

    /* Stage 2: Unmount + remount to force cold hardware readback */
    flashfs_unmount_locked();
    if (!flashfs_mount_locked())
    {
        flashfs_unlock_fs();
        snprintf(local.detail, sizeof(local.detail), "Remount failed");
        if (report != NULL) *report = local;
        return false;
    }

    /* Stage 3: Read back 16 KB and verify IEEE CRC-32 */
    uint32_t t_rd0   = HAL_GetTick();
    uint32_t got_crc = 0UL;
    err = lfs_file_opencfg(&s_lfs, &file, FLASH_FS_TEST_FILE, LFS_O_RDONLY, &fcfg);
    if (err < 0)
    {
        flashfs_unlock_fs();
        snprintf(local.detail, sizeof(local.detail), "Open for read failed (%d)", err);
        if (report != NULL) *report = local;
        return false;
    }

    uint32_t total_rd = 0UL;
    while (total_rd < FLASH_FS_TEST_BYTES)
    {
        lfs_ssize_t rd = lfs_file_read(&s_lfs, &file, s_io_buf, sizeof(s_io_buf));
        if (rd <= 0)
        {
            break;
        }
        got_crc   = flashfs_crc32_update(got_crc, s_io_buf, (uint32_t)rd);
        total_rd += (uint32_t)rd;
        (void)HAL_IWDG_Refresh(&hiwdg);
    }
    (void)lfs_file_close(&s_lfs, &file);
    local.read_ms      = HAL_GetTick() - t_rd0;
    local.crc_expected = exp_crc;
    local.crc_actual   = got_crc;

    (void)lfs_remove(&s_lfs, FLASH_FS_TEST_FILE);
    flashfs_unlock_fs();

    if (total_rd != FLASH_FS_TEST_BYTES || got_crc != exp_crc)
    {
        snprintf(local.detail, sizeof(local.detail),
                 "CRC mismatch rd=%lu exp=0x%08lX got=0x%08lX",
                 (unsigned long)total_rd, (unsigned long)exp_crc, (unsigned long)got_crc);
        local.elapsed_ms = HAL_GetTick() - t_start;
        if (report != NULL) *report = local;
        return false;
    }

    /* Stage 4: Atomic KV set -> overwrite -> remount -> verify -> delete */
    static const char k_v1[] = "phase1_value";
    static const char k_v2[] = "phase2_atomic_ok_2026";
    char              kv_buf[48];

    bool kv_ok = FlashFS_KvSetStr(FLASH_FS_TEST_KV_KEY, k_v1) &&
                 FlashFS_KvSetStr(FLASH_FS_TEST_KV_KEY, k_v2);
    if (kv_ok)
    {
        FlashFS_Unmount();
        kv_ok = FlashFS_Mount() &&
                FlashFS_KvGetStr(FLASH_FS_TEST_KV_KEY, kv_buf, sizeof(kv_buf)) &&
                (strcmp(kv_buf, k_v2) == 0);
    }
    (void)FlashFS_KvDel(FLASH_FS_TEST_KV_KEY);

    local.elapsed_ms = HAL_GetTick() - t_start;
    if (!kv_ok)
    {
        snprintf(local.detail, sizeof(local.detail), "KV atomic persistence check failed");
        if (report != NULL) *report = local;
        return false;
    }

    local.passed = true;
    snprintf(local.detail, sizeof(local.detail),
             "16 KB CRC 0x%08lX + remount + KV OK (wr=%lu ms rd=%lu ms)",
             (unsigned long)got_crc, (unsigned long)local.write_ms, (unsigned long)local.read_ms);
    if (report != NULL)
    {
        *report = local;
    }
    return true;
}
