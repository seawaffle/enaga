#include "kernel.h"
#include "ff.h"

/* Files written from the computer through the debug port (FILE_INFO, FILE_BEGIN, FILE_DATA, FILE_END in
 * usb_debug.c): an app's data files, which the Apps page sends with the app (the review's E11; docs/design.md
 * "Data files with an app"). Only under /ENAGA/DATA/<folder>/, the folder a package name (A-Z, 0-9, _ and -), the
 * rest of the path without "." or ".." parts. A file goes to /ENAGA/RECEIVE.NEW as it comes, and only when its
 * size and CRC-32 are right is it renamed to <path>, so a transfer cut short leaves no half file under the real name.
 * FILE_BEGIN stops the running app first, as APP_BEGIN does: the files are its own and it may have them open.
 * All of it runs in the main loop (the debug port's requests), like the app install's card writes. */
#define DATA_DIR "/ENAGA/DATA/"
#define PATH_MAX_BYTES 200                    /* the path, inside FatFs's 255 */

static FIL rx_file;
/* A file comes in as Enaga's own RX_NEW, never a name beside it (the review of 2026-12-17: KIT.BIN.NEW, someone's
 * file, was taken for the temporary one); the old one waits as RX_OLD until the new one has its name. */
#define RX_OLD "/ENAGA/RECEIVE.OLD"
static const char rx_new[] = "/ENAGA/RECEIVE.NEW";
static char rx_path[PATH_MAX_BYTES + 8];
static u32 rx_size, rx_got, rx_crc, rx_want_crc;
static int rx_open;

/* The path if it is one a computer may write, else 0. */
static int path_ok(const char *path)
{
    unsigned i, part = 0, n = 0;
    for (i = 0; DATA_DIR[i]; i++)
        if (path[i] != DATA_DIR[i]) return 0;
    for (; path[i]; i++, n++) {
        char c = path[i];
        if (i >= PATH_MAX_BYTES) return 0;
        if (c == '/') {
            if (n == 0 || (part == 0 && n > APPS_FOLDER - 1)) return 0;   /* an empty part; a long folder */
            if (n <= 2 && path[i - 1] == '.' && (n == 1 || path[i - 2] == '.')) return 0;   /* "." or ".." */
            part++;
            n = (unsigned)-1;
            continue;
        }
        if (part == 0 && !((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return 0;
        if ((unsigned char)c < 0x20 || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' ||
            c == '>' || c == '|')
            return 0;
    }
    if (n == 0 || part == 0) return 0;        /* ends in "/", or names only the folder */
    if (n <= 2 && path[i - 1] == '.' && (n == 1 || path[i - 2] == '.')) return 0;
    return 1;
}

static void make_parents(const char *path)    /* every folder above the file */
{
    char at[PATH_MAX_BYTES + 8];
    unsigned i;
    for (i = 0; path[i]; i++) {
        at[i] = path[i];
        if (path[i] == '/' && i > 0) {
            at[i] = 0;
            f_mkdir(at);                      /* there already: fine */
            at[i] = '/';
        }
    }
}

static u32 crc_update(u32 crc, const u8 *data, u32 bytes)   /* IEEE CRC-32, as enaga_crc32, a piece at a time */
{
    for (u32 i = 0; i < bytes; i++) {
        crc ^= data[i];
        for (int bit = 0; bit < 8; bit++) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return crc;
}

static void rx_abandon(void)
{
    if (rx_open) {
        f_close(&rx_file);
        f_unlink(rx_new);
    }
    rx_open = 0;
}

/* FILE_INFO: 1 and the size if the file is there, 0 if not; a negative number when the request is refused. */
int card_file_info(const char *path, u32 *size)
{
    FILINFO info;
    if (!path_ok(path)) return -1;
    if (!files_mounted()) return -2;
    if (f_stat(path, &info) != FR_OK || (info.fattrib & AM_DIR)) return 0;
    *size = (u32)info.fsize;
    return 1;
}

const char *card_file_begin(const char *path, u32 size, u32 crc)
{
    unsigned i;
    rx_abandon();
    if (!path_ok(path)) return "BAD PATH";
    if (!files_mounted()) return "NO CARD";
    apps_stop_for_files();                    /* its own files, which it may have open */
    for (i = 0; path[i]; i++) rx_path[i] = path[i];
    rx_path[i] = 0;
    make_parents(rx_path);
    if (f_open(&rx_file, rx_new, FA_WRITE | FA_CREATE_ALWAYS) != FR_OK) return "WRITE FAILED";
    rx_open = 1;
    rx_size = size;
    rx_got = 0;
    rx_crc = 0xFFFFFFFFu;
    rx_want_crc = crc;
    return 0;
}

const char *card_file_data(u32 offset, const u8 *data, u32 bytes)
{
    UINT put;
    if (!rx_open) return "NOT RECEIVING";
    if (offset != rx_got || bytes > rx_size - rx_got) return "OUT OF ORDER";
    if (f_write(&rx_file, data, bytes, &put) != FR_OK || put != bytes) { rx_abandon(); return "WRITE FAILED"; }
    rx_crc = crc_update(rx_crc, data, bytes);
    rx_got += bytes;
    watchdog_feed();
    return 0;
}

u32 card_file_next(void) { return rx_got; }

const char *card_file_end(void)
{
    int had;
    if (!rx_open) return "NOT RECEIVING";
    if (rx_got != rx_size) { rx_abandon(); return "INCOMPLETE"; }
    if (~rx_crc != rx_want_crc) { rx_abandon(); return "FILE CRC ERROR"; }
    rx_open = 0;
    if (f_close(&rx_file) != FR_OK) { f_unlink(rx_new); return "WRITE FAILED"; }
    f_unlink(RX_OLD);
    had = f_rename(rx_path, RX_OLD) == FR_OK; /* the old one, if any, aside until the new one has its name */
    if (f_rename(rx_new, rx_path) != FR_OK) {
        if (had) f_rename(RX_OLD, rx_path);
        f_unlink(rx_new);
        return "WRITE FAILED";
    }
    f_unlink(RX_OLD);
    return 0;
}
