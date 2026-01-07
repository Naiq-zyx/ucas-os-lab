#include <os/string.h>
#include <os/fs.h>
#include <os/kernel.h>
#include <os/time.h>
#include <os/mm.h>
#include <os/sched.h>
#include <pgtable.h>
#include <printk.h>

#define FS_LOG(fmt, ...) printl("[fs] " fmt, ##__VA_ARGS__)

/* 默认文件系统布局参数 */
#define FS_SIZE_BYTES (512 * 1024 * 1024UL)   /* 512MB */
#define FS_START_SECTOR 0x20000               /* 64MB 偏移，避开内核镜像 */

#define TOTAL_BLOCKS (FS_SIZE_BYTES / BLOCK_SIZE)
#define BIT_PER_BLOCK (BLOCK_SIZE * 8)
#define BLOCK_MAP_BLOCKS ((TOTAL_BLOCKS + BIT_PER_BLOCK - 1) / BIT_PER_BLOCK)
#define INODE_NUM 4096
#define INODE_MAP_BLOCKS ((INODE_NUM + BIT_PER_BLOCK - 1) / BIT_PER_BLOCK)
#define INODE_TABLE_BLOCKS ((INODE_NUM * sizeof(inode_t) + BLOCK_SIZE - 1) / BLOCK_SIZE)
#define SUPERBLOCK_BLOCKS 1
#define DATA_BLOCKS (TOTAL_BLOCKS - SUPERBLOCK_BLOCKS - BLOCK_MAP_BLOCKS - INODE_MAP_BLOCKS - INODE_TABLE_BLOCKS)

#define DENTRY_PER_BLOCK (BLOCK_SIZE / sizeof(dentry_t))
#define PTRS_PER_BLOCK (BLOCK_SIZE / sizeof(uint32_t))

static fdesc_t fdesc_array[NUM_FDESCS];
static superblock_t superblock;
static uint8_t block_bitmap[BLOCK_MAP_BLOCKS * BLOCK_SIZE];
static uint8_t inode_bitmap[INODE_MAP_BLOCKS * BLOCK_SIZE];
static inode_t inode_table[INODE_NUM];

static int fs_ready = 0;

static inline uint32_t get_cwd_ino(void)
{
    return current_running ? current_running->cwd_ino : ROOT_INO;
}

static inline void set_cwd_ino(uint32_t ino)
{
    if (current_running) {
        current_running->cwd_ino = ino;
    }
}

static inline uint32_t div_round_up_u32(uint32_t a, uint32_t b)
{
    return (a + b - 1) / b;
}

static inline int bitmap_test(uint8_t *bitmap, uint32_t idx)
{
    return (bitmap[idx >> 3] >> (idx & 7)) & 1;
}

static inline void bitmap_set(uint8_t *bitmap, uint32_t idx)
{
    bitmap[idx >> 3] |= (1u << (idx & 7));
}

static inline void bitmap_clear(uint8_t *bitmap, uint32_t idx)
{
    bitmap[idx >> 3] &= ~(1u << (idx & 7));
}

static inline int inode_is_dir(const inode_t *inode)
{
    return (inode->mode & S_IFDIR) != 0;
}

static void format_perm(uint16_t mode, char out[11])
{
    out[0] = (mode & S_IFDIR) ? 'd' : '-';
    const char bits[3] = {'r', 'w', 'x'};
    for (int i = 0; i < 9; ++i) {
        out[i + 1] = (mode & (1u << (8 - i))) ? bits[i % 3] : '-';
    }
    out[10] = '\0';
}

static inline uint32_t data_block_to_lba(uint32_t data_block_idx)
{
    return superblock.start_sector + superblock.data_offset +
           data_block_idx * SECTORS_PER_BLOCK;
}

static int sd_read_sectors(uint32_t lba, uint32_t count, void *buf)
{
    return bios_sd_read((unsigned long)kva2pa((uintptr_t)buf), count, lba);
}

static int sd_write_sectors(uint32_t lba, uint32_t count, const void *buf)
{
    return bios_sd_write((unsigned long)kva2pa((uintptr_t)buf), count, lba);
}

static int read_superblock(superblock_t *sb)
{
    uint8_t sector_buf[SECTOR_SIZE];
    int ret = sd_read_sectors(FS_START_SECTOR, 1, sector_buf);
    if (ret) {
        FS_LOG("read_superblock: sd_read fail ret=%d\n", ret);
        return -1;
    }
    memcpy((uint8_t *)sb, sector_buf, sizeof(superblock_t));
    return 0;
}

static int write_superblock(const superblock_t *sb)
{
    uint8_t sector_buf[SECTOR_SIZE];
    memset(sector_buf, 0, sizeof(sector_buf));
    memcpy(sector_buf, (uint8_t *)sb, sizeof(superblock_t));
    int ret = sd_write_sectors(FS_START_SECTOR, 1, sector_buf);
    if (ret) {
        FS_LOG("write_superblock: sd_write fail ret=%d\n", ret);
    }
    return ret;
}

static int read_block_bitmap(void)
{
    uint32_t sectors = BLOCK_MAP_BLOCKS * SECTORS_PER_BLOCK;
    return sd_read_sectors(superblock.start_sector + superblock.block_map_offset,
                           sectors, block_bitmap);
}

static int write_block_bitmap(void)
{
    uint32_t sectors = BLOCK_MAP_BLOCKS * SECTORS_PER_BLOCK;
    return sd_write_sectors(superblock.start_sector + superblock.block_map_offset,
                            sectors, block_bitmap);
}

static int read_inode_bitmap(void)
{
    uint32_t sectors = INODE_MAP_BLOCKS * SECTORS_PER_BLOCK;
    return sd_read_sectors(superblock.start_sector + superblock.inode_map_offset,
                           sectors, inode_bitmap);
}

static int write_inode_bitmap(void)
{
    uint32_t sectors = INODE_MAP_BLOCKS * SECTORS_PER_BLOCK;
    return sd_write_sectors(superblock.start_sector + superblock.inode_map_offset,
                            sectors, inode_bitmap);
}

static int read_inode_table(void)
{
    uint32_t sectors = INODE_TABLE_BLOCKS * SECTORS_PER_BLOCK;
    return sd_read_sectors(superblock.start_sector + superblock.inode_offset,
                           sectors, inode_table);
}

static int write_inode_table(void)
{
    uint32_t sectors = INODE_TABLE_BLOCKS * SECTORS_PER_BLOCK;
    return sd_write_sectors(superblock.start_sector + superblock.inode_offset,
                            sectors, inode_table);
}

static int read_data_block(uint32_t data_block_idx, void *buf)
{
    if (data_block_idx >= superblock.total_block_num) {
        return -1;
    }
    return sd_read_sectors(data_block_to_lba(data_block_idx), SECTORS_PER_BLOCK, buf);
}

static int write_data_block(uint32_t data_block_idx, const void *buf)
{
    if (data_block_idx >= superblock.total_block_num) {
        return -1;
    }
    return sd_write_sectors(data_block_to_lba(data_block_idx), SECTORS_PER_BLOCK, buf);
}

static int alloc_block(void)
{
    // Reserve block 0 so that "0" can keep meaning "unused" in pointers
    for (uint32_t i = 1; i < superblock.total_block_num; ++i) {
        if (!bitmap_test(block_bitmap, i)) {
            bitmap_set(block_bitmap, i);
            return i;
        }
    }
    return -1;
}

static void free_block(uint32_t idx)
{
    if (idx < superblock.total_block_num) {
        bitmap_clear(block_bitmap, idx);
    }
}

static int alloc_inode(void)
{
    for (uint32_t i = 0; i < superblock.total_inode_num; ++i) {
        if (!bitmap_test(inode_bitmap, i)) {
            bitmap_set(inode_bitmap, i);
            return i;
        }
    }
    return -1;
}

static void free_inode(uint32_t ino)
{
    if (ino < superblock.total_inode_num) {
        bitmap_clear(inode_bitmap, ino);
    }
}

static void reset_metadata(void)
{
    memset(block_bitmap, 0, sizeof(block_bitmap));
    memset(inode_bitmap, 0, sizeof(inode_bitmap));
    memset(inode_table, 0, sizeof(inode_table));
}

static void setup_superblock_defaults(void)
{
    superblock.magic = SUPERBLOCK_MAGIC;
    superblock.fs_size = FS_SIZE_BYTES;
    superblock.start_sector = FS_START_SECTOR;
    superblock.block_map_offset = SUPERBLOCK_BLOCKS * SECTORS_PER_BLOCK;
    superblock.inode_map_offset = superblock.block_map_offset + BLOCK_MAP_BLOCKS * SECTORS_PER_BLOCK;
    superblock.inode_offset = superblock.inode_map_offset + INODE_MAP_BLOCKS * SECTORS_PER_BLOCK;
    superblock.data_offset = superblock.inode_offset + INODE_TABLE_BLOCKS * SECTORS_PER_BLOCK;
    superblock.total_inode_num = INODE_NUM;
    superblock.total_block_num = DATA_BLOCKS;
    superblock.sz_inode = sizeof(inode_t);
    superblock.sz_dentry = sizeof(dentry_t);
}

static int flush_all_metadata(void)
{
    if (write_superblock(&superblock)) return -1;
    if (write_block_bitmap()) return -1;
    if (write_inode_bitmap()) return -1;
    if (write_inode_table()) return -1;
    return 0;
}

static int load_existing_fs(void)
{
    superblock_t ondisk;
    if (read_superblock(&ondisk) || ondisk.magic != SUPERBLOCK_MAGIC) {
        return -1;
    }

    superblock = ondisk;

    if (superblock.total_inode_num > INODE_NUM || superblock.total_block_num > DATA_BLOCKS) {
        printk("[fs] on-disk fs exceeds compiled limits.\n");
        return -1;
    }

    if (read_block_bitmap()) return -1;
    if (read_inode_bitmap()) return -1;
    if (read_inode_table()) return -1;

    set_cwd_ino(ROOT_INO);
    fs_ready = 1;
    return 0;
}

static int check_fs_ready(void)
{
    if (fs_ready) {
        return 0;
    }
    if (load_existing_fs() == 0) {
        return 0;
    }
    FS_LOG("superblock missing, formatting...\n");
    return do_mkfs();
}

static int write_directory_block(uint32_t block_idx, dentry_t *entries)
{
    return write_data_block(block_idx, entries);
}

static int read_directory_block(uint32_t block_idx, dentry_t *entries)
{
    return read_data_block(block_idx, entries);
}

static int find_dentry(uint32_t dir_ino, const char *name, dentry_t *out, uint32_t *blk_idx, uint32_t *pos_in_blk)
{
    inode_t *dir_inode = &inode_table[dir_ino];
    if (!inode_is_dir(dir_inode)) {
        return -1;
    }

    uint32_t entries = dir_inode->size / sizeof(dentry_t);
    uint32_t blk_needed = div_round_up_u32(entries, DENTRY_PER_BLOCK);
    static dentry_t buf[DENTRY_PER_BLOCK];

    for (uint32_t b = 0; b < blk_needed && b < N_DIRECT; ++b) {
        if (dir_inode->direct[b] == 0) {
            continue;
        }
        if (read_directory_block(dir_inode->direct[b], buf)) {
            return -1;
        }
        uint32_t limit = DENTRY_PER_BLOCK;
        if (b == blk_needed - 1) {
            uint32_t remain = entries - b * DENTRY_PER_BLOCK;
            if (remain < limit) limit = remain;
        }
        for (uint32_t i = 0; i < limit; ++i) {
            if (buf[i].name[0] != '\0' && strcmp(buf[i].name, name) == 0) {
                if (out) memcpy((uint8_t *)out, (uint8_t *)&buf[i], sizeof(dentry_t));
                if (blk_idx) *blk_idx = b;
                if (pos_in_blk) *pos_in_blk = i;
                return 0;
            }
        }
    }
    return -1;
}

static int find_name_by_ino(uint32_t dir_ino, uint32_t child_ino, char *name_out)
{
    inode_t *dir_inode = &inode_table[dir_ino];
    if (!inode_is_dir(dir_inode)) {
        return -1;
    }

    uint32_t entries = dir_inode->size / sizeof(dentry_t);
    uint32_t blk_needed = div_round_up_u32(entries, DENTRY_PER_BLOCK);
    static dentry_t buf[DENTRY_PER_BLOCK];

    for (uint32_t b = 0; b < blk_needed && b < N_DIRECT; ++b) {
        if (dir_inode->direct[b] == 0) continue;
        if (read_directory_block(dir_inode->direct[b], buf)) return -1;
        uint32_t limit = DENTRY_PER_BLOCK;
        if (b == blk_needed - 1) {
            uint32_t remain = entries - b * DENTRY_PER_BLOCK;
            if (remain < limit) limit = remain;
        }
        for (uint32_t i = 0; i < limit; ++i) {
            if (buf[i].ino == child_ino) {
                strncpy(name_out, buf[i].name, MAX_NAME_LEN);
                name_out[MAX_NAME_LEN] = '\0';
                return 0;
            }
        }
    }
    return -1;
}

static int add_dentry(uint32_t dir_ino, const char *name, uint32_t child_ino)
{
    inode_t *dir_inode = &inode_table[dir_ino];
    if (!inode_is_dir(dir_inode)) {
        return -1;
    }

    if (find_dentry(dir_ino, name, NULL, NULL, NULL) == 0) {
        return -1; // already exists
    }

    uint32_t entries = dir_inode->size / sizeof(dentry_t);
    uint32_t blk_needed = div_round_up_u32(entries, DENTRY_PER_BLOCK);
    static dentry_t buf[DENTRY_PER_BLOCK];

    // Try to reuse empty slots first
    for (uint32_t b = 0; b < blk_needed && b < N_DIRECT; ++b) {
        if (dir_inode->direct[b] == 0) continue;
        if (read_directory_block(dir_inode->direct[b], buf)) return -1;
        for (uint32_t i = 0; i < DENTRY_PER_BLOCK; ++i) {
            if (buf[i].name[0] == '\0') {
                buf[i].ino = child_ino;
                strncpy(buf[i].name, name, MAX_NAME_LEN);
                buf[i].name[MAX_NAME_LEN] = '\0';
                if (write_directory_block(dir_inode->direct[b], buf)) return -1;
                uint32_t new_entries = b * DENTRY_PER_BLOCK + i + 1;
                if (new_entries * sizeof(dentry_t) > dir_inode->size) {
                    dir_inode->size = new_entries * sizeof(dentry_t);
                }
                dir_inode->mtime = dir_inode->ctime = (uint32_t)get_timer();
                return 0;
            }
        }
    }

    // Append new entry
    uint32_t blk_idx = entries / DENTRY_PER_BLOCK;
    uint32_t pos = entries % DENTRY_PER_BLOCK;

    if (blk_idx >= N_DIRECT) {
        return -1; // directory too large for current implementation
    }

    if (pos == 0) {
        int new_block = alloc_block();
        if (new_block < 0) return -1;
        dir_inode->direct[blk_idx] = (uint32_t)new_block;
        dir_inode->blocks++;
        memset(buf, 0, sizeof(buf));
    } else {
        if (read_directory_block(dir_inode->direct[blk_idx], buf)) return -1;
    }

    buf[pos].ino = child_ino;
    strncpy(buf[pos].name, name, MAX_NAME_LEN);
    buf[pos].name[MAX_NAME_LEN] = '\0';

    if (write_directory_block(dir_inode->direct[blk_idx], buf)) return -1;

    dir_inode->size += sizeof(dentry_t);
    dir_inode->mtime = dir_inode->ctime = (uint32_t)get_timer();
    return 0;
}

static int remove_dentry(uint32_t dir_ino, const char *name)
{
    inode_t *dir_inode = &inode_table[dir_ino];
    if (!inode_is_dir(dir_inode)) {
        return -1;
    }

    uint32_t blk_idx = 0, pos = 0;
    static dentry_t buf[DENTRY_PER_BLOCK];
    if (find_dentry(dir_ino, name, NULL, &blk_idx, &pos)) {
        return -1;
    }

    if (read_directory_block(dir_inode->direct[blk_idx], buf)) return -1;
    buf[pos].ino = 0;
    buf[pos].name[0] = '\0';
    if (write_directory_block(dir_inode->direct[blk_idx], buf)) return -1;

    dir_inode->mtime = dir_inode->ctime = (uint32_t)get_timer();
    return 0;
}

static int directory_is_empty(uint32_t dir_ino)
{
    inode_t *dir_inode = &inode_table[dir_ino];
    if (!inode_is_dir(dir_inode)) {
        return 0;
    }

    uint32_t entries = dir_inode->size / sizeof(dentry_t);
    uint32_t blk_needed = div_round_up_u32(entries, DENTRY_PER_BLOCK);
    static dentry_t buf[DENTRY_PER_BLOCK];

    for (uint32_t b = 0; b < blk_needed && b < N_DIRECT; ++b) {
        if (dir_inode->direct[b] == 0) continue;
        if (read_directory_block(dir_inode->direct[b], buf)) return 0;
        uint32_t limit = DENTRY_PER_BLOCK;
        if (b == blk_needed - 1) {
            uint32_t remain = entries - b * DENTRY_PER_BLOCK;
            if (remain < limit) limit = remain;
        }
        for (uint32_t i = 0; i < limit; ++i) {
            if (buf[i].name[0] != '\0' && strcmp(buf[i].name, ".") != 0 && strcmp(buf[i].name, "..") != 0) {
                return 0;
            }
        }
    }
    return 1;
}

static int resolve_path(const char *path, uint32_t *ino_out)
{
    if (!path || !*path) {
        *ino_out = get_cwd_ino();
        return 0;
    }

    uint32_t cur = (path[0] == '/') ? ROOT_INO : get_cwd_ino();
    const char *p = path;
    char segment[MAX_NAME_LEN + 1];

    while (*p) {
        while (*p == '/') ++p;
        if (*p == '\0') break;
        const char *start = p;
        while (*p && *p != '/') ++p;
        uint32_t len = (uint32_t)(p - start);
        if (len == 0 || len > MAX_NAME_LEN) {
            return -1;
        }
        memcpy((uint8_t *)segment, (uint8_t *)start, len);
        segment[len] = '\0';

        if (strcmp(segment, ".") == 0) {
            continue;
        }
        if (strcmp(segment, "..") == 0) {
            dentry_t parent;
            if (find_dentry(cur, "..", &parent, NULL, NULL)) {
                return -1;
            }
            cur = parent.ino;
            continue;
        }

        dentry_t child;
        if (find_dentry(cur, segment, &child, NULL, NULL)) {
            return -1;
        }
        cur = child.ino;
    }

    *ino_out = cur;
    return 0;
}

static int split_parent_child(const char *path, uint32_t *parent_ino, char *leaf)
{
    if (!path || !*path) {
        return -1;
    }

    char buf[MAX_PATH_LEN + 1];
    strncpy(buf, path, MAX_PATH_LEN);
    buf[MAX_PATH_LEN] = '\0';

    int last_slash = -1;
    for (int i = 0; buf[i]; ++i) {
        if (buf[i] == '/') last_slash = i;
    }

    if (last_slash < 0) {
        // no slash -> parent is cwd
        if (strlen(buf) > MAX_NAME_LEN) return -1;
        strcpy(leaf, buf);
        *parent_ino = get_cwd_ino();
        return 0;
    }

    buf[last_slash] = '\0';
    const char *name = buf + last_slash + 1;
    if (*name == '\0' || strlen(name) > MAX_NAME_LEN) {
        return -1;
    }
    strcpy(leaf, name);

    // root path
    if (last_slash == 0) {
        *parent_ino = ROOT_INO;
        return 0;
    }

    uint32_t parent;
    if (resolve_path(buf, &parent)) return -1;
    *parent_ino = parent;
    return 0;
}

static void free_inode_blocks(inode_t *inode)
{
    static uint32_t tbl[PTRS_PER_BLOCK];
    static uint32_t tbl2[PTRS_PER_BLOCK];

    // direct
    for (int i = 0; i < N_DIRECT; ++i) {
        if (inode->direct[i]) {
            free_block(inode->direct[i]);
            inode->direct[i] = 0;
        }
    }

    // single indirect
    for (int i = 0; i < N_INDIRECT; ++i) {
        if (inode->indirect[i]) {
            if (read_data_block(inode->indirect[i], tbl) == 0) {
                for (uint32_t j = 0; j < PTRS_PER_BLOCK; ++j) {
                    if (tbl[j]) free_block(tbl[j]);
                }
            }
            free_block(inode->indirect[i]);
            inode->indirect[i] = 0;
        }
    }

    // double indirect (single level of doubly)
    for (int i = 0; i < N_D_INDIRECT; ++i) {
        if (inode->doubly_indirect[i]) {
            if (read_data_block(inode->doubly_indirect[i], tbl) == 0) {
                for (uint32_t j = 0; j < PTRS_PER_BLOCK; ++j) {
                    if (tbl[j]) {
                        if (read_data_block(tbl[j], tbl2) == 0) {
                            for (uint32_t k = 0; k < PTRS_PER_BLOCK; ++k) {
                                if (tbl2[k]) free_block(tbl2[k]);
                            }
                        }
                        free_block(tbl[j]);
                    }
                }
            }
            free_block(inode->doubly_indirect[i]);
            inode->doubly_indirect[i] = 0;
        }
    }

    inode->blocks = 0;
    inode->size = 0;
}

static int alloc_zero_block(void)
{
    int nb = alloc_block();
    if (nb < 0) return -1;
    static uint8_t zero[BLOCK_SIZE];
    if (write_data_block((uint32_t)nb, zero)) return -1;
    return nb;
}

static int get_data_block(inode_t *inode, uint32_t lbn, int alloc, uint32_t *blk_out)
{
    // lbn: logical block number within file
    uint32_t blk = 0;

    if (lbn < N_DIRECT) {
        if (inode->direct[lbn] == 0 && alloc) {
            int nb = alloc_zero_block();
            if (nb < 0) return -1;
            inode->direct[lbn] = (uint32_t)nb;
            inode->blocks++;
        }
        blk = inode->direct[lbn];
        if (blk_out) *blk_out = blk;
        return 0;
    }

    lbn -= N_DIRECT;

    // Single indirect
    static uint32_t single_tbl[PTRS_PER_BLOCK];
    static uint32_t double_tbl[PTRS_PER_BLOCK];
    uint32_t per = PTRS_PER_BLOCK;
    if (lbn < N_INDIRECT * per) {
        uint32_t which = lbn / per;
        uint32_t off = lbn % per;

        if (inode->indirect[which] == 0) {
            if (!alloc) { if (blk_out) *blk_out = 0; return 0; }
            int nb = alloc_zero_block();
            if (nb < 0) return -1;
            inode->indirect[which] = (uint32_t)nb;
            inode->blocks++;
        }

        if (read_data_block(inode->indirect[which], single_tbl)) return -1;

        blk = single_tbl[off];
        if (blk == 0 && alloc) {
            int nb = alloc_zero_block();
            if (nb < 0) return -1;
            blk = (uint32_t)nb;
            single_tbl[off] = blk;
            inode->blocks++;
            if (write_data_block(inode->indirect[which], single_tbl)) return -1;
        }

        if (blk_out) *blk_out = blk;
        return 0;
    }

    lbn -= N_INDIRECT * per;

    // Double indirect (only one)
    uint32_t per2 = per * per;
    if (lbn >= N_D_INDIRECT * per2) {
        return -1; // out of range
    }

    if (inode->doubly_indirect[0] == 0) {
        if (!alloc) { if (blk_out) *blk_out = 0; return 0; }
        int nb = alloc_zero_block();
        if (nb < 0) return -1;
        inode->doubly_indirect[0] = (uint32_t)nb;
        inode->blocks++;
    }

    if (read_data_block(inode->doubly_indirect[0], double_tbl)) return -1;

    uint32_t idx = lbn / per;
    uint32_t off = lbn % per;

    if (double_tbl[idx] == 0) {
        if (!alloc) { if (blk_out) *blk_out = 0; return 0; }
        int nb = alloc_zero_block();
        if (nb < 0) return -1;
        double_tbl[idx] = (uint32_t)nb;
        inode->blocks++;
        if (write_data_block(inode->doubly_indirect[0], double_tbl)) return -1;
    }

    if (read_data_block(double_tbl[idx], single_tbl)) return -1;

    blk = single_tbl[off];
    if (blk == 0 && alloc) {
        int nb = alloc_zero_block();
        if (nb < 0) return -1;
        blk = (uint32_t)nb;
        single_tbl[off] = blk;
        inode->blocks++;
        if (write_data_block(double_tbl[idx], single_tbl)) return -1;
    }

    if (blk_out) *blk_out = blk;
    return 0;
}

int do_mkfs(void)
{
    setup_superblock_defaults();
    reset_metadata();

    // Keep data block 0 unused to avoid confusing "block index 0" with "no block"
    bitmap_set(block_bitmap, 0);

    FS_LOG("mkfs: fs_size=%u start_sec=%u blk_map_off=%u ino_map_off=%u ino_off=%u data_off=%u\n",
           superblock.fs_size, superblock.start_sector, superblock.block_map_offset,
           superblock.inode_map_offset, superblock.inode_offset, superblock.data_offset);

    // 根目录 inode
    int root_ino = alloc_inode();
    if (root_ino != ROOT_INO) {
        // 理论上第一个 inode 应该就是 ROOT_INO
        return -1;
    }

    inode_t *root = &inode_table[root_ino];
    memset(root, 0, sizeof(*root));
    root->mode = S_IFDIR | 0755;
    root->nlinks = 2; // "." 和 ".."
    root->size = 2 * sizeof(dentry_t);
    root->atime = root->mtime = root->ctime = (uint32_t)get_timer();

    int blk = alloc_block();
    if (blk < 0) {
        return -1;
    }
    root->blocks = 1;
    root->direct[0] = (uint32_t)blk;

    dentry_t dentries[DENTRY_PER_BLOCK];
    memset(dentries, 0, sizeof(dentries));
    dentries[0].ino = root_ino;
    strcpy(dentries[0].name, ".");
    dentries[1].ino = root_ino;
    strcpy(dentries[1].name, "..");
    if (write_directory_block(root->direct[0], dentries)) {
        return -1;
    }

    if (flush_all_metadata()) {
        return -1;
    }

    set_cwd_ino(ROOT_INO);
    fs_ready = 1;

    printk("[mkfs] magic=0x%x, size=%u bytes, start=%u\n",
           superblock.magic, superblock.fs_size, superblock.start_sector);
    printk("[mkfs] block_map_off=%u, inode_map_off=%u, inode_off=%u, data_off=%u\n",
           superblock.block_map_offset, superblock.inode_map_offset,
           superblock.inode_offset, superblock.data_offset);
    printk("[mkfs] inode_size=%u, dentry_size=%u, data_blocks=%u, inode_num=%u\n",
           superblock.sz_inode, superblock.sz_dentry,
           superblock.total_block_num, superblock.total_inode_num);

    FS_LOG("mkfs done: magic=0x%x inode_size=%u dentry_size=%u data_blocks=%u inode_num=%u\n",
            superblock.magic, superblock.sz_inode, superblock.sz_dentry,
            superblock.total_block_num, superblock.total_inode_num);

    return 0;  // do_mkfs succeeds
}

int do_statfs(void)
{
    if (check_fs_ready()) return -1;

    uint32_t used_blocks = 0;
    uint32_t used_inodes = 0;
    for (uint32_t i = 0; i < superblock.total_block_num; ++i) {
        if (bitmap_test(block_bitmap, i)) ++used_blocks;
    }
    for (uint32_t i = 0; i < superblock.total_inode_num; ++i) {
        if (bitmap_test(inode_bitmap, i)) ++used_inodes;
    }

    printk("[statfs] magic=0x%x size=%uB start=%u\n", superblock.magic, superblock.fs_size, superblock.start_sector);
    printk("[statfs] data_offset=%u block_map=%u inode_map=%u inode_off=%u\n",
           superblock.data_offset, superblock.block_map_offset, superblock.inode_map_offset, superblock.inode_offset);
    printk("[statfs] blocks: total=%u used=%u free=%u\n",
           superblock.total_block_num, used_blocks, superblock.total_block_num - used_blocks);
    printk("[statfs] inodes: total=%u used=%u free=%u\n",
           superblock.total_inode_num, used_inodes, superblock.total_inode_num - used_inodes);
    
    FS_LOG("statfs: magic=0x%x size=%uB start=%u\n", superblock.magic, superblock.fs_size, superblock.start_sector);
    FS_LOG("statfs: data_off=%u block_map=%u inode_map=%u inode_off=%u\n",
        superblock.data_offset, superblock.block_map_offset, superblock.inode_map_offset, superblock.inode_offset);
    FS_LOG("statfs: blocks total=%u used=%u free=%u\n",
        superblock.total_block_num, used_blocks, superblock.total_block_num - used_blocks);
    FS_LOG("statfs: inodes total=%u used=%u free=%u\n",
        superblock.total_inode_num, used_inodes, superblock.total_inode_num - used_inodes);
    
    return 0;  // do_statfs succeeds
}

int do_cd(char *path)
{
    if (check_fs_ready()) return -1;
    if (!path || !*path) return -1;

    uint32_t target;
    if (resolve_path(path, &target)) {
        FS_LOG("cd: resolve fail path=%s\n", path);
        printk("cd: failed to access '%s'\n", path);
        return -1;
    }
    if (!inode_is_dir(&inode_table[target])) {
        FS_LOG("cd: target not dir path=%s ino=%u\n", path, target);
        printk("cd: '%s' is not a directory\n", path);
        return -1;
    }
    set_cwd_ino(target);
    FS_LOG("cd: path=%s -> ino=%u\n", path, target);
    return 0;  // do_cd succeeds
}

int do_mkdir(char *path)
{
    if (check_fs_ready()) return -1;
    if (!path || !*path) return -1;

    uint32_t parent_ino;
    char leaf[MAX_NAME_LEN + 1];
    if (split_parent_child(path, &parent_ino, leaf)) {
        FS_LOG("mkdir: parse fail path=%s\n", path);
        printk("mkdir: invalid path '%s'\n", path);
        return -1;
    }

    if (!inode_is_dir(&inode_table[parent_ino])) {
        FS_LOG("mkdir: parent not dir parent=%u path=%s\n", parent_ino, path);
        printk("mkdir: parent is not a directory\n");
        return -1;
    }
    if (find_dentry(parent_ino, leaf, NULL, NULL, NULL) == 0) {
        FS_LOG("mkdir: already exists parent=%u name=%s\n", parent_ino, leaf);
        printk("mkdir: '%s' already exists\n", path);
        return -1;
    }

    int new_ino = alloc_inode();
    if (new_ino < 0) {
        FS_LOG("mkdir: no free inode\n");
        printk("mkdir: no free inode\n");
        return -1;
    }

    int blk = alloc_block();
    if (blk < 0) {
        free_inode(new_ino);
        FS_LOG("mkdir: no free block\n");
        printk("mkdir: no free block\n");
        return -1;
    }

    inode_t *node = &inode_table[new_ino];
    memset(node, 0, sizeof(*node));
    node->mode = S_IFDIR | 0755;
    node->nlinks = 2;
    node->size = 2 * sizeof(dentry_t);
    node->blocks = 1;
    node->direct[0] = (uint32_t)blk;
    node->atime = node->mtime = node->ctime = (uint32_t)get_timer();

    dentry_t dentries[DENTRY_PER_BLOCK];
    memset(dentries, 0, sizeof(dentries));
    dentries[0].ino = new_ino;
    strcpy(dentries[0].name, ".");
    dentries[1].ino = parent_ino;
    strcpy(dentries[1].name, "..");
    if (write_directory_block(node->direct[0], dentries)) {
        FS_LOG("mkdir: write new dir block fail\n");
        printk("mkdir: failed to create '%s': error writing new dir block\n", path);
        return -1;
    }

    if (add_dentry(parent_ino, leaf, (uint32_t)new_ino)) {
        FS_LOG("mkdir: add dentry fail parent=%u name=%s\n", parent_ino, leaf);
        printk("mkdir: failed to create '%s': error adding entry\n", path);
        return -1;
    }

    inode_t *parent = &inode_table[parent_ino];
    parent->nlinks += 1;
    parent->mtime = parent->ctime = (uint32_t)get_timer();

    if (flush_all_metadata()) {
        FS_LOG("mkdir: flush metadata fail\n");
        printk("mkdir: flush metadata fail\n");
        return -1;
    }
    FS_LOG("mkdir: ok parent=%u name=%s ino=%d blk=%d\n", parent_ino, leaf, new_ino, blk);
    return 0;  // do_mkdir succeeds
}

int do_rmdir(char *path)
{
    if (check_fs_ready()) return -1;
    if (!path || !*path) return -1;

    uint32_t target;
    if (resolve_path(path, &target)) {
        FS_LOG("rmdir: resolve fail path=%s\n", path);
        printk("rmdir: failed to remove '%s': no such directory\n", path);
        return -1;
    }
    if (target == ROOT_INO) {
        FS_LOG("rmdir: attempt remove root\n");
        printk("rmdir: can't remove root\n", path);
        return -1; // can't remove root
    }

    inode_t *inode = &inode_table[target];
    if (!inode_is_dir(inode)) {
        FS_LOG("rmdir: not dir path=%s ino=%u\n", path, target);
        printk("rmdir: failed to remove '%s': not a directory\n", path);
        return -1;
    }
    if (!directory_is_empty(target)) {
        FS_LOG("rmdir: not empty path=%s ino=%u\n", path, target);
        printk("rmdir: failed to remove '%s': directory not empty\n", path);
        return -1;
    }

    // remove from parent
    uint32_t parent_ino;
    char leaf[MAX_NAME_LEN + 1];
    if (split_parent_child(path, &parent_ino, leaf)) {
        FS_LOG("rmdir: parse fail path=%s\n", path);
        printk("rmdir: invalid path '%s'\n", path);
        return -1;
    }
    if (remove_dentry(parent_ino, leaf)) {
        FS_LOG("rmdir: remove dentry fail parent=%u name=%s\n", parent_ino, leaf);
        printk("rmdir: failed to remove '%s': internal error\n", path);
        return -1;
    }

    inode_t *parent = &inode_table[parent_ino];
    if (parent->nlinks > 0) parent->nlinks -= 1;
    parent->mtime = parent->ctime = (uint32_t)get_timer();

    free_inode_blocks(inode);
    free_inode(target);

    if (flush_all_metadata()) {
        FS_LOG("rmdir: flush metadata fail\n");
        printk("rmdir: flush metadata fail\n");
        return -1;
    }
    FS_LOG("rmdir: ok parent=%u name=%s ino=%u\n", parent_ino, leaf, target);
    return 0;  // do_rmdir succeeds
}

int do_ls(char *path, int option)
{
    if (check_fs_ready()) return -1;

    uint32_t target = get_cwd_ino();
    const char *display = path;
    if (path && *path) {
        if (resolve_path(path, &target)) {
            FS_LOG("ls: resolve fail path=%s\n", path ? path : "");
            printk("ls: failed to access '%s': no such file or directory\n", path ? path : "");
            return -1;
        }
    }

    inode_t *inode = &inode_table[target];
    int show_all = (option & LS_OPT_ALL) != 0;
    int long_fmt = (option & LS_OPT_LONG) != 0;

    if (!inode_is_dir(inode)) {
        const char *name = display && *display ? display : "";
        const char *slash = NULL;
        for (const char *p = display; p && *p; ++p) {
            if (*p == '/') slash = p;
        }
        if (slash) name = slash + 1;
        if (!show_all && name[0] == '.') return 0;

        if (long_fmt) {
            char perm[11];
            format_perm(inode->mode, perm);
            printk("%s %u %u %s\n", perm, inode->nlinks, inode->size, name);
        } else {
            printk("%s\n", name);
        }
        FS_LOG("ls: file path=%s ino=%u\n", path ? path : "", target);
        return 0;
    }

    // directory listing

    int count = 0;

    uint32_t entries = inode->size / sizeof(dentry_t);
    uint32_t blk_needed = div_round_up_u32(entries, DENTRY_PER_BLOCK);
    static dentry_t buf[DENTRY_PER_BLOCK];

    FS_LOG("ls: dir_ino=%u entries=%u blocks=%u cwd=%u\n", target, entries, blk_needed, get_cwd_ino());

    for (uint32_t b = 0; b < blk_needed && b < N_DIRECT; ++b) {
        if (inode->direct[b] == 0) continue;
        if (read_directory_block(inode->direct[b], buf)) {
            printk("ls: I/O error\n");
            return -1;
        }
        uint32_t limit = DENTRY_PER_BLOCK;
        if (b == blk_needed - 1) {
            uint32_t remain = entries - b * DENTRY_PER_BLOCK;
            if (remain < limit) limit = remain;
        }
        for (uint32_t i = 0; i < limit; ++i) {
            if (buf[i].name[0] == '\0') continue;
            if (!show_all && buf[i].name[0] == '.') continue;

            if (long_fmt) {
                inode_t *child = &inode_table[buf[i].ino];
                char perm[11];
                format_perm(child->mode, perm);
                printk("%s %u %u %s\n", perm, child->nlinks, child->size, buf[i].name);
            } else {
                printk("%s   ", buf[i].name);
                if (++count % 6 == 0)
                    printk("\n");
            }
        }
    }

    if (!long_fmt && count) printk("\n");

    FS_LOG("ls: done dir_ino=%u\n", target);

    return 0;  // do_ls succeeds
}

int do_pwd(void)
{
    if (check_fs_ready()) return -1;

    uint32_t cur = get_cwd_ino();
    if (cur == ROOT_INO) {
        printk("/\n");
        return 0;
    }

    // Collect path components in reverse
    char components[32][MAX_NAME_LEN + 1];
    int depth = 0;

    while (cur != ROOT_INO && depth < 32) {
        dentry_t parent;
        if (find_dentry(cur, "..", &parent, NULL, NULL)) {
            FS_LOG("pwd: cannot find .. for ino=%u\n", cur);
            return -1;
        }

        if (find_name_by_ino(parent.ino, cur, components[depth])) {
            FS_LOG("pwd: cannot find name for parent=%u child=%u\n", parent.ino, cur);
            return -1;
        }

        cur = parent.ino;
        depth++;
    }

    if (cur != ROOT_INO) {
        FS_LOG("pwd: depth overflow\n");
        return -1; // exceeded max depth
    }

    printk("/");
    for (int i = depth - 1; i >= 0; --i) {
        printk("%s", components[i]);
        if (i != 0) printk("/");
    }
    printk("\n");
    return 0;
}

int do_open(char *path, int mode)
{
    // TODO [P6-task2]: Implement do_open
    if (check_fs_ready()) return -1;
    if (!path || !*path) return -1;
    if (mode != O_RDONLY && mode != O_WRONLY && mode != O_RDWR) return -1;

    uint32_t ino;
    int existed = (resolve_path(path, &ino) == 0);

    if (!existed) {
        // try create
        uint32_t parent;
        char leaf[MAX_NAME_LEN + 1];
        if (split_parent_child(path, &parent, leaf)) return -1;
        if (!inode_is_dir(&inode_table[parent])) return -1;
        if (find_dentry(parent, leaf, NULL, NULL, NULL) == 0) return -1;

        int new_ino = alloc_inode();
        if (new_ino < 0) return -1;

        inode_t *node = &inode_table[new_ino];
        memset(node, 0, sizeof(*node));
        node->mode = S_IFREG | 0644;
        node->nlinks = 1;
        node->size = 0;
        node->blocks = 0;
        node->atime = node->mtime = node->ctime = (uint32_t)get_timer();

        if (add_dentry(parent, leaf, (uint32_t)new_ino)) {
            free_inode(new_ino);
            return -1;
        }

        if (flush_all_metadata()) return -1;
        ino = (uint32_t)new_ino;
    } else {
        if (inode_is_dir(&inode_table[ino])) return -1;
    }

    int fd = -1;
    for (int i = 0; i < NUM_FDESCS; ++i) {
        if (!fdesc_array[i].used) { fd = i; break; }
    }
    if (fd < 0) return -1;

    fdesc_array[fd].used = 1;
    fdesc_array[fd].flags = mode;
    fdesc_array[fd].ino = ino;
    fdesc_array[fd].roffset = 0;
    fdesc_array[fd].woffset = 0;
    inode_table[ino].atime = (uint32_t)get_timer();
    write_inode_table();
    return fd;  // return the id of file descriptor
}

int do_read(int fd, char *buff, int length)
{
    // TODO [P6-task2]: Implement do_read
    if (check_fs_ready()) return -1;
    if (fd < 0 || fd >= NUM_FDESCS || !fdesc_array[fd].used) return -1;
    if (fdesc_array[fd].flags == O_WRONLY) return -1;
    if (length <= 0 || !buff) return 0;

    inode_t *inode = &inode_table[fdesc_array[fd].ino];
    uint32_t offset = fdesc_array[fd].roffset;
    if (offset >= inode->size) return 0;

    uint32_t remain = inode->size - offset;
    uint32_t to_read = length < (int)remain ? length : (int)remain;
    uint32_t done = 0;
    static uint8_t blkbuf[BLOCK_SIZE];

    while (done < to_read) {
        uint32_t blk_idx = offset / BLOCK_SIZE;
        uint32_t blk_off = offset % BLOCK_SIZE;
        uint32_t chunk = to_read - done;
        uint32_t space = BLOCK_SIZE - blk_off;
        if (chunk > space) chunk = space;

        uint32_t blk_no = 0;
        if (get_data_block(inode, blk_idx, 0, &blk_no)) break;

        if (blk_no != 0) {
            if (read_data_block(blk_no, blkbuf)) break;
            memcpy((uint8_t *)buff + done, blkbuf + blk_off, chunk);
        } else {
            memset((uint8_t *)buff + done, 0, chunk);
        }

        offset += chunk;
        done += chunk;
    }

    fdesc_array[fd].roffset = offset;
    inode->atime = (uint32_t)get_timer();
    write_inode_table();
    return (int)done;  // return the length of trully read data
}

int do_write(int fd, char *buff, int length)
{
    // TODO [P6-task2]: Implement do_write
    if (check_fs_ready()) return -1;
    if (fd < 0 || fd >= NUM_FDESCS || !fdesc_array[fd].used) return -1;
    int flags = fdesc_array[fd].flags;
    if (flags == O_RDONLY) return -1;
    if (length <= 0 || !buff) return 0;

    inode_t *inode = &inode_table[fdesc_array[fd].ino];
    uint32_t offset = fdesc_array[fd].woffset;
    uint32_t done = 0;
    static uint8_t blkbuf[BLOCK_SIZE];

    while (done < (uint32_t)length) {
        uint32_t blk_idx = offset / BLOCK_SIZE;
        uint32_t blk_off = offset % BLOCK_SIZE;
        uint32_t chunk = (uint32_t)length - done;
        uint32_t space = BLOCK_SIZE - blk_off;
        if (chunk > space) chunk = space;

        uint32_t blk_no = 0;
        if (get_data_block(inode, blk_idx, 1, &blk_no) || blk_no == 0) break;

        if (blk_off != 0 || chunk != BLOCK_SIZE) {
            if (read_data_block(blk_no, blkbuf)) break;
        } else {
            memset(blkbuf, 0, BLOCK_SIZE);
        }

        memcpy(blkbuf + blk_off, (uint8_t *)buff + done, chunk);
        if (write_data_block(blk_no, blkbuf)) break;

        offset += chunk;
        done += chunk;
    }

    if (offset > inode->size) inode->size = offset;
    inode->mtime = inode->ctime = (uint32_t)get_timer();
    fdesc_array[fd].woffset = offset;

    write_block_bitmap();
    write_inode_table();
    return (int)done;  // return the length of trully written data
}

int do_close(int fd)
{
    // TODO [P6-task2]: Implement do_close
    if (fd < 0 || fd >= NUM_FDESCS) return -1;
    if (!fdesc_array[fd].used) return -1;
    fdesc_array[fd].used = 0;
    fdesc_array[fd].roffset = 0;
    fdesc_array[fd].woffset = 0;
    return 0;  // do_close succeeds
}

int do_ln(char *src_path, char *dst_path)
{
    // TODO [P6-task2]: Implement do_ln
    if (check_fs_ready()) return -1;
    if (!src_path || !dst_path) return -1;

    uint32_t src;
    if (resolve_path(src_path, &src)) return -1;
    if (inode_is_dir(&inode_table[src])) return -1;

    uint32_t parent;
    char leaf[MAX_NAME_LEN + 1];
    if (split_parent_child(dst_path, &parent, leaf)) return -1;
    if (!inode_is_dir(&inode_table[parent])) return -1;
    if (find_dentry(parent, leaf, NULL, NULL, NULL) == 0) return -1;

    if (add_dentry(parent, leaf, src)) return -1;
    inode_table[src].nlinks += 1;
    inode_table[src].ctime = (uint32_t)get_timer();
    if (flush_all_metadata()) return -1;
    return 0;  // do_ln succeeds 
}

int do_rm(char *path)
{
    // TODO [P6-task2]: Implement do_rm
    if (check_fs_ready()) return -1;
    if (!path || !*path) return -1;

    uint32_t target;
    if (resolve_path(path, &target)) return -1;
    if (inode_is_dir(&inode_table[target])) return -1;

    uint32_t parent;
    char leaf[MAX_NAME_LEN + 1];
    if (split_parent_child(path, &parent, leaf)) return -1;
    if (remove_dentry(parent, leaf)) return -1;

    inode_t *inode = &inode_table[target];
    if (inode->nlinks > 0) inode->nlinks -= 1;
    if (inode->nlinks == 0) {
        free_inode_blocks(inode);
        free_inode(target);
        memset(inode, 0, sizeof(*inode));
    }
    inode->ctime = (uint32_t)get_timer();
    write_block_bitmap();
    write_inode_bitmap();
    write_inode_table();
    return 0;  // do_rm succeeds 
}

int do_lseek(int fd, int offset, int whence)
{
    // TODO [P6-task2]: Implement do_lseek
    if (fd < 0 || fd >= NUM_FDESCS || !fdesc_array[fd].used) return -1;
    inode_t *inode = &inode_table[fdesc_array[fd].ino];
    uint32_t roff = fdesc_array[fd].roffset;
    uint32_t woff = fdesc_array[fd].woffset;

    int64_t base = 0;
    if (whence == SEEK_SET) base = 0;
    else if (whence == SEEK_CUR) base = (int64_t)((roff > woff) ? roff : woff);
    else if (whence == SEEK_END) base = (int64_t)inode->size;
    else return -1;

    int64_t noff = base + offset;
    if (noff < 0) return -1;
    fdesc_array[fd].roffset = (uint32_t)noff;
    fdesc_array[fd].woffset = (uint32_t)noff;
    return (int)noff;  // the resulting offset location from the beginning of the file
}
