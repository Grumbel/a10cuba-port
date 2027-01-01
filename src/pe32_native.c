/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

/*
 * Freestanding Linux/i386 PE32 loader bootstrap.
 *
 * Maps/copies original x86 machine code, applies HIGHLOW base relocations,
 * resolves imports between supplied PE modules and can enter synthetic test
 * images. It refuses to execute images with unresolved imports or a PE TLS
 * directory. Only a small single-thread Kernel32 subset (DLL lookup, dynamic
 * TLS, errors and private heaps) is implemented. This is NOT a Windows
 * process implementation: no PEB, TEB, SEH, CRT or COM startup yet.
 */

#include "pe32_link.h"
#include "pe32_win32.h"
#include "pe32_heap.h"
#include "pe32_dsound.h"
#include "pe32_proc.h"
#include "pe32_winmm.h"
#include "pe32_io.h"
#include "pe32_stubs.h"
#include "pe32_hud.h"
#include "pe32_panel.h"
#include "panel_frame.h"
#include "pe32_scene.h"
#include "arenas.h"
#include "pe32_arena.h"
#include "pe32_theater.h"
#include "pe32_user.h"
#include "pe32_wnd.h"
#include "pe32_ddraw.h"
#include "pe32_sys.h"
#include "screen_tiers.h"
#include "stereo.h"
#include "vr_protocol.h"
#include "live_frame.h"
#include "ui_layout.h"
#include "host_input.h"
#include "pe32_map.h"
#include "pe32_status.h"
#include "pe32_replay.h"

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef signed int s32;

static u32 read32(const u8 *data);

enum {
    SYS_FORK = 2, SYS_GETPID = 20, SYS_SOCKETCALL = 102, SYS_RT_SIGACTION = 174,
    SYS_READ = 3, SYS_WRITE = 4, SYS_OPEN = 5,
    SYS_CLOSE = 6, SYS_LSEEK = 19, SYS_OLD_MMAP = 90, SYS_NANOSLEEP = 162, SYS_CLOCK_GETTIME = 265, SYS_EXIT_GROUP = 252,
    SYS_MUNMAP = 91, SYS_SET_THREAD_AREA = 243, SYS_LLSEEK = 140, SYS_FSTAT64 = 197,
    SYS_OPENAT = 295, SYS_GETDENTS64 = 220,
    O_DIRECTORY = 00200000, O_NOFOLLOW = 00400000,
    O_CLOEXEC = 02000000, O_NONBLOCK = 00004000,
    PROT_READ = 1, PROT_WRITE = 2, PROT_EXEC = 4,
    MAP_SHARED = 1, MAP_PRIVATE = 2, MAP_ANONYMOUS = 0x20, MAP_FIXED_NOREPLACE = 0x100000,
    MAX_FILE_SIZE = 64 * 1024 * 1024,
    MAX_IMAGE_SIZE = 256 * 1024 * 1024
};

static s32 syscall1(u32 number, u32 a)
{
    s32 result;
    __asm__ volatile("int $0x80" : "=a"(result) : "0"(number), "b"(a) : "memory");
    return result;
}

static s32 syscall3(u32 number, u32 a, u32 b, u32 c)
{
    s32 result;
    __asm__ volatile("int $0x80" : "=a"(result)
                     : "0"(number), "b"(a), "c"(b), "d"(c) : "memory");
    return result;
}

static s32 syscall2(u32 number, u32 a, u32 b)
{
    s32 result;
    __asm__ volatile("int $0x80" : "=a"(result)
                     : "0"(number), "b"(a), "c"(b) : "memory");
    return result;
}

static s32 syscall4(u32 number, u32 a, u32 b, u32 c, u32 d)
{
    s32 result;
    __asm__ volatile("int $0x80" : "=a"(result)
                     : "0"(number), "b"(a), "c"(b), "d"(c), "S"(d)
                     : "memory");
    return result;
}

static s32 syscall5(u32 number, u32 a, u32 b, u32 c, u32 d, u32 e)
{
    s32 result;
    __asm__ volatile("int $0x80" : "=a"(result)
                     : "0"(number), "b"(a), "c"(b), "d"(c), "S"(d), "D"(e)
                     : "memory");
    return result;
}

/* Linux i386's old_mmap syscall accepts one pointer to six 32-bit words. */
static void *map_memory(u32 address, u32 length, u32 protection, u32 flags,
                        s32 fd)
{
    u32 args[6] = { address, length, protection, flags, (u32)fd, 0 };
    u32 result = (u32)syscall1(SYS_OLD_MMAP, (u32)args);
    return result >= (u32)-4095 ? (void *)0 : (void *)result;
}

/* The game compares pointers to things that are gone with those to new ones, so
 * where the heap puts them is part of a flight. Give it addresses of its own, the
 * same in every run, or replays would sometimes differ. */
#define HEAP_BASE 0x20000000u
#define HEAP_GRANULE 0x10000u
enum { HEAP_GRANULES = 0x5000 };

static u8 heap_used[HEAP_GRANULES];
static u32 heap_first;          /* no free granule before this one */

static void *map_heap_pages(u32 size)
{
    u32 count = (size + HEAP_GRANULE - 1) / HEAP_GRANULE, free = 0;
    while (heap_first < HEAP_GRANULES && heap_used[heap_first]) ++heap_first;
    for (u32 i = heap_first; i < HEAP_GRANULES; ++i) {
        free = heap_used[i] ? 0 : free + 1;
        if (free < count) continue;
        u32 first = i + 1 - count;
        u32 address = HEAP_BASE + first * HEAP_GRANULE;
        void *memory = map_memory(address, size, PROT_READ | PROT_WRITE,
                                  MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1);
        if ((u32)memory == address) {
            for (u32 k = 0; k < count; ++k) heap_used[first + k] = 1;
            return memory;
        }
        if (memory) (void)syscall2(SYS_MUNMAP, (u32)memory, size);
        heap_used[i] = 1;       /* somebody else is there */
        free = 0;
    }
    return map_memory(0, size, PROT_READ | PROT_WRITE,
                      MAP_PRIVATE | MAP_ANONYMOUS, -1);
}

static void unmap_heap_pages(void *memory, u32 size)
{
    u32 first = ((u32)memory - HEAP_BASE) / HEAP_GRANULE;
    (void)syscall2(SYS_MUNMAP, (u32)memory, size);
    if ((u32)memory < HEAP_BASE || first >= HEAP_GRANULES) return;
    for (u32 k = 0; k < (size + HEAP_GRANULE - 1) / HEAP_GRANULE; ++k)
        heap_used[first + k] = 0;
    if (first < heap_first) heap_first = first;
}

static void exit_process(u32 code)
{
    for (;;) {
        (void)syscall1(SYS_EXIT_GROUP, code);
    }
}

static void sleep_milliseconds(u32 milliseconds)
{
    u32 request[2] = { milliseconds / 1000, (milliseconds % 1000) * 1000000u };
    (void)syscall2(SYS_NANOSLEEP, (u32)request, 0);
}

/* Time spent paused, which the game must not notice. */
static u32 clock_paused;
/* A replay can run faster: when that began, and the clock then. */
static u32 clock_speed = 1, clock_since, clock_then;

static u32 real_milliseconds(void)
{
    u32 ts[2]; /* i386 timespec: 32-bit seconds and nanoseconds */
    if (syscall2(SYS_CLOCK_GETTIME, 1, (u32)ts) < 0) {
        return 0;
    }
    return ts[0] * 1000u + ts[1] / 1000000u;
}

static u32 fast_milliseconds(void)
{
    return clock_then + (real_milliseconds() - clock_since) * clock_speed;
}

static u32 monotonic_milliseconds(void)
{
    return fast_milliseconds() - clock_paused;
}

static void set_clock_speed(u32 speed)
{
    if (speed < 1 || speed > 16) return;
    clock_then = fast_milliseconds();
    clock_since = real_milliseconds();
    clock_speed = speed;
}

static s32 read_standard_fd(u32 fd, void *buffer, u32 count)
{
    return syscall3(SYS_READ, fd, (u32)buffer, count);
}

static s32 write_standard_fd(u32 fd, const void *buffer, u32 count)
{
    return syscall3(SYS_WRITE, fd, (u32)buffer, count);
}

static u32 string_length(const char *str)
{
    u32 n = 0;
    while (str[n]) {
        ++n;
    }
    return n;
}

static int strings_equal(const char *a, const char *b)
{
    while (*a && *b && *a == *b) {
        ++a;
        ++b;
    }
    return *a == *b;
}

static void print(const char *str)
{
    syscall3(SYS_WRITE, 1, (u32)str, string_length(str));
}

static void print_error(const char *str)
{
    syscall3(SYS_WRITE, 2, (u32)str, string_length(str));
}

static void print_hex(u32 value)
{
    static const char digits[] = "0123456789abcdef";
    char out[11] = "0x00000000";
    u32 i;
    for (i = 0; i < 8; ++i) {
        out[9 - i] = digits[value & 15];
        value >>= 4;
    }
    syscall3(SYS_WRITE, 1, (u32)out, 10);
}

static void print_decimal(u32 value)
{
    char out[11];
    u32 i = 11;
    do {
        out[--i] = '0' + (char)(value % 10);
        value /= 10;
    } while (value);
    syscall3(SYS_WRITE, 1, (u32)(out + i), 11 - i);
}

static int has_range(u32 length, u32 offset, u32 size)
{
    return offset <= length && size <= length - offset;
}

static u16 read16(const u8 *data)
{
    return (u16)(data[0] | ((u16)data[1] << 8));
}

static u32 read32(const u8 *data)
{
    return (u32)data[0] | ((u32)data[1] << 8) |
           ((u32)data[2] << 16) | ((u32)data[3] << 24);
}

static s32 type_standard_fd(u32 fd)
{
    /* Linux i386 fstat64 writes its stable kernel stat64 structure. Per
     * asm/stat.h, st_mode is the little-endian u32 at offset 16. 128 bytes
     * suffice for the 96-byte structure without linking 32-bit libc. */
    u8 stat_bytes[128];
    s32 result = syscall2(SYS_FSTAT64, fd, (u32)stat_bytes);
    u32 mode;
    if (result < 0) {
        return result;
    }
    mode = read32(stat_bytes + 16) & 0170000u;
    if (mode == 0020000u) { /* S_IFCHR */
        return PE32_FILE_TYPE_CHAR;
    }
    if (mode == 0010000u || mode == 0140000u) { /* FIFO or socket */
        return PE32_FILE_TYPE_PIPE;
    }
    if (mode == 0100000u || mode == 0040000u || mode == 0060000u) {
        /* Regular file, directory, block device. */
        return PE32_FILE_TYPE_DISK;
    }
    return PE32_FILE_TYPE_UNKNOWN;
}

static s32 open_game_path(const char *root, const char *relative,
                          int directory)
{
    /* Reject symlinks for every component. A game path cannot escape its
     * executable directory, even when a directory entry is a symlink.
     * Exact filename case is required until Win32 case folding is ported. */
    s32 fd = syscall3(SYS_OPEN, (u32)root,
                      O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC, 0);
    if (fd < 0) {
        return fd;
    }
    if (directory && relative[0] == '.' && !relative[1]) {
        return fd;
    }
    while (*relative) {
        char component[256];
        u32 count = 0, flags = O_NOFOLLOW | O_CLOEXEC;
        s32 next;
        while (*relative && *relative != '/') {
            if (count >= sizeof(component) - 1) {
                (void)syscall1(SYS_CLOSE, (u32)fd);
                return -36; /* ENAMETOOLONG */
            }
            component[count++] = *relative++;
        }
        component[count] = 0;
        if (*relative == '/') {
            flags |= O_DIRECTORY;
            ++relative;
        } else if (directory) {
            flags |= O_DIRECTORY;
        }
        next = syscall4(SYS_OPENAT, (u32)fd, (u32)component, flags, 0);
        (void)syscall1(SYS_CLOSE, (u32)fd);
        if (next < 0) {
            return next;
        }
        fd = next;
    }
    {
        u8 stat_bytes[128];
        s32 result = syscall2(SYS_FSTAT64, (u32)fd, (u32)stat_bytes);
        u32 desired = directory ? 0040000u : 0100000u;
        if (result < 0 || (read32(stat_bytes + 16) & 0170000u) != desired) {
            (void)syscall1(SYS_CLOSE, (u32)fd);
            return result < 0 ? result : -21; /* EISDIR/nonregular */
        }
    }
    return fd;
}

static s32 open_game_read(const char *root, const char *relative)
{
    return open_game_path(root, relative, 0);
}

static s32 open_game_directory(const char *root, const char *relative)
{
    return open_game_path(root, relative, 1);
}

static s32 close_game_fd(u32 fd)
{
    return syscall1(SYS_CLOSE, fd);
}

static s32 seek_game_fd(u32 fd, u32 low, u32 high, u32 method,
                        u32 *result_low, u32 *result_high)
{
    u32 position[2] = {0, 0};
    s32 result = syscall5(SYS_LLSEEK, fd, high, low, (u32)position, method);
    if (result >= 0) {
        *result_low = position[0];
        *result_high = position[1];
    }
    return result;
}

static s32 size_game_fd(u32 fd, u32 *low, u32 *high)
{
    u8 stat_bytes[128];
    s32 result = syscall2(SYS_FSTAT64, fd, (u32)stat_bytes);
    if (result >= 0) {
        /* Linux/i386 stat64: st_size starts at byte offset 44. */
        *low = read32(stat_bytes + 44);
        *high = read32(stat_bytes + 48);
    }
    return result;
}

static s32 stat_game_fd(u32 fd, struct pe32_io_stat *stat)
{
    u8 bytes[128];
    s32 result = syscall2(SYS_FSTAT64, fd, (u32)bytes);
    if (result < 0) {
        return result;
    }
    /* Linux/i386 stat64 in asm/stat.h: mode@16, nlink@20, size@44,
     * atime@64, mtime@72 and 64-bit inode@88. Time fields are seconds
     * and nanoseconds, not Windows FILETIME values. */
    stat->mode = read32(bytes + 16);
    stat->links = read32(bytes + 20);
    stat->size_low = read32(bytes + 44);
    stat->size_high = read32(bytes + 48);
    stat->inode_low = read32(bytes + 88);
    stat->inode_high = read32(bytes + 92);
    stat->access_seconds = read32(bytes + 64);
    stat->access_nanoseconds = read32(bytes + 68);
    stat->write_seconds = read32(bytes + 72);
    stat->write_nanoseconds = read32(bytes + 76);
    return 0;
}

static s32 next_game_directory(u32 directory_fd, char *name, u32 capacity,
                               struct pe32_io_stat *stat)
{
    /* Linux getdents64 advances to the end of the returned batch. On each
     * successful entry, seek back to that entry's d_off (its successor) so
     * the next call can resume without retaining a buffer across calls. */
    u8 records[1024];
    for (;;) {
        s32 length = syscall3(SYS_GETDENTS64, directory_fd,
                              (u32)records, sizeof(records));
        u32 offset = 0;
        if (length <= 0) {
            return length;
        }
        while (offset < (u32)length) {
            const u8 *record = records + offset;
            u32 record_length, filename_length = 0;
            s32 fd, result;
            if ((u32)length - offset < 20) {
                return -22; /* Invalid kernel dirent: EINVAL. */
            }
            record_length = read16(record + 16);
            if (record_length < 20 || record_length > (u32)length - offset) {
                return -22;
            }
            while (19 + filename_length < record_length &&
                   record[19 + filename_length]) {
                ++filename_length;
            }
            offset += record_length;
            if (19 + filename_length == record_length || !filename_length ||
                filename_length >= capacity ||
                (filename_length == 1 && record[19] == '.') ||
                (filename_length == 2 && record[19] == '.' && record[20] == '.')) {
                continue;
            }
            /* Skip known non-file types; the fstat64 check handles DT_UNKNOWN. */
            if (record[18] && record[18] != 4 && record[18] != 8) {
                continue;
            }
            for (u32 i = 0; i < filename_length; ++i) {
                name[i] = (char)record[19 + i];
            }
            name[filename_length] = 0;
            fd = syscall4(SYS_OPENAT, directory_fd, (u32)name,
                          O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK, 0);
            if (fd < 0) {
                continue; /* Unreadable entry or symlink: never follow it. */
            }
            result = stat_game_fd((u32)fd, stat);
            (void)syscall1(SYS_CLOSE, (u32)fd);
            if (result < 0 ||
                ((stat->mode & 0170000u) != 0100000u &&
                 (stat->mode & 0170000u) != 0040000u)) {
                continue;
            }
            {
                u32 position[2];
                result = syscall5(SYS_LLSEEK, directory_fd,
                                  read32(record + 12), read32(record + 8),
                                  (u32)position, 0);
            }
            return result < 0 ? result : 1;
        }
    }
}

static void write32(u8 *data, u32 value)
{
    data[0] = (u8)value;
    data[1] = (u8)(value >> 8);
    data[2] = (u8)(value >> 16);
    data[3] = (u8)(value >> 24);
}

static void copy_bytes(u8 *dst, const u8 *src, u32 size)
{
    u32 i;
    for (i = 0; i < size; ++i) {
        dst[i] = src[i];
    }
}

static const char *bounded_string(const u8 *image, u32 size, u32 rva)
{
    u32 i;
    if (rva >= size) {
        return (const char *)0;
    }
    for (i = rva; i < size; ++i) {
        if (!image[i]) {
            return (const char *)(image + rva);
        }
    }
    return (const char *)0;
}

static int apply_relocations(u8 *image, u32 size, u32 rva, u32 length,
                             u32 delta)
{
    u32 pos = 0;
    if (!rva || !length || !has_range(size, rva, length)) {
        print_error("PE32: relocated image has no valid relocation table\n");
        return 0;
    }
    while (pos < length) {
        u32 page, block_size, i;
        if (!has_range(length, pos, 8)) {
            return 0;
        }
        page = read32(image + rva + pos);
        block_size = read32(image + rva + pos + 4);
        if (block_size < 8 || block_size % 2 ||
            !has_range(length, pos, block_size)) {
            return 0;
        }
        for (i = 8; i < block_size; i += 2) {
            u16 item = read16(image + rva + pos + i);
            u32 type = item >> 12;
            u32 offset = item & 0xfff;
            u32 target;
            if (type == 0) { /* IMAGE_REL_BASED_ABSOLUTE: padding */
                continue;
            }
            if (type != 3 || page > size || offset > size - page) {
                print_error("PE32: unsupported or out-of-range base relocation\n");
                return 0;
            }
            target = page + offset;
            if (!has_range(size, target, 4)) {
                return 0;
            }
            write32(image + target, read32(image + target) + delta);
        }
        pos += block_size;
    }
    return 1;
}

static int inspect_imports(const u8 *image, u32 size, u32 rva, u32 length)
{
    u32 pos = 0, count = 0;
    if (!rva && !length) {
        print("Imports: none\n");
        return 0;
    }
    if (!rva || !length || !has_range(size, rva, length)) {
        return -1;
    }
    while (has_range(length, pos, 20)) {
        const u8 *entry = image + rva + pos;
        u32 original_thunk = read32(entry);
        u32 timestamp = read32(entry + 4);
        u32 forwarder = read32(entry + 8);
        u32 name_rva = read32(entry + 12);
        u32 first_thunk = read32(entry + 16);
        const char *name;
        if (!original_thunk && !timestamp && !forwarder && !name_rva &&
            !first_thunk) {
            print("Import DLLs: ");
            print_decimal(count);
            print("\n");
            return (int)count;
        }
        name = bounded_string(image, size, name_rva);
        if (!name || ++count > 128) {
            return -1;
        }
        print("  import: ");
        print(name);
        print("\n");
        pos += 20;
    }
    return -1; /* Missing terminating import descriptor. */
}

static int load_image(const u8 *file, u32 length, const char *path,
                      struct pe32_module *module)
{
    u32 pe, coff, opt, section_table, sections, opt_size;
    u32 preferred, image_size, headers_size, entry, import_rva, import_size;
    u32 reloc_rva, reloc_size, tls_rva, tls_size, base, i;
    u8 *image;
    int imported;

    if (!has_range(length, 0, 0x40) || read16(file) != 0x5a4d) {
        print_error("PE32: missing MZ header\n");
        return 1;
    }
    pe = read32(file + 0x3c);
    if (!has_range(length, pe, 24) || read32(file + pe) != 0x00004550) {
        print_error("PE32: invalid PE signature\n");
        return 1;
    }
    coff = pe + 4;
    sections = read16(file + coff + 2);
    opt_size = read16(file + coff + 16);
    opt = pe + 24;
    if (read16(file + coff) != 0x014c || !sections || sections > 96 ||
        opt_size < 96 || !has_range(length, opt, opt_size) ||
        read16(file + opt) != 0x010b) {
        print_error("PE32: expected an i386 PE32 image\n");
        return 1;
    }
    section_table = opt + opt_size;
    if (!has_range(length, section_table, sections * 40)) {
        print_error("PE32: truncated section table\n");
        return 1;
    }
    entry = read32(file + opt + 16);
    preferred = read32(file + opt + 28);
    image_size = read32(file + opt + 56);
    headers_size = read32(file + opt + 60);
    if (!preferred || preferred % 4096 || !image_size ||
        image_size > MAX_IMAGE_SIZE || !has_range(image_size, 0, headers_size) ||
        !has_range(length, 0, headers_size) ||
        !has_range(image_size, entry, 1)) {
        print_error("PE32: invalid image base, sizes or entry RVA\n");
        return 1;
    }
    import_rva = import_size = reloc_rva = reloc_size = tls_rva = tls_size = 0;
    if (read32(file + opt + 92) >= 2 && opt_size >= 96 + 2 * 8) {
        import_rva = read32(file + opt + 96 + 8);
        import_size = read32(file + opt + 96 + 12);
    }
    if (read32(file + opt + 92) >= 6 && opt_size >= 96 + 6 * 8) {
        reloc_rva = read32(file + opt + 96 + 5 * 8);
        reloc_size = read32(file + opt + 100 + 5 * 8);
    }
    if (read32(file + opt + 92) >= 10 && opt_size >= 96 + 10 * 8) {
        tls_rva = read32(file + opt + 96 + 9 * 8);
        tls_size = read32(file + opt + 100 + 9 * 8);
    }

    image = map_memory(preferred, image_size, PROT_READ | PROT_WRITE | PROT_EXEC,
                       MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1);
    if (!image) {
        image = map_memory(0, image_size, PROT_READ | PROT_WRITE | PROT_EXEC,
                           MAP_PRIVATE | MAP_ANONYMOUS, -1);
    }
    if (!image) {
        print_error("PE32: could not map image memory\n");
        return 1;
    }
    copy_bytes(image, file, headers_size);
    for (i = 0; i < sections; ++i) {
        const u8 *s = file + section_table + i * 40;
        u32 virtual_size = read32(s + 8);
        u32 rva = read32(s + 12);
        u32 raw_size = read32(s + 16);
        u32 raw_pos = read32(s + 20);
        u32 memory_size = virtual_size > raw_size ? virtual_size : raw_size;
        if (!has_range(image_size, rva, memory_size) ||
            !has_range(length, raw_pos, raw_size)) {
            print_error("PE32: section extends beyond file or image\n");
            return 1;
        }
        copy_bytes(image + rva, file + raw_pos, raw_size);
    }
    base = (u32)image;
    if (base != preferred &&
        !apply_relocations(image, image_size, reloc_rva, reloc_size,
                           base - preferred)) {
        print_error("PE32: image relocation failed\n");
        return 1;
    }
    print("PE32 i386: preferred=");
    print_hex(preferred);
    print(" mapped=");
    print_hex(base);
    print(" image_size=");
    print_decimal(image_size);
    print(" entry=");
    print_hex(base + entry);
    print("\n");
    imported = inspect_imports(image, image_size, import_rva, import_size);
    if (imported < 0) {
        print_error("PE32: invalid import directory\n");
        return 1;
    }
    if (tls_rva || tls_size) {
        print("TLS directory present; initialization is not implemented\n");
    }
    module->image = image;
    module->size = image_size;
    module->base = base;
    module->entry_rva = entry;
    module->export_rva = module->export_size = 0;
    if (read32(file + opt + 92) >= 1 && opt_size >= 96 + 1 * 8) {
        module->export_rva = read32(file + opt + 96);
        module->export_size = read32(file + opt + 100);
    }
    module->import_rva = import_rva;
    module->import_size = import_size;
    module->tls_rva = tls_rva;
    module->tls_size = tls_size;
    module->path = path;
    if (module->export_rva || module->export_size) {
        const char *name = pe32_export_module_name(module);
        if (!name) {
            print_error("PE32: invalid export directory/name\n");
            return 1;
        }
        print("  export module: ");
        print(name);
        print("\n");
    }
    return 0;
}

static int load_file(const char *path, struct pe32_module *module)
{
    s32 fd, end;
    const u8 *file;
    int status;
    fd = syscall3(SYS_OPEN, (u32)path, 0, 0);
    if (fd < 0) {
        print_error("PE32: cannot open image\n");
        return 1;
    }
    end = syscall3(SYS_LSEEK, (u32)fd, 0, 2);
    if (end < 0 || end > MAX_FILE_SIZE || end < 64) {
        print_error("PE32: invalid/oversized image file\n");
        syscall1(SYS_CLOSE, (u32)fd);
        return 1;
    }
    file = (const u8 *)map_memory(0, (u32)end, PROT_READ, MAP_PRIVATE, fd);
    syscall1(SYS_CLOSE, (u32)fd);
    if (!file) {
        print_error("PE32: could not map image file\n");
        return 1;
    }
    status = load_image(file, (u32)end, path, module);
    return status;
}

static void link_report(void *context, const char *dll, const char *name,
                        u32 ordinal, enum pe32_link_status status, u32 address)
{
    (void)context;
    if (status == PE32_LINK_OK) {
        print("  linked ");
    } else {
        print_error("PE32: missing or unsupported import (see stdout)\n");
        print("  unresolved ");
    }
    print(dll);
    print("!");
    if (name) {
        print(name);
    } else {
        print("#");
        print_decimal(ordinal);
    }
    if (status == PE32_LINK_OK) {
        print(" -> ");
        print_hex(address);
    } else if (status == PE32_LINK_FORWARDER) {
        print(" (forwarded export not implemented)");
    } else if (status == PE32_LINK_INVALID) {
        print(" (invalid PE export)");
    }
    print("\n");
}

/* Windows code addresses its thread block through fs: (SEH chain at fs:0,
 * stack bounds, self pointer, PEB). Give the guest a minimal one. */
static u32 fake_teb[1024] __attribute__((aligned(4096)));
static u32 fake_peb[256] __attribute__((aligned(16)));

static int install_teb(void)
{
    struct {
        u32 entry_number, base_addr, limit, flags;
    } desc;
    u32 stack_top;
    u32 selector;
    int result;
    __asm__ volatile("mov %%esp, %0" : "=r"(stack_top));
    fake_teb[0] = 0xffffffffu;                 /* end of SEH chain */
    fake_teb[1] = (stack_top + 0xfffu) & ~0xfffu;   /* stack base */
    fake_teb[2] = stack_top - 0x100000u;       /* stack limit */
    fake_teb[6] = (u32)fake_teb;               /* NT_TIB.Self */
    fake_teb[12] = (u32)fake_peb;              /* TEB.ProcessEnvironmentBlock */
    desc.entry_number = 0xffffffffu;
    desc.base_addr = (u32)fake_teb;
    desc.limit = sizeof fake_teb - 1;
    desc.flags = 1;                            /* seg_32bit, byte granular */
    result = (int)syscall3(SYS_SET_THREAD_AREA, (u32)&desc, 0, 0);
    if (result < 0) {
        return result;
    }
    selector = desc.entry_number * 8 + 3;
    __asm__ volatile("mov %0, %%fs" : : "r"((unsigned short)selector));
    return 0;
}

/* Headless output: write the primary surface as a binary PPM every so often. */
static const char *dump_frame_path;
static u32 present_count;

static void write_all(s32 fd, const void *data, u32 size)
{
    const char *p = data;
    while (size) {
        s32 n = syscall3(SYS_WRITE, (u32)fd, (u32)p, size);
        if (n <= 0) {
            return;
        }
        p += n;
        size -= (u32)n;
    }
}

static void dump_frame(const struct pe32_ddraw_frame *frame)
{
    pe32_wnd_refresh_cursor();
    static unsigned char row[4096 * 3];
    char header[32];
    u32 x, y, n = 0, v;
    s32 fd;
    if (!dump_frame_path || (present_count++ % 20) != 0 || frame->width > 4096) {
        return;
    }
    fd = syscall3(SYS_OPEN, (u32)dump_frame_path, 0x241, 0644);
    if (fd < 0) {
        return;
    }
    header[n++] = 'P'; header[n++] = '6'; header[n++] = '\n';
    for (v = frame->width, x = 1000000; x; x /= 10) {
        if (v / x || n > 3) { header[n++] = (char)('0' + v / x % 10); }
    }
    header[n++] = ' ';
    for (v = frame->height, x = 1000000, y = n; x; x /= 10) {
        if (v / x || n > y) { header[n++] = (char)('0' + v / x % 10); }
    }
    header[n++] = '\n'; header[n++] = '2'; header[n++] = '5'; header[n++] = '5';
    header[n++] = '\n';
    write_all(fd, header, n);
    for (y = 0; y < frame->height; y++) {
        for (x = 0; x < frame->width; x++) {
            u32 idx = frame->pixels[y * frame->pitch + x];
            const unsigned char *c = frame->palette ? frame->palette + idx * 4
                                                    : (const unsigned char *)0;
            row[x * 3] = c ? c[0] : (unsigned char)idx;
            row[x * 3 + 1] = c ? c[1] : (unsigned char)idx;
            row[x * 3 + 2] = c ? c[2] : (unsigned char)idx;
        }
        write_all(fd, row, frame->width * 3);
    }
    syscall3(SYS_CLOSE, (u32)fd, 0, 0);
}

/* SDL front end link: frames go out on frame_fd as {magic, width, height,
 * palette[256*4], pixels[width*height]}. See live_frame.h for the
 * optional GL extension. Cursor changes are
 * {0xa10f0003, kind, a} and, for a colour cursor, {height, hot_x, hot_y}
 * plus ARGB pixels. Input records {type, a, b, 0} arrive on input_fd. */
static s32 frame_fd = -1, input_fd = -1, audio_fd = -1;
static u32 audio_last_ms, audio_carry;
static s32 ui_result;
static int ui_ready;

/* Reserve a full-width DirectDraw surface once. The art stays centred on
 * it, while the 3D pixmap and the frame sent to SDL use only the active
 * centre strip. Commit a pending width at the start of a draw, never
 * while the game is submitting edges or between the two stereo passes. */
static struct {
    u32 width, pending, height, eyes;
} viewport;

static u32 view_inset(void)
{
    return viewport.width ? (A10_SCREEN_MAX_WIDTH - viewport.width) / 2 : 0;
}

static void request_screen(u32 width, u32 height)
{
    if (!width || !height) return;
    if (viewport.height && !pe32_replay_playing())
        viewport.pending = a10_view_width(width, height, viewport.height);
}

/* A10Cuba.exe knows two screen modes, 640x480 and 1024x768 (the "Screen Size"
 * choice of its Graphics dialog, stored as Video Mode). Retarget the second
 * one to any size A10Sim.dll can lay out by patching the immediates of the
 * mode constructor (FUN_0040d5a0) and of the EnumDisplayModes callback that
 * checks the mode is available (0x408bb0). */
struct screen_patch {
    u32 va, expect;
};

static const struct screen_patch screen_width_patches[] = {
    {0x40d60eu, 1024}, {0x408beau, 1024}};
static const struct screen_patch screen_height_patches[] = {
    {0x40d615u, 768}, {0x408bf9u, 768}};

static int apply_screen(struct pe32_module *exe, u32 width, u32 height)
{
    unsigned i;
    const u32 preferred = 0x400000u;
    if (width == 640 && height == 480) {
        pe32_sys_set_video_mode(1);
        return 0;
    }
    for (i = 0; i < 2; ++i) {
        u32 w = screen_width_patches[i].va - preferred;
        u32 h = screen_height_patches[i].va - preferred;
        if (w + 4 > exe->size || h + 4 > exe->size ||
            read32(exe->image + w) != screen_width_patches[i].expect ||
            read32(exe->image + h) != screen_height_patches[i].expect) {
            print_error("PE32: unexpected A10Cuba.exe, cannot change screen size\n");
            return -1;
        }
    }
    for (i = 0; i < 2; ++i) {
        write32(exe->image + screen_width_patches[i].va - preferred, width);
        write32(exe->image + screen_height_patches[i].va - preferred, height);
    }
    pe32_ddraw_add_display_mode(width, height);
    pe32_sys_set_video_mode(0);
    return 0;
}

/* Hor+ widescreen: A10Sim.dll derives the 3D focal length from the view
 * width alone (FUN_100393e0: focal = width * 0x12d8 >> 12), so a screen wider
 * than 4:3 zooms in instead of showing more. Replace that computation with a
 * call to focal_hook(), which scales the focal to keep the vertical field of
 * view of the original cockpit tier. */

static const u8 focal_code[62] = {
    0x0f, 0xbf, 0x4e, 0x16, 0x0f, 0xbf, 0x56, 0x12, 0x66, 0x8b, 0x44, 0x24,
    0x12, 0x2b, 0xca, 0x66, 0x89, 0x86, 0x78, 0x01, 0x00, 0x00, 0x8d, 0x14,
    0x89, 0x8b, 0xc1, 0x8d, 0x0c, 0x92, 0x8d, 0x04, 0xc8, 0x8d, 0x14, 0x40,
    0x8d, 0x04, 0xd5, 0x00, 0x00, 0x00, 0x00, 0x99, 0x66, 0x33, 0xdb, 0x81,
    0xe2, 0xff, 0x0f, 0x00, 0x00, 0x03, 0xc2, 0xc1, 0xf8, 0x0c, 0x66, 0x25,
    0xfc, 0xff};
#define FOCAL_CODE_VA 0x10039516u

/* Wide screens: the DLL lays out its 2D cockpit at the top left of its
 * screen. Hand it a centred rectangle the size of the cockpit art
 * (screens_hook), then widen the 3D view's pixmap and rect back to the whole
 * screen (focal_hook). The focal length stays that of the tier width, which
 * keeps the vertical FOV (Hor+). */
static s32 wide_margin, narrow_width;
static u32 (*install_screens)(u8 *descriptors);
static void (__attribute__((fastcall)) *reset_pixmap)(u8 *pixmap);
static void (__attribute__((fastcall)) *update_clip)(u8 *window);
static u8 wide_descriptors[5 * 0x11c];

static u32 __attribute__((cdecl, used)) screens_hook(u8 *descriptors)
{
    u32 i;
    for (i = 0; i < sizeof wide_descriptors; ++i) {
        wide_descriptors[i] = descriptors[i];
    }
    if (wide_margin > 0 && read32(wide_descriptors + 8)) {
        short *rect = (short *)(wide_descriptors + 0x10);   /* top, left, bottom, right */
        write32(wide_descriptors + 8, read32(wide_descriptors + 8) + (u32)wide_margin);
        rect[3] = (short)(rect[3] - 2 * wide_margin);
    }
    return install_screens(wide_descriptors);
}

static u8 *wide_pixmap;
static u32 *draw_target;   /* DAT_100b1a5c, the pixmap being drawn into */
static void (*draw_sprite)(u32 image, u32 clip, u32 base, u32 pitch, u32 pos);
static void (*tint_rect)(u32 start, u32 pitch, u32 width, u32 height);

/* Offset for 2D art drawn in cockpit coordinates into the current
 * target: the widened 3D pixmap starts margin pixels further left. */
static u32 target_margin(void)
{
    return wide_pixmap && *draw_target == (u32)(unsigned long)wide_pixmap
        ? (u32)wide_margin - view_inset() : 0;
}

/* The cockpit panel is drawn into the 3D view's pixmap, now widened. */
static void __attribute__((cdecl, used)) panel_hook(u32 image, u32 clip, u32 base,
                                                    u32 pitch, u32 pos)
{
    draw_sprite(image, clip, base + target_margin(), pitch, pos);
}

/* So is the semi-transparent glass behind the HUD (FUN_1000c240). */
static void __attribute__((cdecl, used)) tint_hook(u32 start, u32 pitch, u32 width,
                                                   u32 height)
{
    tint_rect(start + target_margin(), pitch, width, height);
}

static void (__attribute__((stdcall)) *process_event)(u32 a, u32 relock, u32 base, u32 pitch);
static u8 *sim_image;

/* A saved game is a copy of this process that waits on a socket until the
 * host sends its process number. The host has then ended the process that
 * went on. Other copies wait on the same socket and only look. */
static s32 state_fd = -1;
static int save_wanted;
static void (*state_loaded)(void);

enum { FILES = 64 };

static void wait_for_host(void)
{
    enum { CALL_RECV = 10, PEEK = 2 };
    u32 number = 0, self = (u32)syscall1(SYS_GETPID, 0);
    u32 args[4] = {(u32)state_fd, (u32)&number, sizeof number, PEEK};
    for (;;) {
        s32 n = syscall2(SYS_SOCKETCALL, CALL_RECV, (u32)args);
        if (n == -4) continue;                  /* interrupted */
        if (n != sizeof number) exit_process(0); /* the host is gone */
        if (number == self) break;
        sleep_milliseconds(10);
    }
    (void)syscall3(SYS_READ, (u32)state_fd, (u32)&number, sizeof number);
}

static void save_state(void)
{
    static s32 at[FILES];
    static const u32 ignore[5] = {1};           /* SIG_IGN */
    u32 header[3] = {STATE_MESSAGE, 0, 0}, since = monotonic_milliseconds();
    save_wanted = 0;
    /* The host ends copies; nothing should be left of them. */
    (void)syscall4(SYS_RT_SIGACTION, 17 /* SIGCHLD */, (u32)ignore, 0, 8);
    for (s32 fd = 8; fd < FILES; ++fd) at[fd] = syscall3(SYS_LSEEK, (u32)fd, 0, 1);
    for (;;) {
        s32 copy = state_fd < 0 ? -1 : syscall1(SYS_FORK, 0);
        if (copy) {
            header[2] = copy > 0 ? (u32)copy : 0;
            write_all(frame_fd, header, sizeof header);
            return;
        }
        wait_for_host();
        header[1] = (u32)syscall1(SYS_GETPID, 0);
        clock_paused += monotonic_milliseconds() - since;
        /* The copies share the positions in open files. */
        for (s32 fd = 8; fd < FILES; ++fd)
            if (at[fd] >= 0) (void)syscall3(SYS_LSEEK, (u32)fd, (u32)at[fd], 0);
        state_loaded();
        pe32_scene_reset();     /* the host has other meshes by now */
    }
}

/* SIM_ProcessEvent hands the DLL the locked surface every frame (relock);
 * keep the first screen on the centred cockpit, as screens_hook does, or
 * instruments laid out again (e.g. when the cockpit scrolls) land in the
 * margin. This is also the place between two steps of the simulation, for
 * the live map. */
static void __attribute__((stdcall, used)) event_hook(u32 a, u32 relock, u32 base,
                                                      u32 pitch)
{
    if (relock && wide_margin > 0) {
        base += (u32)wide_margin;
    }
    if (relock) {
        if (save_wanted) save_state();
        pe32_replay_orders();
        pe32_map_orders(sim_image);
        u32 width = pe32_replay_width();
        if (width) viewport.pending = width;
    }
    process_event(a, relock, base, pitch);
    if (relock && frame_fd >= 0) {
        u32 size;
        const u32 *report = pe32_map_report(sim_image, &size);
        if (report) write_all(frame_fd, report, size * sizeof *report);
        const u32 *status = pe32_status_step(sim_image, &size);
        if (status) write_all(frame_fd, status, size * sizeof *status);
        const u32 *entries, *message = pe32_replay_step(sim_image, &entries, &size);
        if (message) {
            write_all(frame_fd, message, REPLAY_HEAD * sizeof *message);
            write_all(frame_fd, entries, size * REPLAY_WORDS * sizeof *entries);
        }
    }
}

/* ...which also sets the 3D view's pixmap base (thiscall, one argument);
 * the widened pixmap starts at the left edge of the surface. */
static void __attribute__((fastcall, used)) pixmap_base_hook(u8 *pixmap, u32 unused,
                                                             u32 base)
{
    (void)unused;
    if (pixmap == wide_pixmap) {
        base -= (u32)wide_margin - view_inset();
    }
    write32(pixmap + 8, base);
}

static void swap_span_lists(u8 *pixmap)
{
    u32 t = read32(pixmap + 0x18);
    write32(pixmap + 0x18, read32(pixmap + 0x1c));
    write32(pixmap + 0x1c, t);
}

/* The filler only writes changed runs and XORs the HUD band. Keep its
 * previous spans aligned with the pixels already on the surface. Use the
 * idle list as scratch and clear newly exposed strips to index zero. */
static int resize_spans(u8 *p, s32 width, s32 delta)
{
    u32 *prev = (u32 *)read32(p + 0x1c);
    u32 *out = (u32 *)read32(p + 0x18);
    u32 *end = out + read16(p) * read16(p + 0x54);
    u8 *row = (u8 *)read32(p + 8);
    for (u32 y = 0; y < read16(p + 0xe); ++y) {
        u32 n = *prev++;
        if ((u32)(end - out) < n + 3) return 0;
        u32 *count = out++;
        if (delta > 0) {
            for (s32 x = 0; x < delta; ++x)
                row[x] = row[width - 1 - x] = 0;
            *out++ = (u32)delta << 16;
        }
        s32 left = 0;
        while (n--) {
            u32 run = *prev++;
            s32 right = (s32)(run >> 16) + delta;
            if (right > width) right = width;
            if (right <= left) continue;
            *out++ = ((u32)right << 16) | (u16)run;
            left = right;
        }
        if (left < width) *out++ = (u32)width << 16;
        *count = out - count - 1;
        row += read16(p + 0x48);
    }
    swap_span_lists(p);
    return 1;
}

/* The manager's rect (+0x10) is window 0's rect, relative to the
 * projection centre. Move the pixmap edges by equal amounts. Its pitch
 * (+0x48) and the position of the cockpit on the surface do not change. */
static void set_view_width(u8 *view, u8 *pixmap, s32 width, int preserve)
{
    short *rect = (short *)(view + 0x10);
    s32 delta = (width - (s32)read16(pixmap + 0x52)) / 2;
    if (!delta) return;
    write32(pixmap + 8, read32(pixmap + 8) - delta);
    write32(pixmap + 0x44, read32(pixmap + 0x44) - delta);
    *(short *)(pixmap + 0xc) = *(short *)(pixmap + 0x52) = (short)width;
    *(short *)(pixmap + 0x4c) -= delta;
    *(short *)(pixmap + 0x50) += delta;
    rect[1] -= delta;
    rect[3] += delta;
    update_clip(view + 6);
    if (preserve && resize_spans(pixmap, width, delta)) return;
    /* Both dirty-span histories must end at the new right edge. */
    reset_pixmap(pixmap);
    swap_span_lists(pixmap);
    reset_pixmap(pixmap);
    swap_span_lists(pixmap);
}

/* Called from the patched DLL during layout. Return the focal length
 * of the original art in AX even if the view has already been widened. */
static u32 __attribute__((cdecl, used)) focal_hook(u8 *view)
{
    short *rect = (short *)(view + 0x10);
    s32 width = (s32)rect[3] - (s32)rect[1];
    s32 active = viewport.width ? (s32)viewport.width : narrow_width + 2 * wide_margin;
    u8 *pixmap = (u8 *)(unsigned long)read32(view + 0x18);
    if (wide_margin > 0 && width == narrow_width && pixmap &&
        read16(pixmap + 0x52) == width) {
        wide_pixmap = pixmap;
        set_view_width(view, pixmap, active, 0);
    }
    if (wide_margin > 0 && width == active) width = narrow_width;
    s32 focal = width * 0x12d8;
    focal = (focal + (focal < 0 ? 0xfff : 0)) >> 12;
    return (u32)focal & ~3u;
}

static void resize_view(u8 *view)
{
    u8 *p = (u8 *)read32(view + 0x18);
    if (!p || p != wide_pixmap || !read32(p + 8) || !read16(p + 2) ||
        read16(view + 0x178) != 1) return;
    u8 *panel = (u8 *)read32(view + 0x4c);
    if (viewport.pending != viewport.width && read16(p + 0x52) == viewport.width) {
        viewport.width = viewport.pending;
        pe32_replay_set_width(viewport.width);
        set_view_width(view, p, (s32)viewport.width, !read16(p + 4));
        /* Reclip the panel mask (FUN_1000c090) without restarting the
         * two-frame instrument setup during a continuous drag. */
        if (!read16(p + 4) && panel && read16(panel + 4)) {
            typedef void (__attribute__((fastcall)) *panel_layout)(u8 *, u32, u8 *);
            panel_layout layout = (panel_layout)read32((u8 *)read32(panel) + 4);
            layout(panel, 0, view + 6);
        }
    }
    /* FUN_1007ce20 would shorten the view at the opaque part of the
     * panel, leaving the newly exposed margins empty below it. */
    if (panel) *(u16 *)(panel + 0x30) = 0;
}

static int install_focal_hook(struct pe32_module *dll, u32 width, u32 height)
{
    const u32 preferred = 0x10000000u;
    u32 rva = FOCAL_CODE_VA - preferred, i;
    u8 *code = dll->image + rva;
    u32 next;
    if (rva + sizeof focal_code > dll->size) {
        return -1;
    }
    for (i = 0; i < sizeof focal_code; ++i) {
        if (code[i] != focal_code[i]) {
            return -1;
        }
    }
    {
        u8 *event_call = dll->image + (0x100136b4u - preferred);
        if (event_call[0] != 0xe8 || read32(event_call + 1) != 0x10013510u - 0x100136b9u) {
            return -1;
        }
        sim_image = dll->image;
        process_event = (void (__attribute__((stdcall)) *)(u32, u32, u32, u32))
            (dll->image + (0x10013510u - preferred));
        write32(event_call + 1, (u32)event_hook - (u32)(event_call + 5));
    }
    wide_margin = (s32)a10_cockpit_margin(width, height);
    if (wide_margin > 0) {
        u8 *thunk = dll->image + (0x10007715u - preferred);
        u8 *panel_call = dll->image + (0x1000c477u - preferred);
        u8 *base_call = dll->image + (0x1001353au - preferred);
        u8 *tint_call = dll->image + (0x1000c2c0u - preferred);
        if (base_call[0] != 0xe8
                || tint_call[0] != 0xe8
                || read32(tint_call + 1) != 0x1000c2d0u - 0x1000c2c5u
                || read32(base_call + 1) != 0x1001c490u - 0x1001353fu
                || thunk[0] != 0xe8 || read32(thunk + 1) != 0x1003cdb0u - 0x1000771au
                || panel_call[0] != 0xe8
                || read32(panel_call + 1) != 0x100750e0u - 0x1000c47cu) {
            return -1;
        }
        install_screens = (u32 (*)(u8 *))(dll->image + (0x1003cdb0u - preferred));
        reset_pixmap = (void (__attribute__((fastcall)) *)(u8 *))
            (dll->image + (0x1001c620u - preferred));
        update_clip = (void (__attribute__((fastcall)) *)(u8 *))(dll->image + 0x297f0);
        write32(thunk + 1, (u32)screens_hook - (u32)(thunk + 5));
        draw_sprite = (void (*)(u32, u32, u32, u32, u32))
            (dll->image + (0x100750e0u - preferred));
        write32(panel_call + 1, (u32)panel_hook - (u32)(panel_call + 5));
        write32(base_call + 1, (u32)pixmap_base_hook - (u32)(base_call + 5));
        tint_rect = (void (*)(u32, u32, u32, u32))(dll->image + (0x1000c2d0u - preferred));
        write32(tint_call + 1, (u32)tint_hook - (u32)(tint_call + 5));
        draw_target = (u32 *)(dll->image + (0x100b1a5cu - preferred));
        narrow_width = (s32)width - 2 * wide_margin;
    }
    /* Keep mov ax,[esp+0x12] and mov [esi+0x178],ax from the original. */
    for (i = 0; i < 5; ++i) {
        code[i] = focal_code[8 + i];
    }
    for (; i < 12; ++i) {
        code[i] = focal_code[10 + i];
    }
    code[i++] = 0x56;                       /* push esi */
    code[i++] = 0xe8;                       /* call focal_hook */
    next = (u32)(code + i + 4);
    write32(code + i, (u32)focal_hook - next);
    i += 4;
    code[i++] = 0x83; code[i++] = 0xc4; code[i++] = 0x04;   /* add esp,4 */
    code[i++] = 0x66; code[i++] = 0x33; code[i++] = 0xdb;   /* xor bx,bx */
    while (i < sizeof focal_code) {
        code[i++] = 0x90;
    }
    return 0;
}

/* The EXE normalizes cockpit-cursor X as (x - width/2) * 127 / (width/2)
 * in five mouse handlers (0x41fe80 and its copies). Click rectangles were
 * normalized with half of 640x480, which agrees with that while the art
 * fills the window. wide_margin is the centred art's inset, so the divisor
 * has to be width/2 - margin (see a10_cockpit_mouse_nx).
 *
 * Each site is `mov ecx,[esp+0x14]; cdq; idiv edi` with edi holding
 * width/2 and eax the numerator. The call below does the same division
 * by the art half-width and still returns the button flags in ecx.
 * Stack on entry, after the handler pushed ebx/esi/edi and the Y result:
 *   +0 return, +4 ny, +8 edi, +0xc esi, +0x10 ebx, +0x14 caller, +0x18 flags.
 * push ebx moves flags to +0x1c. */
static void __attribute__((used, naked)) cockpit_mouse_div(void)
{
    __asm__ volatile(
        "pushl %ebx\n\t"
        "movl %edi, %ebx\n\t"
        "subl wide_margin, %ebx\n\t"
        "testl %ebx, %ebx\n\t"
        "jg 1f\n\t"
        "movl %edi, %ebx\n\t"
        "1:\n\t"
        "cltd\n\t"
        "idivl %ebx\n\t"
        "movl 0x1c(%esp), %ecx\n\t"
        "popl %ebx\n\t"
        "ret\n\t");
}

static const u32 mouse_div_sites[] = {
    0x41feb0u, 0x41ff30u, 0x41ffd0u, 0x420050u, 0x4200d0u};
static const u8 mouse_div_code[7] = {
    0x8b, 0x4c, 0x24, 0x14, 0x99, 0xf7, 0xff};

static int install_cockpit_mouse_hook(struct pe32_module *exe)
{
    const u32 preferred = 0x400000u;
    unsigned n = sizeof mouse_div_sites / sizeof mouse_div_sites[0];
    unsigned i, b;
    if (wide_margin <= 0) {
        return 0;
    }
    for (i = 0; i < n; ++i) {
        u32 rva = mouse_div_sites[i] - preferred;
        if (rva + sizeof mouse_div_code > exe->size) {
            return -1;
        }
        for (b = 0; b < sizeof mouse_div_code; ++b) {
            if (exe->image[rva + b] != mouse_div_code[b]) {
                return -1;
            }
        }
    }
    for (i = 0; i < n; ++i) {
        u8 *site = exe->image + (mouse_div_sites[i] - preferred);
        site[0] = 0xe8;
        write32(site + 1, (u32)cockpit_mouse_div - (u32)(site + 5));
        site[5] = 0x90;
        site[6] = 0x90;
    }
    return 0;
}

/* A10Sim.dll calls the view manager after updating the simulation. Keep
 * the original pixmap as the working target for both passes: its dirty
 * spans describe the pixels left by the immediately preceding fill. */
typedef void (__attribute__((fastcall)) *sim_method)(u8 *);
typedef void (__attribute__((fastcall)) *sim_draw_view)(u8 *, u32, u8 *);
static struct {
    u8 *image, *cached_position;
    u8 centre[12];
    int offset, second_pass;
    int gear_count;
    sim_method prepare, fill;
    sim_draw_view draw, populate;
} stereo;
static struct vr_mailbox *vr;
static u8 *vr_desktop;

static void vr_rotate(u8 *pose, int delta[3])
{
    short base[9], axes[9];
    copy_bytes((u8 *)base, pose + 2, sizeof base);
    vr_transform(&vr->eyes[stereo.second_pass], base, axes, delta);
    copy_bytes(pose + 2, (u8 *)axes, sizeof axes);
}

/* The single-window path has just copied the interpolated camera and
 * composed any look-around rotation. Use that final right vector for
 * both the world transform and the positions used in object sorting. */
static void __attribute__((fastcall)) stereo_prepare(u8 *renderer)
{
    if (stereo.cached_position) {
        u8 *pose = stereo.image + 0xb1920;
        int offset = stereo.second_pass ? stereo.offset : -stereo.offset;
        copy_bytes(stereo.centre, pose + 0x14, sizeof stereo.centre);
        int delta[3];
        if (vr) vr_rotate(pose, delta);
        for (int i = 0; i < 3; ++i) {
            short right = (short)read16(pose + 2 + 2 * i);
            u32 value = read32(stereo.centre + 4 * i) +
                (vr ? delta[i] : a10_eye_component(right, offset));
            write32(stereo.cached_position + 4 * i, value);
            write32(pose + 0x14 + 4 * i, value);
        }
    }
    stereo.prepare(renderer);
}

/* FUN_1006f910 creates scenery as the camera moves. Running it twice
 * can insert extra objects between eyes, even with zero separation. */
static void __attribute__((fastcall)) stereo_populate(u8 *manager, u32 unused, u8 *camera)
{
    /* VR finishes with a third, ordinary cockpit draw. It can be the only one. */
    if (vr_desktop && !vr->left_out) return;
    if (!stereo.cached_position) {
        stereo.populate(manager, unused, camera);
    } else if (!stereo.second_pass) {
        u8 *position = stereo.image + 0xb1934;
        u8 left[12];
        copy_bytes(left, position, sizeof left);
        copy_bytes(position, stereo.centre, sizeof left);
        copy_bytes(stereo.cached_position, stereo.centre, sizeof left);
        stereo.populate(manager, unused, camera);
        copy_bytes(position, left, sizeof left);
        copy_bytes(stereo.cached_position, left, sizeof left);
    }
}

/* The render callback at 100607e0 adds suspension compression to each
 * wheel's world Y. Apply it once per aircraft across all passes, including
 * aircraft that first enter the frustum in the right eye or desktop. */
static void __attribute__((fastcall)) stereo_gear(u8 *aircraft)
{
    /* The camera's object count at +0xd0 is a signed short. */
    static u8 *updated[1 << 15];
    if (stereo.cached_position || vr_desktop) {
        for (int i = 0; i < stereo.gear_count; ++i)
            if (updated[i] == aircraft) return;
        if (stereo.gear_count < (int)(sizeof updated / sizeof *updated))
            updated[stereo.gear_count++] = aircraft;
    }
    ((sim_method)(stereo.image + 0x60db0))(aircraft);
}

static int scene_wanted(void);
static int cockpit_wanted(void);
static void take_tv(u8 *view);
static u8 *give_tv(u8 *view);

/* Both eyes need the panel mask polygons, but the instrument update at
 * vtable +0x10 must only run once. Its pixels persist across span fills. */
static void __attribute__((fastcall)) stereo_instruments(u8 *panel)
{
    if (!stereo.second_pass) {
        sim_method update = (sim_method)read32((u8 *)read32(panel) + 0x10);
        int headset = vr && vr_desktop;
        pe32_panel_before(panel);
        update(panel);
        pe32_panel_after(panel, headset || cockpit_wanted(), headset ? vr->want_cockpit : 1);
        if (scene_wanted()) pe32_hud_read();
    }
}

static void hook_instruments(u8 *image)
{
    /* mov ecx,esi; call stereo_instruments */
    image[0x7cecc] = 0x8b;
    image[0x7cecd] = 0xce;
    image[0x7cece] = 0xe8;
    write32(image + 0x7cecf, (u32)stereo_instruments - (u32)(image + 0x7ced3));
}

/* The shell draw replaces the world transform with its own local camera.
 * Apply the eye here too. The DLL restores the world pose after this call. */
static void __attribute__((fastcall)) vr_shell(u8 *model)
{
    /* The normal forward view uses a10cpito14, a single triangle.
     * Use the detailed look-around shell a10cpito4 for both eyes. */
    u8 *shell = (u8 *)read32(stereo.image + 0xb1200);
    if (!shell || model != (u8 *)read32(stereo.image + 0xb1208)) shell = model;
    if (stereo.cached_position) {
        model = shell;
        u8 *pose = stereo.image + 0xb1920;
        int delta[3];
        if (!stereo.second_pass) pe32_scene_shell(model, pose + 2, 0);
        vr_rotate(pose, delta);
        for (int i = 0; i < 3; ++i) write32(pose + 20 + i * 4, delta[i]);
    } else {
        if (vr_desktop && vr->left_out) pe32_scene_shell(shell, stereo.image + 0xb1922, 0);
        pe32_scene_shell(model, stereo.image + 0xb1922, 1);
    }
    ((sim_method)(stereo.image + 0x1f900))(model);
}

/* Keep the DLL's edge storage at maximum capacity. Only the active
 * viewport and projection need to change when the headset resizes. */
static void vr_viewport(u8 *view, u8 *pixmap, const struct vr_eye *eye)
{
    short *rect = (short *)(view + 0x10);
    short *f = (short *)(view + 0x3c);
    rect[0] = eye->center_y;
    rect[1] = -eye->center_x;
    rect[2] = eye->center_y - eye->height;
    rect[3] = eye->width - eye->center_x;
    ((sim_method)(stereo.image + 0x297f0))(view + 6);
    f[0] = f[2] = eye->focal;
    f[1] = f[3] = -f[0];
    *(short *)(pixmap + 0x48) = eye->width;
    *(short *)(pixmap + 0x4a) = -eye->center_y;
    *(short *)(pixmap + 0x4c) = -eye->center_x;
    *(short *)(pixmap + 0x4e) = eye->height - eye->center_y;
    *(short *)(pixmap + 0x50) = eye->width - eye->center_x;
}

/* Keep the model face through the software clipper. Only accept it once
 * the span builder has assigned a palette index and layer priority. */
static struct {
    u8 *image, *target;
    const u8 *face;
    int wide_coords, world_exponent, ground;
    int off;                /* the host shows the software picture */
    int scene;              /* it wants the world as well */
    int cockpit;            /* and what the instruments show */
    int hidden;             /* but not the picture (OPTION_HIDDEN) */
    int has_panel;          /* in this view */
    u32 shake;              /* of this view, right | down << 16 */
    u16 mask;               /* colour of the panel in the spans, 0 without one */
    u32 count, words[LIVE_WORDS];
    u32 saved, clipped[LIVE_WORDS];
    u32 width, height;
} live;

/* Match the primary view setup in FUN_10039b90. The game divides
 * by z >> shift, with near distance 1 << shift. */
static void live_begin(u8 *view, u8 *p)
{
    live.count = LIVE_PROJECTION;
    live.words[0] = read16(view + 8) | ((u32)read16(view + 6) << 16);
    live.words[1] = (u16)((short)read16(view + 0x3c) >> 2) |
                    ((u32)((short)read16(view + 0x3e) >> 2) << 16);
    live.words[2] = 1u << ((read16(view + 0x44) + 4) & 31);
    live.saved = 0;
    live.mask = 0;
    live.target = live.words[2] <= 32767 ? p : 0;
}

static void __attribute__((fastcall)) live_fill(u8 *p);

static void vr_eyes(u8 *view, u8 *camera, u8 *desktop)
{
    static u8 pixmap[0xb0], surface[VR_MAX_SIZE * VR_MAX_SIZE];
    u8 eye_view[0x188];
    if (!read16(pixmap + 2)) {
        copy_bytes(pixmap, desktop, sizeof pixmap);
        *(short *)(pixmap + 2) = 0;
        write32(pixmap + 8, (u32)surface);
        write32(pixmap + 0x44, (u32)surface);
        *(short *)(pixmap + 0xc) = *(short *)(pixmap + 0xe) = VR_MAX_SIZE;
        *(short *)(pixmap + 0x52) = *(short *)(pixmap + 0x54) = VR_MAX_SIZE;
        ((sim_method)(stereo.image + 0x1c380))(pixmap);
    }
    copy_bytes(pixmap + 0x58, desktop + 0x58, 0x56);
    copy_bytes(eye_view, view, sizeof eye_view);
    write32(eye_view + 0x18, (u32)pixmap);
    write32(eye_view + 0x4c, 0);
    write32(eye_view + 0x17e, 0);

    /* FUN_1001d490 refreshes palette pointers in registered pixmaps
     * when new scenery grows the colour tables during a draw. */
    u8 *registry = (u8 *)read32(stereo.image + 0xb1a4c);
    write32(registry, (u32)pixmap);
    stereo.cached_position = camera + 0x66;
    for (int eye = 0; eye < 2; ++eye) {
        vr_viewport(eye_view, pixmap, &vr->eyes[eye]);
        stereo.second_pass = eye;
        /* FUN_1001c510 can stop after scan conversion (+0xae). Direct its
         * output to the mailbox, skipping the 2048-entry x86 span filler.
         * Restore both list pointers after its swap so a viewport reset
         * for the next eye cannot overwrite the first eye's spans. */
        u32 current = read32(pixmap + 0x18), previous = read32(pixmap + 0x1c);
        write32(pixmap + 0x18, (u32)vr->world[eye].spans);
        if (live.width && !live.off) live_begin(eye_view, pixmap);
        stereo.draw(eye_view, 0, camera);
        *(short *)(pixmap + 0xae) = 1;
        if (live.target) live_fill(pixmap);
        else stereo.fill(pixmap);
        /* The resolver recycles the records even for a flat backdrop.
         * Only replace its spans when capture succeeded for this eye. */
        vr->live_count[eye] = 0;
        if (live.target && live.count > LIVE_PROJECTION) {
            copy_bytes((u8 *)vr->world[eye].words, (u8 *)live.words, live.count * 4);
            vr->live_count[eye] = live.count;
        }
        live.target = 0;
        write32(pixmap + 0x18, current);
        write32(pixmap + 0x1c, previous);
        copy_bytes(stereo.cached_position, stereo.centre, sizeof stereo.centre);
    }
    write32(registry, (u32)desktop);
    copy_bytes(desktop + 0x58, pixmap + 0x58, 0x56);
    stereo.cached_position = 0;
    stereo.second_pass = 0;
}

/* A stall and other things shake the view by a few pixels, but not the panel
 * (the end of FUN_1000e8c0). Only a view from the seat has these: x and y. */
static u32 view_shake(const u8 *view)
{
    return read32(view + 0x4c) ? read32(view + 0x1d8) : 0;
}

static void vr_draw(u8 *view, u8 *camera, u8 *desktop)
{
    if (!vr_claim(vr)) return;
    if (!vr_valid_eye(&vr->eyes[0]) || !vr_valid_eye(&vr->eyes[1])) {
        print_error("PE32: invalid VR eye dimensions\n");
        exit_process(1);
    }
    vr->left_out = vr->want_scene && live.scene && live.width && !live.off;
    if (vr->left_out) vr->live_count[0] = vr->live_count[1] = 0;
    else vr_eyes(view, camera, desktop);
    vr_desktop = desktop;
    vr->panel_top = (short)read16(view + 0x10) - (short)(view_shake(view) >> 16);
    vr->panel_focal = read32(view + 0x4c) ? read16(view + 0x3c) : 0;
}

static u32 live_header(const u8 *record, u16 count)
{
    return ((u32)read16(record + 2) << 16) | ((u32)record[4] << 8) | count;
}

static int live_camera_polygon(const u8 *record)
{
    /* Both camera arrays share the projected pairs at 0xb49e8. The
     * next global at 0xb78c8 bounds the usable range of indices. */
    const u32 capacity = (0xb78c8 - 0xb49e8) / 8;
    const u8 *indices = (const u8 *)read32(live.face + 8);
    u16 count = read16(live.face + 6);
    u32 size = 2u + 3u * count + (live.ground ? LIVE_GROUND_WORDS : 0);
    if (!indices || count < 3 || count > LIVE_CORNERS ||
        size > LIVE_WORDS - live.count) return 0;

    u32 *out = live.words + live.count;
    *out++ = live.ground ? LIVE_GROUND : (u32)live.world_exponent << 16;
    *out++ = live_header(record, count);
    if (live.ground) {
        const u8 *pose = live.image + 0xb1920;
        *out++ = read32(pose + 0x18);
        *out++ = read16(pose + 4) | ((u32)read16(pose + 10) << 16);
        *out++ = read16(pose + 16);
    }
    for (u32 i = 0; i < count; ++i) {
        u16 index = read16(indices + i * 2);
        if (index >= capacity) return 0;
        const u8 *v = live.image + (live.wide_coords ? 0xb8248 + 12 * index : 0xb1ac0 + 6 * index);
        for (u32 j = 0; j < 3; ++j)
            *out++ = live.wide_coords ? read32(v + 4 * j) : (u32)(short)read16(v + 2 * j);
    }
    live.count += size;
    return 1;
}

static int live_polygon(const u8 *record, u16 count, const short *xy)
{
    if (count < 3 || count > LIVE_CORNERS || count + 1u > LIVE_WORDS - live.count)
        return 0;
    live.words[live.count++] = live_header(record, count);
    copy_bytes((u8 *)(live.words + live.count), (const u8 *)xy, count * 4u);
    live.count += count;
    return 1;
}

typedef u8 *(__attribute__((fastcall)) *sim_polygon)(u8 *, u32, u8 *, u32, u32,
                                                    const short *);
typedef u8 *(__attribute__((fastcall)) *sim_points)(u8 *, u32, u8 *, u32, u32,
                                                   const short *, u32);

/* A zero count runs the game's palette lookup and record initialization,
 * then returns before allocating edges. Keep the original clipped calls
 * locally until fill so a full buffer can still produce an indexed frame.
 * The pixmap owns the records until then, but xy and sizes are temporary. */
/* The third word is zero for polygons, a positive 16-bit side length
 * for fixed points, or a flag for sizes following the point pairs. */
enum { LIVE_FACE = 0, LIVE_VARIABLE_POINTS = 0x10000 };

static void live_fallback(void)
{
    u8 *p = live.target;
    live.target = 0;
    u16 priority = read16(p + 6);
    for (u32 i = 0; i < live.saved;) {
        u8 *record = (u8 *)live.clipped[i++];
        u32 args = live.clipped[i++], size = live.clipped[i++];
        u16 colour = args >> 16, count = (u16)args;
        const short *xy = (const short *)(live.clipped + i);
        i += count;
        u32 mapped = read32(record + 4);
        *(u16 *)(p + 6) = read16(record + 2);
        if (size == LIVE_FACE) {
            ((sim_polygon)(live.image + 0x1c9b0))(p, 0, record, colour, count, xy);
        } else {
            int variable = size == LIVE_VARIABLE_POINTS;
            if (variable) {
                size = (u32)(live.clipped + i);
                i += (count + 1u) / 2;
            }
            sim_points draw = (sim_points)(live.image + (variable ? 0x1d1e0 : 0x1cfe0));
            draw(p, 0, record, colour, count, xy, size);
        }
        write32(record + 4, mapped);
    }
    *(u16 *)(p + 6) = priority;
}

static int live_defer(u8 *p, u8 *record, u16 colour, u16 count, const short *xy,
                      u32 size, int variable)
{
    if (p != live.target) return 0;
    u32 sizes = variable ? (count + 1u) / 2 : 0;
    if (3u + count + sizes > LIVE_WORDS - live.saved) {
        live_fallback();
        return 0;
    }
    live.clipped[live.saved++] = (u32)record;
    live.clipped[live.saved++] = ((u32)colour << 16) | count;
    live.clipped[live.saved++] = variable ? LIVE_VARIABLE_POINTS : (u16)size;
    copy_bytes((u8 *)(live.clipped + live.saved), (const u8 *)xy, 4u * count);
    live.saved += count;
    if (variable) {
        copy_bytes((u8 *)(live.clipped + live.saved), (const u8 *)size, 2u * count);
        live.saved += sizes;
    }
    return 1;
}

enum {
    MODEL16 = 0x33eeb, MODEL32 = 0x3502b,
    SPECIAL16 = 0x33a6e, SPECIAL32 = 0x34bae
};

/* Pass the caller's stack in the spare fastcall register, preserving
 * the pixmap in ECX and all four arguments for the original clipper. */
static void __attribute__((naked)) live_model(void)
{
    __asm__ volatile("movl %esp, %edx\n\t"
                     "jmp live_clip");
}

static u8 *__attribute__((used, fastcall))
live_clip(u8 *p, const u8 *stack, u8 *record, u32 colour, u32 count, const short *xy)
{
    sim_polygon clip = (sim_polygon)(live.image + 0x1c6d0);
    u32 site = read32(stack) - (u32)live.image - 5;
    /* The return address and four arguments occupy 0x14 bytes. Before
     * the pushes the mono walkers keep their face at esp+0x1c, their
     * special-colour helpers at esp+0x14. */
    int special = site == SPECIAL16 || site == SPECIAL32;
    live.face = (const u8 *)read32(stack + 0x14 + (special ? 0x14 : 0x1c));
    live.wide_coords = site == MODEL32 || site == SPECIAL32;
    /* Both walkers save the model at esp+0x28. The special helpers
     * add 0x10 bytes of locals and registers plus the 0x14-byte call.
     * Undo the model quantization and current projection shift as
     * the game's point-size calculation does in FUN_10033a90. */
    const u8 *walker = stack + 0x14 + (special ? 0x24 : 0);
    const u8 *model = (const u8 *)read32(walker + 0x28);
    live.world_exponent = (short)read16(live.image + 0xb8240) - (short)read16(model + 0x20);
    /* FUN_10030d20 selects a camera-relative ground mesh by altitude.
     * Its vertices describe the horizon, not distances to the ground. */
    const u8 *scenario = (const u8 *)read32(live.image + 0xbe5f8);
    u16 level = scenario ? read16(scenario + 0x33c) : 4;
    live.ground = level < 4 && read32(model + 10) == read32(scenario + 0x4e + 4 * level);
    u8 *result = clip(p, 0, record, colour, count, xy);
    live.face = 0;
    return result;
}

static u8 *live_draw_face(u8 *p, u32 unused, u8 *record, u32 colour, u32 count,
                          const short *xy, int sky)
{
    sim_polygon draw = (sim_polygon)(live.image + 0x1c9b0);
    u32 saved = live.saved;
    if (!live_defer(p, record, colour, count, xy, LIVE_FACE, 0))
        return draw(p, unused, record, colour, count, xy);
    u8 *result = draw(p, unused, record, colour, 0, xy);
    if (!result) {
        live.saved = saved;
    } else if (sky) {
        /* FUN_100306e0 covers the viewport. Keep the original rectangle
         * for fallback, but avoid the clipper's quarter-pixel inset in GL. */
        if (live.count == LIVE_WORDS) live_fallback();
        else live.words[live.count++] = live_header(record, LIVE_SKY);
    } else if ((!live.face || !live_camera_polygon(record)) &&
               !live_polygon(record, (u16)count, xy)) {
        live_fallback();
    }
    return result;
}

static u8 *__attribute__((fastcall))
live_face(u8 *p, u32 unused, u8 *record, u32 colour, u32 count, const short *xy)
{
    return live_draw_face(p, unused, record, colour, count, xy, 0);
}

static u8 *__attribute__((fastcall))
live_sky(u8 *p, u32 unused, u8 *record, u32 colour, u32 count, const short *xy)
{
    return live_draw_face(p, unused, record, colour, count, xy, 1);
}

static u8 *live_points(u8 *p, u8 *record, u32 colour, u32 count, const short *xy,
                       u32 size, int variable)
{
    sim_points draw = (sim_points)(live.image + (variable ? 0x1d1e0 : 0x1cfe0));
    u32 saved = live.saved;
    if (!live_defer(p, record, colour, count, xy, size, variable))
        return draw(p, 0, record, colour, count, xy, size);
    u8 *result = draw(p, 0, record, colour, 0, xy, size);
    if (!result) {
        live.saved = saved;
        return 0;
    }
    for (u32 i = 0; i < (u16)count; ++i) {
        int side = 4 * (variable ? ((const u16 *)size)[i] : (u16)size);
        short x = xy[2*i], y = xy[2*i+1];
        short square[] = {x,y, x+side,y, x+side,y+side, x,y+side};
        if (!live_polygon(record, 4, square)) {
            live_fallback();
            break;
        }
    }
    return result;
}

static u8 *__attribute__((fastcall))
live_fixed(u8 *p, u32 unused, u8 *record, u32 colour, u32 count, const short *xy, u32 size)
{
    (void)unused;
    return live_points(p, record, colour, count, xy, size, 0);
}

static u8 *__attribute__((fastcall))
live_scaled(u8 *p, u32 unused, u8 *record, u32 colour, u32 count, const short *xy, u32 sizes)
{
    (void)unused;
    return live_points(p, record, colour, count, xy, sizes, 1);
}

static void live_desktop(u8 *view, u8 *p)
{
    u32 width = viewport.width ? viewport.width : live.width;
    live.target = 0;
    if (live.width && !live.off && read16(view + 0x178) == 1 && !read32(view + 0x17e) &&
        read32(p + 8) && read16(p + 0xc) == width && read16(p + 0xe) <= live.height &&
        read16(p + 0x48) >= width && read16(p + 0x54) >= live.height)
        live_begin(view, p);
}

/* After the desktop picture, while everything is where it was drawn. */
static int scene_wanted(void)
{
    return live.scene;
}

static int cockpit_wanted(void)
{
    return live.scene && live.cockpit;
}

static void live_scene(const u8 *view, const u8 *tv, const u8 *camera)
{
    live.has_panel = read32(view + 0x4c) != 0;
    live.shake = view_shake(view);
    if (live.scene && live.target) pe32_scene_read(live.image, view, tv, camera, live.target);
}

/* The screen that shows what a Maverick sees is a second window of the view.
 * A host that draws the world draws that as well. The game must not: its
 * polygons for two windows are not among those that live_model() gets. */
static struct { u8 *view, *tv; } taken;

static void take_tv(u8 *view)
{
    taken.view = 0;
    if (!live.scene || !live.width || live.off) return;
    taken.view = view;
    taken.tv = (u8 *)read32(view + 0x17e);
    write32(view + 0x17e, 0);
}

/* Returns the window, also if it was not taken. */
static u8 *give_tv(u8 *view)
{
    if (taken.view == view) write32(view + 0x17e, (u32)taken.tv);
    taken.view = 0;
    return (u8 *)read32(view + 0x17e);
}

/* The panel is updated while the view is drawn, after the game has looked for the
 * window. That is where the screen goes on and off (FUN_1000c540), so here it has
 * to be there. Else the game makes another one for the same view, and then paints
 * one that is gone: FUN_1001c2a0 can only take the last pixmap off its list. */
static void __attribute__((fastcall)) panel_view(u8 *panel, u32 unused, u8 *window)
{
    u8 *view = taken.view;
    if (view) write32(view + 0x17e, (u32)taken.tv);
    ((sim_draw_view)(live.image + 0x7ce20))(panel, unused, window);
    if (!view) return;
    taken.tv = (u8 *)read32(view + 0x17e);
    write32(view + 0x17e, 0);
}

static void __attribute__((fastcall)) desktop_view(u8 *view, u32 unused, u8 *camera)
{
    resize_view(view);
    u8 *registry = (u8 *)read32(live.image + 0xb1a4c);
    u8 *p = (u8 *)read32(view + 0x18);
    take_tv(view);
    if (p && registry && p == (u8 *)read32(registry)) live_desktop(view, p);
    ((sim_draw_view)(live.image + 0x39b90))(view, unused, camera);
    live_scene(view, give_tv(view), camera);
}

static u16 panel_key(const u8 *image, const u8 *p)
{
    return read16((u8 *)read32(p + 0x64) + 2 * read16(image + 0xc3778));
}

static void __attribute__((fastcall)) live_fill(u8 *p)
{
    /* A single flat span behind the panel keeps the dirty-span history
     * and clears old HUD marks. The resolver needs a positive priority
     * across every row, even in chase view with no panel edges. Use an
     * already accepted colour to build the edges, then set the marker
     * before resolution. Span colours contain two copies of the index. */
    u8 backdrop[12];
    if (p == live.target && live.saved) {
        /* The scenario fades daylight from 256 down to 64 at night. */
        const u8 *scenario = (const u8 *)read32(live.image + 0xbe5f8);
        if (scenario) {
            unsigned light = read16(scenario + 0x35e);
            if (light < 256) live.words[2] |= (256 - light) << 16;
        }
        short w = read16(p + 0xc) * 4 - 1, h = read16(p + 0xe) * 4 - 1;
        short quad[] = {0,0, w,0, w,h, 0,h};
        sim_polygon draw = (sim_polygon)(live.image + 0x1c9b0);
        u16 colour = live.clipped[1] >> 16;
        /* Leave the glass bit clear and avoid both the panel key
         * and zero (the untouched DirectDraw border). */
        u32 marker = 1;
        while (marker < 256 && ((marker & p[0x92]) || marker * 257 == live.mask)) ++marker;
        if (marker < 256 && draw(p, 0, backdrop, colour, 4, quad)) {
            *(u16 *)(backdrop + 2) = 1;
            write32(backdrop + 4, marker * 257);
        } else {
            live_fallback();
        }
    }
    ((sim_method)(live.image + 0x1c510))(p);
}

/* The panel. FUN_1001c510 only paints where the spans differ from those of the
 * last frame, which keeps its art, as its mask has a colour of its own. But at
 * nightfall the game can run out of colours for a frame. Then the mask was
 * missing or got another index, and the instruments were painted over. So it
 * stays with the first one: nobody sees it. */
static u8 *__attribute__((fastcall))
live_mask(u8 *p, u32 unused, u8 *record, u32 colour, u32 count, const short *xy)
{
    static u16 first;
    sim_polygon draw = (sim_polygon)(live.image + 0x1c9b0);
    u8 *drawn = draw(p, unused, record, colour, count, xy);
    if (p != live.target) return drawn;
    /* With one that is in the palette, by the test of FUN_1001c9b0. */
    const u8 *indices = (const u8 *)read32(p + 0x64), *wanted = (const u8 *)read32(p + 0x68);
    const u8 *palette = (const u8 *)read32(p + 0x6c);
    for (u32 other = 0; !drawn && other < 256; ++other)
        if (read32(wanted + 4 * other) == read32(palette + 4 * (read16(indices + 2 * other) & 255)))
            drawn = draw(p, unused, record, other, count, xy);
    if (!drawn) return drawn;
    if (!first) first = read16(record + 4);
    write32(record + 4, first * 0x10001u);
    live.mask = first;
    return drawn;
}

static void __attribute__((fastcall)) desktop_shell(u8 *model)
{
    pe32_scene_shell(model, live.image + 0xb1922, 1);
    ((sim_method)(live.image + 0x1f900))(model);
}

/* FUN_1006f910 only makes the scenery (dots on the water, bushes) that the camera
 * of the game sees, and takes the rest away. A head can turn elsewhere. Leave
 * only its limit for the distance: jump over the test of the direction. */
static void keep_scenery(u8 *image)
{
    u8 *test = image + 0x70718;
    if (test[0] != 0x2b || test[1] != 0x3d || read32(test + 2) != (u32)image + 0xb1934 ||
        read32(image + 0x70814) != 0xc1f61e7e) {
        print_error("PE32: unexpected scenery, there is some only ahead\n");
        return;
    }
    test[0] = 0xe9;
    write32(test + 1, 0x70816 - 0x7071d);
}

static int install_render_hooks(struct pe32_module *dll, u32 width, u32 height, int opengl)
{
    /* Leave the panel mask at 0x7cf66 to the span resolver. Rasterizing
     * it again would put key-coloured fringes around the instruments.
     * Verify every call before changing the loaded image. */
    static const struct { u32 site, original, hook; } calls[] = {
        {0x4a503, 0x39b90, (u32)desktop_view},
        {0x31351, 0x1f900, (u32)desktop_shell},
        {0x39f90, 0x7ce20, (u32)panel_view},
        {0x3a45f, 0x7ce20, (u32)panel_view},
        {0x1d468, 0x1c510, (u32)live_fill},
        {MODEL16, 0x1c6d0, (u32)live_model},
        {MODEL32, 0x1c6d0, (u32)live_model},
        {SPECIAL16, 0x1c6d0, (u32)live_model},
        {SPECIAL32, 0x1c6d0, (u32)live_model},
        {0x1c7ad, 0x1c9b0, (u32)live_face},
        {0x1c999, 0x1c9b0, (u32)live_face},
        {0x308fd, 0x1c9b0, (u32)live_sky},
        {0x1ccf0, 0x1cfe0, (u32)live_fixed},
        {0x1cdba, 0x1d1e0, (u32)live_scaled},
        {0x7cf66, 0x1c9b0, (u32)live_mask},
    };
    /* The stereo hooks already own the first two calls in VR. */
    unsigned first = vr ? 2 : 0;
    unsigned count = opengl ? sizeof calls / sizeof *calls : 1;
    if (dll->size < 0xc377a) return -1;
    for (unsigned i = first; i < count; ++i) {
        u8 *site = dll->image + calls[i].site;
        if (*site != 0xe8 || read32(site + 1) != calls[i].original - calls[i].site - 5)
            return -1;
    }
    if (opengl) {
        const u8 *update = dll->image + 0x7cecc;
        if (!vr && (read32(update) != 0xce8b068b || read32(update + 3) != 0x1050ffce)) return -1;
        void *code = map_memory(0, PE32_HUD_CODE, PROT_READ | PROT_WRITE | PROT_EXEC,
                                MAP_PRIVATE | MAP_ANONYMOUS, -1);
        if ((u32)code > 0xfffff000u || pe32_hud_install(dll->image, code) != 0) return -1;
        keep_scenery(dll->image);
        if (!vr) hook_instruments(dll->image);
        if (!vr && pe32_panel_install(dll->image) < 0)
            print_error("PE32: unexpected instrument panel, there is no 3D cockpit\n");
    }
    live.image = dll->image;
    live.width = opengl ? (width ? width : 640) : 0;
    live.height = height ? height : 480;
    for (unsigned i = first; i < count; ++i) {
        u8 *site = live.image + calls[i].site;
        write32(site + 1, calls[i].hook - (u32)(site + 5));
    }
    return 0;
}

/* The desktop fill leaves the panel under mask-colour spans untouched.
 * Read that colour through the current palette remap. A tint bit at
 * pixmap+0x92 distinguishes HUD glass from the world behind it. */
static void capture_mask(u8 *image, u8 *p, const u8 *pixels, u32 pitch,
                         u32 width, u32 height, u8 *mask)
{
    u32 *span = (u32 *)read32(p + 0x1c);
    u32 rows = read16(p + 0xe);
    u32 key = live.mask ? live.mask : panel_key(image, p);
    int hud = pe32_scene_has_hud();
    for (u32 y = 0; y < height; ++y) {
        u32 x = 0;
        if (y < rows) {
            u32 count = *span++;
            while (count--) {
                u32 run = *span++;
                while (x < (run >> 16) && x < width) {
                    u32 pos = y * width + x;
                    u8 pixel = pixels[y * pitch + x++];
                    if ((u16)run == key) mask[pos] = LIVE_PANEL;
                    else if (pixel == (u8)run) mask[pos] = LIVE_WORLD;
                    else if (pixel == ((u8)run | p[0x92])) mask[pos] = LIVE_GLASS;
                    /* The host draws the marks on the glass by itself. */
                    else if (hud && pixel == (((u8)run | p[0x92]) ^ 0xc0)) mask[pos] = LIVE_GLASS;
                    else if (hud && pixel == ((u8)run ^ 0xc0)) mask[pos] = LIVE_WORLD;
                    else mask[pos] = LIVE_OVERLAY;
                }
            }
        }
        while (x < width) mask[y * width + x++] = LIVE_PANEL;
    }
}

/* What the instruments show for a cockpit in 3D in the window (panel_frame.h). */
static int send_panel(u32 width, u32 height)
{
    static u32 message[3 + PANEL_WORD_LIMIT];
    struct pe32_panel_view all;
    u32 art = width - 2 * a10_cockpit_margin(width, height);
    if (!pe32_panel_get(&all) || (u32)all.width != art || (u32)all.top + height > (u32)all.height) return 0;
    u32 *head = message + 3, *to = head + PANEL_HEAD;
    head[PANEL_COLUMNS] = art;
    head[PANEL_ROWS] = (u32)all.height;
    head[PANEL_DOWN] = (u32)all.down;
    head[PANEL_SHAKE] = live.shake;
    head[PANEL_GLASS] = (u32)all.glass;
    copy_bytes((u8 *)(head + PANEL_SWITCHES), (const u8 *)all.switches, sizeof all.switches);
    copy_bytes((u8 *)(head + PANEL_HORIZON), (const u8 *)all.horizon, sizeof all.horizon);
    copy_bytes((u8 *)(head + PANEL_DRUMS), (const u8 *)all.drums, sizeof all.drums);
    copy_bytes((u8 *)(head + PANEL_CONTROLS), (const u8 *)all.controls, sizeof all.controls);
    copy_bytes((u8 *)(head + PANEL_LAMPS), (const u8 *)&all.lamps, sizeof all.lamps);
    copy_bytes((u8 *)(head + PANEL_CONTACTS), (const u8 *)all.contacts, sizeof all.contacts);
    copy_bytes((u8 *)to, (const u8 *)all.needles, (u32)all.needle_count * sizeof *all.needles);
    to += (u32)all.needle_count * sizeof *all.needles / 4;
    message[0] = PANEL_FRAME;
    message[1] = (u32)(to - head);
    message[2] = (u32)all.needle_count;
    write_all(frame_fd, message, (u32)(to - message) * sizeof *message);
    return 1;
}

/* Whether a host that draws the world and OURS, the cockpit, would show nothing of
 * the picture. */
static int is_bare(int ours, const u8 *mask, u32 width, u32 height)
{
    if (live.hidden) return 1;
    if (live.has_panel) return ours && !pe32_panel_has_marks(mask, width, height, a10_cockpit_margin(width, height));
    for (u32 i = 0; i < width * height; ++i) if (mask[i] == LIVE_OVERLAY) return 0;
    return 1;
}

/* Hand the cockpit art, centred in the frame of the given width, and its
 * part of the frame's mask to the host together with both eyes. */
static void vr_finish(const u8 *palette, const u8 *pixels, u32 pitch, const u8 *mask,
                      u32 width, u32 height)
{
    copy_bytes(vr->palette, palette, sizeof vr->palette);
    vr->needle_count = vr->panel_left_out = vr->panel_glass = 0;
    if (vr->panel_focal) {
        u32 margin = a10_cockpit_margin(width, height);
        u32 art = width - 2 * margin;
        struct pe32_panel_view all;
        int ours = pe32_panel_get(&all) && (u32)all.width == art && (u32)all.top + height <= (u32)all.height;
        u32 rows = ours ? (u32)all.height : height;
        vr->panel_left_out = ours && vr->want_cockpit && !pe32_panel_has_marks(mask, width, height, margin);
        if (!vr->panel_left_out && ours)
            pe32_panel_merge(pixels, pitch, mask, width, height, margin, vr->panel, vr->mask);
        if (ours) {
            vr->panel_glass = all.glass;
            vr->panel_top += all.down;
            vr->needle_count = all.needle_count;
            for (int i = 0; i < all.needle_count; ++i) vr->needles[i] = all.needles[i];
            for (int i = 0; i < VR_SWITCHES; ++i) vr->switches[i] = all.switches[i];
            for (int i = 0; i < VR_HORIZON; ++i) vr->horizon[i] = all.horizon[i];
            for (int i = 0; i < VR_DRUMS; ++i) vr->drums[i] = all.drums[i];
            for (int i = 0; i < VR_CONTROLS; ++i) vr->controls[i] = all.controls[i];
            copy_bytes((u8 *)&vr->lamps, (const u8 *)&all.lamps, sizeof vr->lamps);
            copy_bytes((u8 *)vr->contacts, (const u8 *)all.contacts, sizeof vr->contacts);
        } else {
            for (u32 y = 0; y < height; ++y) {
                copy_bytes(vr->panel + y * art, pixels + y * pitch + margin, art);
                copy_bytes(vr->mask + y * art, mask + y * width + margin, art);
            }
            for (u32 i = 0; i < art * height && !vr->panel_glass; ++i) vr->panel_glass = vr->mask[i] == LIVE_GLASS;
        }
        vr->panel_width = (int)art;
        vr->panel_height = (int)rows;
    }
    vr_desktop = 0;
    __atomic_store_n(&vr->state, VR_READY, __ATOMIC_RELEASE);
}

static void __attribute__((fastcall)) stereo_view(u8 *view, u32 unused, u8 *camera)
{
    u8 *pixmap = (u8 *)read32(view + 0x18);
    u8 *panel = (u8 *)read32(view + 0x4c);
    u8 *pixmaps = (u8 *)read32(stereo.image + 0xb1a4c);
    (void)unused;

    resize_view(view);
    /* Only the first full-screen pixmap. Allow the DLL to finish layout
     * and initialise its panel before replaying a view. */
    if (read16(view + 0x178) != 1 || !pixmap ||
        !pixmaps || pixmap != (u8 *)read32(pixmaps) ||
        !read32(pixmap + 8) || read16(pixmap + 4) ||
        (panel && !read16(panel + 4))) {
        if (vr && pixmap && pixmaps && pixmap == (u8 *)read32(pixmaps))
            live_desktop(view, pixmap);
        stereo.draw(view, 0, camera);
        return;
    }

    stereo.gear_count = 0;
    if (vr) {
        /* Without a request this is an ordinary desktop frame. */
        if (read16(pixmap + 0xc) <= A10_SCREEN_MAX_WIDTH && read16(pixmap + 0xe) <= VR_HEIGHT)
            vr_draw(view, camera, pixmap);
        take_tv(view);
        live_desktop(view, pixmap);
        stereo.draw(view, 0, camera);
        live_scene(view, give_tv(view), camera);
        return;
    }
    /* FUN_1004b630 caches the interpolated transform at camera +0x52. */
    stereo.cached_position = camera + 0x66;
    stereo.draw(view, 0, camera);
    stereo.fill(pixmap);
    pe32_ddraw_capture_left((u8 *)read32(pixmap + 8) - view_inset());

    /* The caller performs the normal palette update and final span fill. */
    copy_bytes(stereo.cached_position, stereo.centre, sizeof stereo.centre);
    stereo.second_pass = 1;
    stereo.draw(view, 0, camera);
    stereo.second_pass = 0;
    copy_bytes(stereo.cached_position, stereo.centre, sizeof stereo.centre);
    stereo.cached_position = 0;
    copy_bytes(stereo.image + 0xb1934, stereo.centre, sizeof stereo.centre);
    stereo.prepare((u8 *)read32(stereo.image + 0xbe5f8));
}

static int install_stereo(struct pe32_module *dll, u32 width, u32 height, int offset)
{
    u8 *image = dll->image;
    if (dll->size < 0xbe5fc ||
        (vr && (dll->size < 0xc377a || read16(image + 0xa7d6e) != 1024 ||
                read32(image + 0x1c52b) != 0xaebe8366u ||
                image[0x31351] != 0xe8 ||
                read32(image + 0x31352) != 0x1f900u - 0x31356u)) ||
        image[0x4a503] != 0xe8 || read32(image + 0x4a504) != 0x39b90u - 0x4a508u ||
        image[0x39d54] != 0xe8 || read32(image + 0x39d55) != 0x31e70u - 0x39d59u ||
        image[0x4913e] != 0xe8 || read32(image + 0x4913f) != 0x6f910u - 0x49143u ||
        image[0x607e0] != 0xe8 || read32(image + 0x607e1) != 0x60db0u - 0x607e5u ||
        image[0x1d468] != 0xe8 || read32(image + 0x1d469) != 0x1c510u - 0x1d46du ||
        image[0x39d40] != 0xe8 || read32(image + 0x39d41) != 0x4b630u - 0x39d45u ||
        read32(image + 0x7cecc) != 0xce8b068bu ||
        read16(image + 0x7ced0) != 0x50ff || image[0x7ced2] != 0x10) {
        print_error("PE32: unexpected A10Sim.dll, cannot install stereo hooks\n");
        return -1;
    }
    if (!vr && !pe32_ddraw_enable_stereo(width, height, offset < 0)) {
        print_error("PE32: cannot allocate stereo surfaces\n");
        return -1;
    }
    if (vr) {
        /* The right-edge sentinel in FUN_10051dc0 expires at scanline
         * 1024. Keep it active through every row of the tallest VR view. */
        *(short *)(image + 0xa7d6e) = VR_MAX_SIZE;
        write32(image + 0x31352, (u32)vr_shell - (u32)(image + 0x31356));
    }
    stereo.image = image;
    stereo.offset = offset < 0 ? -offset : offset;
    stereo.populate = (sim_draw_view)(image + 0x6f910);
    stereo.draw = (sim_draw_view)(image + 0x39b90);
    stereo.fill = (sim_method)(image + 0x1c510);
    stereo.prepare = (sim_method)(image + 0x31e70);
    write32(image + 0x4913f, (u32)stereo_populate - (u32)(image + 0x49143));
    write32(image + 0x607e1, (u32)stereo_gear - (u32)(image + 0x607e5));
    write32(image + 0x4a504, (u32)stereo_view - (u32)(image + 0x4a508));
    write32(image + 0x39d55, (u32)stereo_prepare - (u32)(image + 0x39d59));
    hook_instruments(image);
    if (vr && pe32_panel_install(image) < 0)
        print_error("PE32: unexpected instrument panel, the headset shows half of it\n");
    return 0;
}

static int host_paused, host_step, host_gone;

/* What is left in the pipe was for the game that has ended. */
static void forget_input(void)
{
    u32 rest[64];
    while (syscall3(SYS_READ, (u32)input_fd, (u32)rest, sizeof rest) > 0) {}
    host_paused = host_step = 0;
    pe32_map_loaded();
    pe32_status_loaded();
    pe32_replay_loaded();
}

static void host_input_poll(void)
{
    u32 rec[4 * 16];
    s32 n, i;
    if (input_fd < 0) {
        return;
    }
    n = 1;
    while (!pe32_map_full() && (n = syscall3(SYS_READ, (u32)input_fd, (u32)rec, sizeof rec)) >= 16) {
        for (i = 0; i + 16 <= n; i += 16) {
            if (rec[i / 4] == INPUT_SCREEN) {
                request_screen(rec[i / 4 + 1], rec[i / 4 + 2]);
                continue;
            }
            if (rec[i / 4] == INPUT_UI_RESULT) {
                ui_result = (s32)rec[i / 4 + 2];
                ui_ready = 1;
                continue;
            }
            if (rec[i / 4] == INPUT_OPTION) {
                if (rec[i / 4 + 1] == OPTION_PAUSE) {
                    host_paused = rec[i / 4 + 2] != 0;
                    host_step = rec[i / 4 + 2] == 2;
                }
                if (rec[i / 4 + 1] == OPTION_POLYGONS) {
                    live.off = !rec[i / 4 + 2];
                    live.scene = rec[i / 4 + 2] == 2;
                    pe32_scene_reset();
                }
                if (rec[i / 4 + 1] == OPTION_COCKPIT) live.cockpit = rec[i / 4 + 2] != 0;
                if (rec[i / 4 + 1] == OPTION_HIDDEN) live.hidden = rec[i / 4 + 2] != 0;
                if (rec[i / 4 + 1] == OPTION_SAVE) save_wanted = 1;
                if (rec[i / 4 + 1] == OPTION_SPEED) set_clock_speed(rec[i / 4 + 2]);
                if (rec[i / 4 + 1] == OPTION_MAP) pe32_map_record(rec + i / 4);
                continue;
            }
            if (rec[i / 4] == INPUT_LIVE_DATA || rec[i / 4] == INPUT_LIVE_ORDER) {
                pe32_map_record(rec + i / 4);
                continue;
            }
            if (rec[i / 4] == PE32_INPUT_MOVE) rec[i / 4 + 1] += view_inset();
            pe32_user_input_event(rec[i / 4], rec[i / 4 + 1], rec[i / 4 + 2]);
        }
    }
    host_gone = n == 0;
}

/* Wait for the host without outliving it. */
static void host_wait(void)
{
    sleep_milliseconds(5);
    host_input_poll();
    if (host_gone) exit_process(0);
}

/* Mix DirectSound buffers for the time elapsed since the last frame and hand
 * the PCM (stereo S16, 44100 Hz) to the host. The fd is non-blocking: if the
 * host falls behind, the chunk is dropped rather than stalling the game. */
static void audio_pump(void)
{
    static short chunk[8192 * 2];
    u32 now = monotonic_milliseconds(), elapsed, owed, frames;
    elapsed = audio_last_ms ? now - audio_last_ms : 0;
    audio_last_ms = now;
    if (elapsed > 200) {
        elapsed = 200;
    }
    owed = elapsed * (PE32_DSOUND_RATE / 100) + audio_carry;
    frames = owed / 10;
    audio_carry = owed % 10;
    if (frames > 8192) {
        frames = 8192;
    }
    if (!frames) {
        return;
    }
    pe32_dsound_mix(chunk, frames);
    if (audio_fd >= 0) {
        syscall3(SYS_WRITE, (u32)audio_fd, (u32)chunk, frames * 4);
    }
}

/* Ask the host to run a native screen and wait for its answer. */
static int host_ui(int screen, int arg)
{
    u32 header[3];
    if (frame_fd < 0 || input_fd < 0) {
        return -2;
    }
    header[0] = 0xa10f0002u;
    header[1] = (u32)screen;
    header[2] = (u32)arg;
    write_all(frame_fd, header, sizeof header);
    ui_ready = 0;
    while (!ui_ready) {
        host_input_poll();
        if (!ui_ready) host_wait();
    }
    return (int)ui_result;
}

/* The EXE asks for capabilities just before deciding which input object
 * to keep. A fresh runner has no history of the host's SDL events. */
static void host_sync_gamepad(void)
{
    int present = host_ui(UI_SYNC_GAMEPAD, 0);
    if (present >= 0) {
        pe32_winmm_input_event(PE32_WINMM_PRESENT, present, 0);
    }
}

/* SetCursor from the guest. The host is between frames when it reads
 * this, or still finishing the previous frame's known-size payload. */
static void host_cursor(const struct pe32_cursor_desc *cursor)
{
    u32 header[3], extra[3];
    if (frame_fd < 0 || !cursor) {
        return;
    }
    header[0] = 0xa10f0003u;
    if (cursor->hidden || (!cursor->system && !cursor->argb)) {
        header[1] = 0;
        header[2] = 0;
        write_all(frame_fd, header, sizeof header);
        return;
    }
    if (cursor->system) {
        header[1] = 1;
        header[2] = (u32)cursor->system;
        write_all(frame_fd, header, sizeof header);
        return;
    }
    header[1] = 2;
    header[2] = (u32)cursor->width;
    extra[0] = (u32)cursor->height;
    extra[1] = (u32)cursor->hot_x;
    extra[2] = (u32)cursor->hot_y;
    write_all(frame_fd, header, sizeof header);
    write_all(frame_fd, extra, sizeof extra);
    write_all(frame_fd, cursor->argb,
              (u32)cursor->width * (u32)cursor->height * 4u);
}

static void host_present(const struct pe32_ddraw_frame *frame)
{
    u32 eyes = 1, inset = 0, width = frame->width;
    if (viewport.width && frame->width == viewport.eyes * A10_SCREEN_MAX_WIDTH &&
        frame->height == viewport.height) {
        eyes = viewport.eyes;
        inset = view_inset();
        width = viewport.width;
    }
    u32 header[3], y;
    /* The sim has already stored this frame's hover cursor. Send
     * WM_SETCURSOR before the frame bytes, so the host can read it as its
     * own message. */
    pe32_wnd_refresh_cursor();
    static unsigned char palette[1024];
    header[0] = 0xa10f0001u;
    header[1] = width * eyes;
    header[2] = frame->height;
    for (y = 0; y < 1024; y++) {
        palette[y] = frame->palette ? frame->palette[y] : (unsigned char)(y / 4);
    }
    static u8 mask[A10_SCREEN_MAX_WIDTH * VR_HEIGHT];
    const u8 *pixels = frame->pixels + inset;
    u32 pitch = frame->pitch;
    u8 *drawn = vr_desktop ? vr_desktop : live.target;
    int fits = drawn && width == read16(drawn + 0xc) &&
               frame->height >= read16(drawn + 0xe) && frame->height <= VR_HEIGHT &&
               width <= A10_SCREEN_MAX_WIDTH;
    int polygons = fits && live.target == drawn && live.count > LIVE_PROJECTION &&
                   frame->height <= live.height;
    if (polygons || (fits && vr_desktop && vr->panel_focal)) {
        /* BltFast can leave the last row and column of the primary
         * surface untouched. Read the completed cockpit directly, so
         * that border cannot be mistaken for HUD ink. */
        pixels = (u8 *)read32(drawn + 8);
        pitch = read16(drawn + 0x48);
        capture_mask(vr_desktop ? stereo.image : live.image, drawn, pixels, pitch,
                     width, frame->height, mask);
    }
    if (polygons) header[0] = A10_LIVE_FRAME;
    if (vr_desktop) {
        if (!fits) vr->panel_focal = 0;
        vr_finish(palette, pixels, pitch, mask, width, frame->height);
    }
    u32 scene_size;
    const u32 *scene = pe32_scene_message(&scene_size);
    if (scene && polygons) write_all(frame_fd, scene, scene_size * sizeof *scene);
    else if (scene) pe32_scene_reset();     /* the host lacks its meshes */
    if (scene && polygons) {
        int ours = cockpit_wanted() && live.has_panel && send_panel(width, frame->height);
        live.count = LIVE_PROJECTION;
        if (is_bare(ours, mask, width, frame->height)) header[0] = A10_BARE_FRAME;
    }
    write_all(frame_fd, header, sizeof header);
    write_all(frame_fd, palette, sizeof palette);
    for (y = 0; header[0] != A10_BARE_FRAME && y < frame->height; y++) {
        const u8 *row = pixels + y * pitch;
        write_all(frame_fd, row, width);
        if (eyes == 2) write_all(frame_fd, row + A10_SCREEN_MAX_WIDTH, width);
    }
    if (polygons) {
        u32 info[2] = {live.count, live.target[0x92]};
        write_all(frame_fd, info, sizeof info);
        write_all(frame_fd, live.words, live.count * sizeof *live.words);
        if (header[0] != A10_BARE_FRAME) write_all(frame_fd, mask, width * frame->height);
    }
    live.target = 0;
    audio_pump();
    host_input_poll();
    if (host_paused) {
        u32 since = monotonic_milliseconds();
        while (host_paused && !host_step) host_wait();
        host_step = 0;
        clock_paused += monotonic_milliseconds() - since;
    }
}

static u32 parse_number(const char *s)
{
    u32 v = 0;
    while (*s >= '0' && *s <= '9') {
        v = v * 10 + (u32)(*s++ - '0');
    }
    return v;
}

/* "W,W,...,FUEL": 11 weapon ids and the fuel. */
static int parse_loadout(const char *s, unsigned char out[PE32_LOADOUT_SIZE])
{
    int i;
    for (i = 0; i < 12; ++i) {
        u32 value;
        if (*s < '0' || *s > '9') return 0;
        value = parse_number(s);
        while (*s >= '0' && *s <= '9') ++s;
        if (*s != (i < 11 ? ',' : 0)) return 0;
        if (*s) ++s;
        if (i < 11) {
            if (value > 17) return 0;
            out[i] = (unsigned char)value;
        } else {
            int k;
            for (k = 0; k < 4; ++k) out[11 + k] = (unsigned char)(value >> 8 * k);
        }
    }
    return 1;
}

static void stub_report(const char *dll, const char *name)
{
    print_error("stub called: ");
    print_error(dll);
    print_error("!");
    print_error(name);
    print_error("\n");
}

static const char runner_usage[] =
    "Usage: a10-pe32-native IMAGE [DLL] [OPTIONS]\n"
    "Freestanding i386 runner for A10Cuba.exe (IMAGE) and A10Sim.dll (DLL).\n"
    "To play, use a10cuba (nix run .#a10cuba) or a10-sdl-host, which start\n"
    "this runner; on its own it only inspects or runs the game headless.\n"
    "\n"
    "Without options it maps the modules and reports their layout.\n"
    "  --link            also bind imports and report missing Win32 APIs\n"
    "  --run-entry       link and run the EXE\n"
    "  --mission N       start mission N without the mission screen. 1-16 are\n"
    "                    in the game's list, 17-20 the network arenas\n"
    "  --loadout W,...,FUEL\n"
    "                    with --mission: weapon ids of the 11 stations, and fuel\n"
    "  --opengl          stream live polygons to the SDL host\n"
    "  --stereo          draw side by side (--screen is per eye)\n"
    "  --vr-fd FD        shared OpenXR mailbox from the SDL host, which can ask\n"
    "                    for both eyes at any time\n"
    "  --eye-offset N    stereo, -128 to 128 per eye (default 16, negative for cross-eye)\n"
    "  --screen WxH      display size, at least 640x480. The game renders at\n"
    "                    the cockpit-art height that fits (480, 624, 768, 870)\n"
    "                    and, on wide displays, at that aspect (Hor+, at most\n"
    "                    2040 wide). Without it the game picks its mode\n"
    "  --auto-accept     accept the original dialogs automatically\n"
    "  --dump-frame PPM  write each presented frame to PPM\n"
    "  --state-fd FD     saved games wait on this socket for their number\n"
    "  --record          send the player's input to the host (replay_log.h)\n"
    "  --replay-fd FD    fly with such input from a file\n"
    "  --frame-fd N, --input-fd N, --audio-fd N\n"
    "                    pipes to a host (a10-sdl-host)\n"
    "  --resizable       follow host window aspect changes in flight\n"
    "  --sync-gamepad    request gamepad state over the host pipes at mission start\n"
    "  -h, --help        show this help\n";

int pe32_main(int argc, char **argv)
{
    struct pe32_module modules[2] = { {0}, {0} };
    int module_count = 0, link = 0, execute = 0, mission = -1, i;
    int opengl = 0, resizable = 0, stereo_enabled = 0, eye_offset = A10_EYE_OFFSET;
    unsigned screen_width = 0, screen_height = 0;
    int record = 0;
    pe32_heap_set_backend(map_heap_pages, unmap_heap_pages);
    pe32_winmm_set_clock(monotonic_milliseconds);
    pe32_proc_set_backend(exit_process, sleep_milliseconds);
    pe32_io_set_backend(read_standard_fd, write_standard_fd, type_standard_fd);
    pe32_io_set_file_backend(open_game_read, close_game_fd,
                             seek_game_fd, size_game_fd);
    pe32_io_set_stat_backend(stat_game_fd);
    pe32_io_set_directory_backend(open_game_directory, next_game_directory);
    for (i = 1; i < argc; ++i) {
        if (strings_equal(argv[i], "--help") || strings_equal(argv[i], "-h")) {
            print(runner_usage);
            return 0;
        }
    }
    if (argc < 2 || argc > 32) {
        print_error(runner_usage);
        return 2;
    }
    for (i = 1; i < argc; ++i) {
        if (strings_equal(argv[i], "--run-entry")) {
            execute = 1;
            link = 1;
        } else if (strings_equal(argv[i], "--resizable")) {
            resizable = 1;
        } else if (strings_equal(argv[i], "--opengl")) {
            opengl = 1;
        } else if (strings_equal(argv[i], "--stereo")) {
            stereo_enabled = 1;
        } else if (strings_equal(argv[i], "--eye-offset") && i + 1 < argc) {
            stereo_enabled = 1;
            if (!a10_parse_eye_offset(argv[++i], &eye_offset)) {
                print_error("PE32: --eye-offset must be an integer from -128 to 128\n");
                return 2;
            }
        } else if (strings_equal(argv[i], "--auto-accept")) {
            pe32_wnd_set_auto_accept(1);
        } else if (strings_equal(argv[i], "--dump-frame") && i + 1 < argc) {
            dump_frame_path = argv[++i];
            pe32_ddraw_set_present(dump_frame);
        } else if (strings_equal(argv[i], "--frame-fd") && i + 1 < argc) {
            frame_fd = (s32)parse_number(argv[++i]);
            pe32_ddraw_set_present(host_present);
            pe32_user_set_cursor_notify(host_cursor);
        } else if (strings_equal(argv[i], "--vr-fd") && i + 1 < argc) {
            u32 fd = parse_number(argv[++i]), low, high;
            if (size_game_fd(fd, &low, &high) < 0 || high || low != sizeof *vr) {
                print_error("PE32: invalid VR mailbox size\n");
                return 2;
            }
            vr = map_memory(0, sizeof *vr, PROT_READ | PROT_WRITE, MAP_SHARED, (s32)fd);
            if (!vr) {
                print_error("PE32: cannot map VR mailbox\n");
                return 1;
            }
        } else if (strings_equal(argv[i], "--state-fd") && i + 1 < argc) {
            state_fd = (s32)parse_number(argv[++i]);
            state_loaded = forget_input;
        } else if (strings_equal(argv[i], "--record")) {
            record = 1;
        } else if (strings_equal(argv[i], "--replay-fd") && i + 1 < argc) {
            const u32 size = REPLAY_LIMIT * REPLAY_WORDS * sizeof(u32);
            u32 fd = parse_number(argv[++i]), used = 0;
            s32 n;
            while ((n = syscall3(SYS_READ, fd, (u32)pe32_replay_buffer() + used, size - used)) > 0)
                used += (u32)n;
            (void)syscall1(SYS_CLOSE, fd);
            pe32_replay_play(used / (REPLAY_WORDS * sizeof(u32)));
            record = 1;
        } else if (strings_equal(argv[i], "--audio-fd") && i + 1 < argc) {
            audio_fd = (s32)parse_number(argv[++i]);
        } else if (strings_equal(argv[i], "--mission") && i + 1 < argc) {
            mission = (int)parse_number(argv[++i]) - 1;
            pe32_wnd_set_mission(mission);
        } else if (strings_equal(argv[i], "--loadout") && i + 1 < argc) {
            unsigned char loadout[PE32_LOADOUT_SIZE];
            if (!parse_loadout(argv[++i], loadout)) {
                print_error("PE32: --loadout must be 11 weapon ids from 0 to 17 and the fuel\n");
                return 2;
            }
            pe32_wnd_set_loadout(loadout);
        } else if (strings_equal(argv[i], "--input-fd") && i + 1 < argc) {
            input_fd = (s32)parse_number(argv[++i]);
            pe32_sys_prefer_joystick();
            pe32_user_set_input_poll(host_input_poll);
            pe32_wnd_set_ui(host_ui);
        } else if (strings_equal(argv[i], "--sync-gamepad")) {
            pe32_winmm_set_joystick_sync(host_sync_gamepad);
        } else if (strings_equal(argv[i], "--screen") && i + 1 < argc) {
            if (!a10_screen_parse(argv[++i], &screen_width, &screen_height) ||
                screen_width < 640 || screen_height < 480) {
                print_error("PE32: --screen must be WxH, at least 640x480\n");
                return 2;
            }
            /* Only tier heights keep the cockpit art in place: fit the
             * size like a window of that size. */
            a10_screen_for_window(screen_width, screen_height,
                                  &screen_width, &screen_height);
        } else if (strings_equal(argv[i], "--link")) {
            link = 1;
        } else if (argv[i][0] == '-' || module_count == 2) {
            print_error("PE32: unknown option or too many modules (see --help)\n");
            return 2;
        } else {
            if (load_file(argv[i], &modules[module_count]) != 0) {
                return 1;
            }
            ++module_count;
        }
    }
    if (!module_count) {
        print_error("PE32: missing IMAGE\n");
        return 2;
    }
    if (resizable) {
        if (module_count != 2 || !screen_width || frame_fd < 0 || input_fd < 0) {
            print_error("PE32: --resizable needs the game, --screen and host pipes\n");
            return 2;
        }
        viewport.width = viewport.pending = screen_width;
        viewport.height = screen_height;
        viewport.eyes = stereo_enabled ? 2 : 1;
        screen_width = A10_SCREEN_MAX_WIDTH;
    }
    if (opengl && (stereo_enabled || module_count != 2 || frame_fd < 0)) {
        print_error("PE32: --opengl requires the game and a frame pipe without --stereo\n");
        return 2;
    }
    if (vr && (stereo_enabled || frame_fd < 0)) {
        print_error("PE32: VR requires a frame pipe and no --stereo\n");
        return 2;
    }
    if (stereo_enabled || vr) {
        if (module_count != 2) {
            print_error("PE32: stereo requires A10Cuba.exe and A10Sim.dll\n");
            return 2;
        }
        if (!screen_width) {
            screen_width = 640;
            screen_height = 480;
        }
        if (install_stereo(&modules[1], screen_width, screen_height, eye_offset) < 0) {
            return 1;
        }
    }
    if (opengl || (resizable && !stereo_enabled)) {
        if (install_render_hooks(&modules[1], screen_width, screen_height, opengl) < 0) {
            print_error("PE32: unexpected A10Sim.dll, cannot install render hooks\n");
            return 1;
        }
    }
    if (module_count == 2) {
        /* Only missions of the Mac game need it: another DLL still runs. */
        (void)pe32_theater_install(modules[1].image, modules[1].size);
        if (pe32_arena_install(modules[0].image, modules[0].size) == 0) {
            pe32_wnd_set_rows(pe32_arena_select);
        } else if (arena_of(mission) >= 0) {
            print_error("PE32: unexpected A10Cuba.exe, cannot start the network arenas\n");
            return 1;
        }
    }
    if (record && (module_count != 2 ||
                   pe32_replay_install(modules[0].image, modules[0].size,
                                       modules[1].image, modules[1].size) < 0)) {
        print_error("PE32: unexpected A10Cuba.exe, cannot record or replay\n");
        return 1;
    }
    if (screen_width && apply_screen(&modules[0], screen_width, screen_height) < 0) {
        return 1;
    }
    if (screen_width && module_count == 2 &&
        install_focal_hook(&modules[1], screen_width, screen_height) < 0) {
        if (resizable) {
            print_error("PE32: unexpected A10Sim.dll, cannot install resizable viewport\n");
            return 1;
        }
        print_error("PE32: unexpected A10Sim.dll, keeping its field of view\n");
    } else if (screen_width && module_count == 2 &&
               install_cockpit_mouse_hook(&modules[0]) < 0) {
        print_error("PE32: unexpected A10Cuba.exe, cockpit clicks stay unshifted\n");
    }
    if (link) {
        pe32_stubs_set_logger(stub_report);
        pe32_win32_initialize(modules, (u32)module_count);
        for (i = 0; i < module_count; ++i) {
            enum pe32_link_status status;
            u32 linked_count = 0;
            print("Binding ");
            print(modules[i].path);
            print("...\n");
            status = pe32_bind_imports_with_host(
                &modules[i], modules, (u32)module_count,
                link_report, (void *)0, &linked_count,
                pe32_win32_resolve_import, (void *)0);
            if (status != PE32_LINK_OK) {
                print_error("PE32: module imports not fully resolved\n");
                return 1;
            }
            print("  linked functions: ");
            print_decimal(linked_count);
            print("\n");
        }
    }
    if (execute) {
        host_input_poll();
        int (*entry_point)(void);
        int result;
        for (i = 0; i < module_count; ++i) {
            if (modules[i].tls_rva || modules[i].tls_size) {
                print_error("PE32: cannot execute modules with TLS yet\n");
                return 1;
            }
        }
        if (install_teb() < 0) {
            print_error("PE32: cannot install thread block\n");
            return 1;
        }
        for (i = 1; i < module_count; ++i) {
            /* DLL_PROCESS_ATTACH: Windows runs this inside LoadLibrary. */
            if (modules[i].entry_rva) {
                int (__attribute__((stdcall)) *dll_main)(u32, u32, u32) =
                    (int (__attribute__((stdcall)) *)(u32, u32, u32))(
                        modules[i].image + modules[i].entry_rva);
                print("Attaching DLL...\n");
                dll_main(modules[i].base, 1, 0);
            }
        }
        print("Executing x86 entry point...\n");
        entry_point = (int (*)(void))(modules[0].image + modules[0].entry_rva);
        result = entry_point();
        print("Entry returned ");
        print_decimal((u32)result);
        print("\n");
    }
    return 0;
}
