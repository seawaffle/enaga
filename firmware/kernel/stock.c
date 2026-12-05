#include "kernel.h"
#include "ff.h"
#include "../pru/pru_script.h"

/* STOCK FIRMWARE: the original firmware started from the Enaga menu, and Enaga back when the user switches it off,
 * with no power cycle (docs/design.md "The stock firmware from the menu"; the experiment that found each step is
 * the PRU app's STEP 15 on branch pru-experiment). A SmplTrek with BOOT 1.0.17; the firmwares in `known` below,
 * each checked on smpltrek-re's emulator (docs/design.md has how).
 *
 * The user copies Sonicware's update files into /STOCK on the card, any number, each under any name ending .bin:
 * SmplTrek's, and Lofi-12 XT's and CyDrums's (the same board), as Sonicware publishes them or palette-swapped
 * (smpltrek-re tools/palette_swap.py rewrites only the family word and the two CRCs). Choosing the menu line stops
 * the running app (as USB DRIVE does) and lists them by the version in each file's header, named from `known` (the
 * versions of the three differ); a version not there is listed but can't be chosen. OK on one reads its SYSTEM part
 * (only: SmplTrek's files before 3.0 carry 25 MB of content before it) and checks it (stock_check): its CRC with
 * any of the three devices' seeds, and its code's CRC-32 the one `known` has for that version. Then the page says
 * to hold POWER, and POWER hands over (stock_start):
 *
 *   - Enaga stops: interrupts off, the backstop and its exception off, USB0 through reset (the computer sees the
 *     unit leave), the audio as at power-on (Hako's stock/main.c), PINMUX8's power nibbles as at reset (stock's
 *     power manager, like the bootloader's, otherwise skips its power-on path and never switches off), the
 *     interrupt selectors as at reset;
 *   - the way back goes where none of `known` ever writes (0xC2DBD000-0xC3400000 is free in all of them, the
 *     emulator): at STUB a stub
 *     (return_target) and the bootloader as it was in DDR when Enaga started (stock_boot keeps a copy: an app's
 *     memory covers the bootloader's place, 0xC7000000);
 *   - PRU0 is given a script (pru_script.S, an interpreter): wait 3 s (stock drops the power hold for its first
 *     0.5 s), then watch the hold. Stock lets go of it when POWER switches it off; the PRU then, only if POWER is
 *     still held (an auto power-off is let go: the bootloader does nothing without POWER), sets the hold again,
 *     starts PRU1's keeper (it sets the hold every 10 us, so nothing switches the unit off meanwhile), holds the DSP
 *     in local reset, quiesces what stock had running (USB0's controller reset, McASP0 stopped, EDMA's events and
 *     interrupts off: no module switched off, unit session 14), and lets the DSP go at the stub, which puts the
 *     bootloader back and enters it as at a power-on. The bootloader loads Enaga; Enaga stops the keeper
 *     (stock_boot). After 20 s the PRU stops the keeper too, so a return that fails can't keep the unit on.
 *   - stock's sections are copied into place, the caches written back, and the DSP jumps to stock's entry. POWER is
 *     still held: stock takes the power hold only when POWER is held as it starts.
 *
 * Stock never writes the flash outside its own settings block (smpltrek-re SAFETY.md), so Enaga's image stays. */

#define STOCK_DIR       "/STOCK"
#define STOCK_FILES     8                     /* listed; more are left out */
#define STOCK_NAME      64                    /* bytes for a file name, with the NUL; longer ones are left out */
#define STOCK_BUFFER    ENAGA_APP_BASE        /* the SYSTEM part; the app is stopped first */
#define STOCK_MAX       (3u << 20)            /* its size (the largest known, CyDrums 2.0.97's: 2,389,141 bytes) */
#define STOCK_LOW       (STOCK_BUFFER + STOCK_MAX)   /* where its sections may go: above the buffer (the known ones */
                                                     /* from 0xC132B318, SmplTrek 1.2.86's) and below STUB (to */
                                                     /* 0xC2DBC698, Lofi-12 XT 1.5.205's) */
#define STUB            0xC3000000u           /* return_target, 1 KiB aligned for HOST1CFG */
#define STASH           0xC3001000u           /* the bootloader's loaded sections, as return_target copies them */

/* BOOT 1.0.17 (smpltrek-re work/a4/boot-1.0.17, from a unit's flash dump): its loaded sections, the code section's
 * 32-bit sum of little-endian words, and its entry's first instruction. */
#define BOOT_LOADED     0xC7074628u
#define BOOT_LOADED_END 0xC70AEA60u
#define BOOT_TEXT       0xC7074800u
#define BOOT_TEXT_BYTES 205760u
#define BOOT_TEXT_SUM   0x03AD47D3u
#define BOOT_ENTRY      0xC70A1160u
#define BOOT_ENTRY_WORD 0x0000A35Au           /* mvk .L2 0,b0 */

#define SYSCFG0         0x01C14000u
#define KICK0R          (SYSCFG0 + 0x38u)
#define KICK1R          (SYSCFG0 + 0x3Cu)
#define KICK0           0x83E70B13u
#define KICK1           0x95A4F1E0u
#define HOST1CFG        (SYSCFG0 + 0x44u)
#define PINMUX8         (SYSCFG0 + 0x140u)
#define PINMUX8_POWER   0x80000008u           /* nibble 0 GP3[7] power source, 7 GP3[0] POWER */
#define PSC_PTCMD       0x120u
#define PSC_PTSTAT      0x128u
#define PSC_MDSTAT      0x800u
#define PSC_MDCTL       0xA00u
#define PSC0_PRU        13
#define PSC0_DSP        15
#define PSC1_USB0       1
#define PRU0_DRAM       0x01C30000u
#define PRU1_DRAM       0x01C32000u
#define PRU0_CONTROL    0x01C37000u
#define PRU1_CONTROL    0x01C37800u
#define PRU0_IRAM       0x01C38000u
#define PRU1_IRAM       0x01C3C000u
#define PRU1_CONTROL_LOCAL 0x7800u            /* as PRU0 sees it */
#define PRU_D_SCRIPT    0x00u                 /* pru_script.S's data RAM: the script's address */
#define PRU_D_MARK      0x10u                 /* its "step" word: STOCK_MARK while a hand-over's script is there */
#define STOCK_MARK      0x53544B31u           /* "STK1" */
#define SCRIPT_RAM      0x80001000u           /* shared RAM, which stock never writes (the emulator) */
#define SCRIPT_MAX      64
#define GPIO_IN23       0x01E26048u           /* GP3[0], bit 16: POWER, low while held */
#define POWER_KEY       (1u << 16)
#define GPIO_OUT45      0x01E26064u
#define GPIO_SET45      0x01E26068u
#define POWER_HOLD      (1u << 11)
#define POWER_BITS      ((1u << 11) | (1u << 15))   /* GP4[11] and GP4[15] (Hako's keeper) */
#define GPIO_DIR89      0x01E260B0u
#define GPIO_OUT89      0x01E260B4u
#define USB0_CTRLR      0x01E00004u
#define MCASP0_GBLCTL   0x01D00044u
#define EDMA_CC0        0x01C00000u
#define TIMER2          0x01F0C000u           /* the backstop's */
#define INTMUX1         0x01800104u
#define L2CFG           0x01840000u
#define L1PCFG          0x01840020u
#define L1DCFG          0x01840040u
#define MAR(n)          (0x01848000u + 4u * (n))
extern u32 cache_at_entry[12];                /* hal/cache.c: the cache registers as the bootloader left them */
#define PRU_US          93u                   /* DELAY counts a microsecond: 2 PRU cycles each, 186 MHz */

enum { END = 0, WRITE = 1, DELAY = 3, SKIPZERO = 6, JUMP = 7 };

/* The firmwares that round-trip on smpltrek-re's emulator (tests/test_stock.py): started from the menu, used,
 * switched off with POWER, Enaga back, nothing written at STUB or in the shared RAM. The CRC is zlib's CRC-32 of the
 * SYSTEM part past its 36-byte header (the sections), which a palette swap leaves alone. */
static const struct { const char *name; u32 version[3]; u32 crc; } known[] = {
    { "SMPLTREK", { 1, 0, 65 }, 0xAC467C18u },
    { "SMPLTREK", { 1, 1, 72 }, 0x2426A24Du },
    { "SMPLTREK", { 1, 2, 86 }, 0xB174353Fu },
    { "SMPLTREK", { 1, 3, 90 }, 0x31E644C0u },
    { "SMPLTREK", { 1, 4, 99 }, 0x2E344494u },
    { "SMPLTREK", { 2, 0, 129 }, 0x6F13F8F8u },
    { "SMPLTREK", { 3, 0, 148 }, 0xF242E16Eu },
    { "SMPLTREK", { 3, 2, 174 }, 0xC3DF5BA4u },
    { "LOFI-12 XT", { 1, 1, 156 }, 0xB0F50524u },
    { "LOFI-12 XT", { 1, 2, 179 }, 0x0EA006E2u },
    { "LOFI-12 XT", { 1, 5, 205 }, 0xF9AABF91u },
    { "CYDRUMS", { 1, 1, 84 }, 0x539F7C7Au },
    { "CYDRUMS", { 2, 0, 97 }, 0xC0FF52C6u },
};
#define KNOWN (sizeof known / sizeof known[0])
static const u32 mmtd_seeds[3] = { 0x1FC67D2Fu, 0x2929E2B7u, 0x2C577CBBu };   /* SmplTrek, Lofi-12 XT, CyDrums */

static int known_version(const u32 *v)        /* its index in known, or -1 */
{
    unsigned i;
    for (i = 0; i < KNOWN; i++)
        if (known[i].version[0] == v[0] && known[i].version[1] == v[1] && known[i].version[2] == v[2]) return (int)i;
    return -1;
}

static const char *family_name(u32 family)
{
    return family == 5 ? "SMPLTREK" : family == 12 ? "LOFI-12 XT" : family == 8 ? "CYDRUMS" : 0;
}

static u32 boot_copy[(BOOT_LOADED_END - BOOT_LOADED) / 4];   /* the bootloader as in DDR at Enaga's start */
typedef char stash_matches_return_target[STASH + (BOOT_LOADED_END - BOOT_LOADED) == 0xC303B438u ? 1 : -1];
static int boot_saved;                        /* 1: boot_copy holds what looked like BOOT 1.0.17 */
static int came_back;                         /* this start is a return from stock */

/* The page: LISTING until it has been drawn once (reading the headers takes a moment), then LIST; OK on a file:
 * LOADING until drawn, then READY or PROBLEM. CLR goes back a step. */
enum { CLOSED, LISTING, LIST, LOADING, READY, PROBLEM };
static int page, page_drawn;
enum { FILE_OK = 1, FILE_OTHER_VERSION, FILE_UNKNOWN };
static struct {
    char name[STOCK_NAME];
    const char *device;                       /* known's name, else the family word's */
    u32 version[3], system_at, system_size;   /* the SYSTEM part's place in the file */
    int kind, known;
} files[STOCK_FILES];
static int file_count, cursor;
static const char *page_problem;
enum { HELP_COPY = 1, HELP_BOOTLOADER };
static int page_help;                         /* what the page says under the problem */
static const u8 *system_block;                /* the chosen file's SYSTEM part, once checked */

static u32 le32(const u8 *p) { return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24; }

static int module_on(u32 psc, unsigned module) { return (REG32(psc + PSC_MDSTAT + 4 * module) & 0x1F) == 3; }

static void module_set(u32 psc, unsigned module, u32 next)   /* as Hako's stock/main.c does, interrupts off */
{
    while (REG32(psc + PSC_PTSTAT) & 1) {}
    REG32(psc + PSC_MDCTL + 4 * module) = (REG32(psc + PSC_MDCTL + 4 * module) & ~0x1Fu) | next;
    REG32(psc + PSC_PTCMD) = 1;
    while (REG32(psc + PSC_PTSTAT) & 1) {}
    while ((REG32(psc + PSC_MDSTAT + 4 * module) & 0x1F) != next) {}
}

/* Main, after the BSS is cleared and before anything can reuse the bootloader's memory (as device_detect). The
 * copy is kept only when the entry's first instruction is BOOT 1.0.17's (one read: start-up isn't slowed where
 * there is no bootloader, as in the emulator's tests); boot_known checks the whole code section later. */
void stock_boot(void)
{
    u32 i;
    if (module_on(PSC0, PSC0_PRU)) {          /* a hand-over's PRUs: the keeper would hold the power on for good */
        came_back = REG32(PRU0_DRAM + PRU_D_MARK) == STOCK_MARK;
        REG32(PRU1_CONTROL) = 0;
        REG32(PRU0_CONTROL) = 0;
        REG32(PRU0_DRAM + PRU_D_MARK) = 0;
    }
    if (device_id != ENAGA_DEVICE_SMPLTREK || REG32(BOOT_ENTRY) != BOOT_ENTRY_WORD) return;
    for (i = 0; i < sizeof boot_copy / 4; i++) boot_copy[i] = ((const u32 *)BOOT_LOADED)[i];
    boot_saved = 1;
}

/* The copy's code section summed as smpltrek-re's dump gives it: 1 when it is BOOT 1.0.17. */
static int boot_known(void)
{
    const u32 *p = boot_copy + (BOOT_TEXT - BOOT_LOADED) / 4;
    u32 sum = 0, i;
    if (!boot_saved) return 0;
    for (i = 0; i < BOOT_TEXT_BYTES / 4; i++) sum += p[i];
    return sum == BOOT_TEXT_SUM;
}

void stock_log(void) { if (came_back) log_line("BACK FROM STOCK FIRMWARE"); }

int stock_available(void) { return device_id == ENAGA_DEVICE_SMPLTREK; }

/* zlib's CRC-32 from `seed` over a block, its own CRC field (at crc_at) counted as zeros */
static u32 crc_skip(const u8 *p, u32 n, u32 crc_at, u32 seed)
{
    static u32 table[256];
    u32 crc = ~seed, i;
    if (!table[1])
        for (i = 0; i < 256; i++) {
            u32 c = i;
            int k;
            for (k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ c >> 1 : c >> 1;
            table[i] = c;
        }
    for (i = 0; i < n; i++) crc = table[(crc ^ (i - crc_at < 4 ? 0 : p[i])) & 0xFF] ^ crc >> 8;
    return ~crc;
}

/* A SYSTEM part, an mmtd block (smpltrek-re tools/sonicware_integrity.py: size +4, CRC +8, version +16, entry +28,
 * sections from +36 of "sect", address, length and bytes), against known[k]: its CRC zlib's from one of the three
 * devices' seeds (its own, or the one a palette swap gave it), the sections between STOCK_LOW and STUB with the
 * entry inside one, and the sections' CRC known[k]'s. 0, or why not. */
static const char *stock_check(const u8 *m, u32 size, int k)
{
    u32 i, n, entry, p = 36;
    int entry_in = 0, crc_ok = 0;
    if (size < 36 || m[0] != 'm' || m[1] != 'm' || m[2] != 't' || m[3] != 'd' || le32(m + 4) != size)
        return "NOT A STOCK FILE";
    for (i = 0; i < 3 && !crc_ok; i++) crc_ok = crc_skip(m, size, 8, mmtd_seeds[i]) == le32(m + 8);
    if (!crc_ok) return "FILE DAMAGED";
    n = le32(m + 32);
    entry = le32(m + 28);
    if (n == 0 || n > 64) return "NOT A STOCK FILE";
    for (i = 0; i < n; i++) {
        u32 addr, len;
        if (p + 12 > size || m[p] != 's' || m[p + 1] != 'e' || m[p + 2] != 'c' || m[p + 3] != 't')
            return "NOT A STOCK FILE";
        addr = le32(m + p + 4);
        len = le32(m + p + 8);
        if (len > size - p - 12 || addr < STOCK_LOW || addr > STUB || len > STUB - addr) return "NOT SUPPORTED";
        entry_in |= entry >= addr && entry - addr < len;
        p += 12 + len;
    }
    if (!entry_in || p != size) return "NOT A STOCK FILE";
    if (crc_skip(m + 36, size - 36, size - 36, 0) != known[k].crc) return "UNKNOWN BUILD";   /* no field to skip */
    system_block = m;
    return 0;
}

static int decimal(char *dst, u32 v)          /* v's digits, no NUL; how many */
{
    char digits[10];
    int k = 0, n = 0;
    do { digits[k++] = (char)('0' + v % 10u); v /= 10u; } while (v);
    while (k) dst[n++] = digits[--k];
    return n;
}

static void version_text(char *out, const u32 *v)   /* "3.2.174" */
{
    int n = decimal(out, v[0]);
    out[n++] = '.';
    n += decimal(out + n, v[1]);
    out[n++] = '.';
    n += decimal(out + n, v[2]);
    out[n] = 0;
}

static void copy(char *dst, unsigned size, const char *src)
{
    unsigned i;
    for (i = 0; i + 1 < size && src[i]; i++) dst[i] = src[i];
    dst[i] = 0;
}

static unsigned strlen7(const char *t) { unsigned n = 0; while (t[n]) n++; return n; }

static void firmware_text(char *out, int at)  /* "LOFI-12 XT 1.5.205": 20 characters at most; out holds 24 */
{
    unsigned n = 0;
    const char *d = files[at].device;
    while (*d) out[n++] = *d++;
    out[n++] = ' ';
    version_text(out + n, files[at].version);
}

static int ends_bin(const char *name)
{
    unsigned n = 0;
    while (name[n]) n++;
    return n > 4 && name[n - 4] == '.' && (name[n - 3] | 0x20) == 'b' && (name[n - 2] | 0x20) == 'i' &&
           (name[n - 1] | 0x20) == 'n';
}

static void path_of(char *out, const char *name)   /* "/STOCK/<name>" */
{
    copy(out, 8, STOCK_DIR "/");
    copy(out + 7, STOCK_NAME, name);
}

/* What a file's header says: a cmtd container (its size at +4, the family word at +16: SmplTrek 5, Lofi-12 XT 12,
 * CyDrums 8; descriptors of 24 bytes from +24, kind 3 the SYSTEM part with its offset at +16 and size at +20), and
 * the version in its SYSTEM part's header. */
static void file_kind(int at)
{
    static FIL f;
    u8 head[24 + 24 * 8], m[28];
    char path[8 + STOCK_NAME];
    UINT got;
    u32 i, n, off = 0, size = 0;
    files[at].kind = FILE_UNKNOWN;
    files[at].device = 0;
    files[at].known = -1;
    for (i = 0; i < 3; i++) files[at].version[i] = 0;
    path_of(path, files[at].name);
    if (f_open(&f, path, FA_READ) != FR_OK) return;
    if (f_read(&f, head, sizeof head, &got) == FR_OK && got >= 48 && head[0] == 'c' && head[1] == 'm' &&
        head[2] == 't' && head[3] == 'd' && le32(head + 4) == f_size(&f) && family_name(le32(head + 16))) {
        for (i = 0, n = le32(head + 20); i < n && 24 + 24 * (i + 1) <= got; i++)
            if (le32(head + 24 + 24 * i) == 3) { off = le32(head + 24 + 24 * i + 16); size = le32(head + 24 + 24 * i + 20); }
        if (off && size && off < f_size(&f) && size <= f_size(&f) - off && f_lseek(&f, off) == FR_OK &&
            f_read(&f, m, sizeof m, &got) == FR_OK && got == sizeof m && m[0] == 'm' && m[1] == 'm' && m[2] == 't' &&
            m[3] == 'd') {
            for (i = 0; i < 3; i++) files[at].version[i] = le32(m + 16 + 4 * i);
            files[at].system_at = off;
            files[at].system_size = size;
            files[at].known = known_version(files[at].version);
            files[at].device = files[at].known >= 0 ? known[files[at].known].name : family_name(le32(head + 16));
            files[at].kind = files[at].known >= 0 && size <= STOCK_MAX ? FILE_OK : FILE_OTHER_VERSION;
        }
    }
    f_close(&f);
}

/* The chosen file's SYSTEM part into STOCK_BUFFER: FR_OK, or FatFs's error. */
static FRESULT read_system(int at)
{
    static FIL f;
    char path[8 + STOCK_NAME];
    u32 done = 0;
    FRESULT r;
    path_of(path, files[at].name);
    if ((r = f_open(&f, path, FA_READ)) != FR_OK) return r;
    r = f_lseek(&f, files[at].system_at);
    while (r == FR_OK && done < files[at].system_size) {
        UINT got;
        u32 want = files[at].system_size - done;
        if (want > 65536u) want = 65536u;
        r = f_read(&f, (u8 *)STOCK_BUFFER + done, want, &got);
        if (r == FR_OK && got < want) r = FR_INT_ERR;   /* shorter than its header said */
        done += got;
        watchdog_feed_card();
    }
    f_close(&f);
    return r;
}

static int name_before(const char *a, const char *b)
{
    while (*a && (*a | 0x20) == (*b | 0x20)) { a++; b++; }
    return (*a | 0x20) < (*b | 0x20);
}

static void list_files(void)
{
    DIR dir;
    FILINFO info;
    int i;
    file_count = cursor = 0;
    if (!files_mounted() || f_opendir(&dir, STOCK_DIR) != FR_OK) return;
    while (file_count < STOCK_FILES && f_readdir(&dir, &info) == FR_OK && info.fname[0]) {
        unsigned n = 0;
        if ((info.fattrib & AM_DIR) || info.fname[0] == '.' || !ends_bin(info.fname)) continue;
        while (info.fname[n]) n++;
        if (n >= STOCK_NAME) continue;
        for (i = file_count; i > 0 && name_before(info.fname, files[i - 1].name); i--) files[i] = files[i - 1];
        copy(files[i].name, STOCK_NAME, info.fname);
        file_count++;
        watchdog_feed_card();
    }
    f_closedir(&dir);
    for (i = 0; i < file_count; i++) {       /* "STOCK: LOFI-12 XT 1.5.205", " NO" after a version not known, a */
        char line[40] = "STOCK: ";            /* name and " ?" for a file that isn't one */
        file_kind(i);
        if (files[i].kind == FILE_UNKNOWN) { copy(line + 7, 29, files[i].name); copy(line + 7 + strlen7(line + 7), 3, " ?"); }
        else {
            firmware_text(line + 7, i);
            if (files[i].kind == FILE_OTHER_VERSION) copy(line + 7 + strlen7(line + 7), 4, " NO");
        }
        log_line(line);
    }
}

static void problem(const char *what, int help)
{
    page_problem = what;
    page_help = help;
    page = PROBLEM;
    log_line(what);
}

void stock_open(void)
{
    if (app_current) apps_unload();           /* stop() and its files first, as for a switch */
    page = LISTING;
    page_drawn = 0;
}

/* Main loop, while the page is open: the folder, or the chosen file, is read once the page has said so on screen. */
void stock_service(void)
{
    FRESULT r;
    char line[32] = "STOCK ";
    if (!page_drawn) return;
    if (page == LISTING) {
        list_files();
        if (!files_mounted()) problem("NO CARD", 0);
        else if (!file_count) problem("NO FILES IN /STOCK", HELP_COPY);
        else page = LIST;
        return;
    }
    if (page != LOADING) return;
    system_block = 0;
    firmware_text(line + 6, cursor);
    log_line(line);
    if ((r = read_system(cursor)) != FR_OK) { problem(files_mounted() ? "CARD ERROR" : "NO CARD", 0); return; }
    page_problem = stock_check((const u8 *)STOCK_BUFFER, files[cursor].system_size, files[cursor].known);
    if (page_problem) { problem(page_problem, HELP_COPY); return; }
    if (!boot_known()) { problem("BOOTLOADER UNKNOWN", HELP_BOOTLOADER); return; }
    page = READY;
    log_line("STOCK READY");
}

int stock_event(const enaga_event_t *e)       /* 1: the page closed */
{
    if (e->type == ENAGA_EVENT_ENCODER && e->id == 4 && page == LIST) {
        cursor += e->value;
        if (cursor < 0) cursor = 0;
        if (cursor >= file_count) cursor = file_count - 1;
        return 0;
    }
    if (e->type != ENAGA_EVENT_KEY || !e->value) return 0;
    if (page == LIST) {
        if (e->id == ENAGA_KEY_UP && cursor > 0) cursor--;
        else if (e->id == ENAGA_KEY_DOWN && cursor < file_count - 1) cursor++;
        else if (e->id == ENAGA_KEY_OK && files[cursor].kind == FILE_OK) { page = LOADING; page_drawn = 0; }
        else if (e->id == ENAGA_KEY_CLR) { page = CLOSED; return 1; }
        return 0;
    }
    if (e->id != ENAGA_KEY_CLR && e->id != ENAGA_KEY_OK) return 0;
    if ((page == READY || page == PROBLEM) && file_count) { page = LIST; return 0; }   /* back to the list */
    if (page == LOADING || page == LISTING) return 0;
    page = CLOSED;
    return 1;
}

int stock_ready(void) { return page == READY; }

void stock_close(void) { page = CLOSED; }

#define LIST_TOP  14
#define LIST_LINE 11
#define LIST_ROWS 8

void stock_draw(void)
{
    char line[32];
    int i, top;
    /* a file of another version is listed dim, with NO after it; one that isn't a SmplTrek file, by its name */
    gfx_clear(0);
    ui_title("STOCK FIRMWARE");
    page_drawn = 1;
    if (page == LISTING) { gfx_text(0, LIST_TOP, "READING /STOCK", 12); return; }
    if (page == LOADING) { gfx_text(0, LIST_TOP, "READING THE FILE", 12); return; }
    if (page == LIST) {
        top = cursor >= LIST_ROWS ? cursor - LIST_ROWS + 1 : 0;
        for (i = top; i < file_count && i < top + LIST_ROWS; i++) {
            int y = LIST_TOP + (i - top) * LIST_LINE, ok = files[i].kind == FILE_OK;
            if (i == cursor) ui_cursor_bar(y - 2, LIST_LINE - 1);
            if (files[i].kind == FILE_UNKNOWN) copy(line, 22, files[i].name);
            else firmware_text(line, i);
            gfx_text(0, y, line, ok ? (i == cursor ? 15 : 12) : 6);
            if (files[i].kind == FILE_OTHER_VERSION) gfx_text(116, y, "NO", 6);
        }
        ui_hint(files[cursor].kind == FILE_OK ? "OK: CHOOSE  CLR: BACK" : "CLR: BACK", 0);
        return;
    }
    if (page == READY) {
        firmware_text(line, cursor);
        gfx_text(0, 14, line, 15);
        gfx_text(0, 30, "HOLD POWER UNTIL ITS", 12);
        gfx_text(0, 39, "SCREEN APPEARS.", 12);
        gfx_text(0, 57, "TO COME BACK, HOLD", 8);
        gfx_text(0, 66, "POWER TO SWITCH IT", 8);
        gfx_text(0, 75, "OFF AND KEEP HOLDING", 8);
        gfx_text(0, 84, "UNTIL THE LOGO.", 8);
        ui_hint("CLR: BACK", 0);
        return;
    }
    gfx_text(0, 14, page_problem ? page_problem : "", 15);
    if (page_help == HELP_BOOTLOADER) {
        gfx_text(0, 30, "THIS UNIT'S BOOT", 12);
        gfx_text(0, 39, "VERSION ISN'T", 12);
        gfx_text(0, 48, "SUPPORTED YET.", 12);
    } else if (page_help == HELP_COPY) {
        gfx_text(0, 30, "COPY SONICWARE'S", 12);
        gfx_text(0, 39, "UPDATE FILES (.BIN)", 12);
        gfx_text(0, 48, "INTO /STOCK ON THE", 12);
        gfx_text(0, 57, "CARD.", 12);
    }
    ui_hint("CLR: BACK", 0);
}

/* return_target: run from STUB after the PRU's release. The cache as at a power-on (TI SPRUFK5A: L1D and L2 written
 * back and invalidated, L2 all RAM, L1P and L1D all cache, MAR 128 and 192-199 not cacheable), the bootloader copied
 * back from STASH, the exception combiner as at reset, the bootloader's memory its AIS stream doesn't load zeroed
 * (zero is what its power-on assumes; the emulator), then its entry. Position-independent: only absolute addresses
 * and branches within itself. stock_jump: interrupts off, then the entry in A4. */
extern char return_target[], return_end[];
extern void stock_jump(u32 entry) __attribute__((noreturn));
__asm__(
"    .macro GLOBAL_OP address\n"
"    mvkl .S2 \\address, b4\n"
"    mvkh .S2 \\address, b4\n"
"    mvk .S2 1, b0\n"
"    stw .D2T2 b0, *b4\n"
"1:  ldw .D2T2 *b4, b0\n"
"    nop 4\n"
"  [b0] b .S2 1b\n"
"    nop 5\n"
"    .endm\n"
"    .macro ZERO from, to\n"
"    mvkl .S2 \\from, b4\n"
"    mvkh .S2 \\from, b4\n"
"    mvkl .S2 \\to, b5\n"
"    mvkh .S2 \\to, b5\n"
"    mvk .S2 0, b0\n"
"1:  stw .D2T2 b0, *b4++\n"
"    cmpltu .L2 b4, b5, b1\n"
"  [b1] b .S2 1b\n"
"    nop 5\n"
"    .endm\n"
"    .section .text.return_target,\"ax\"\n"
"    .p2align 5\n"
"    .global return_target\n"
"    .global return_end\n"
"return_target:\n"
"    GLOBAL_OP 0x01845044\n"
"    GLOBAL_OP 0x01845004\n"
"    mvkl .S2 0x01840000, b4\n"
"    mvkh .S2 0x01840000, b4\n"
"    ldw .D2T2 *b4, b0\n"
"    nop 4\n"
"    clr .S2 b0, 0, 2, b0\n"
"    stw .D2T2 b0, *b4\n"
"    ldw .D2T2 *b4, b0\n"
"    nop 4\n"
"    mvk .S2 7, b0\n"
"    stw .D2T2 b0, *+b4[8]\n"
"    ldw .D2T2 *+b4[8], b1\n"
"    nop 4\n"
"    stw .D2T2 b0, *+b4[16]\n"
"    ldw .D2T2 *+b4[16], b1\n"
"    nop 4\n"
"    mvk .S2 0, b0\n"
"    mvkl .S2 0x01848200, b4\n"
"    mvkh .S2 0x01848200, b4\n"
"    stw .D2T2 b0, *b4\n"
"    mvkl .S2 0x01848300, b4\n"
"    mvkh .S2 0x01848300, b4\n"
"    stw .D2T2 b0, *b4\n"
"    stw .D2T2 b0, *+b4[1]\n"
"    stw .D2T2 b0, *+b4[2]\n"
"    stw .D2T2 b0, *+b4[3]\n"
"    stw .D2T2 b0, *+b4[4]\n"
"    stw .D2T2 b0, *+b4[5]\n"
"    stw .D2T2 b0, *+b4[6]\n"
"    stw .D2T2 b0, *+b4[7]\n"
"    ldw .D2T2 *+b4[7], b1\n"
"    nop 4\n"
"    mvkl .S2 0xC3001000, b4\n"            /* STASH */
"    mvkh .S2 0xC3001000, b4\n"
"    mvkl .S2 0xC303B438, b5\n"            /* STASH + the loaded sections' size */
"    mvkh .S2 0xC303B438, b5\n"
"    mvkl .S2 0xC7074628, b6\n"            /* BOOT_LOADED */
"    mvkh .S2 0xC7074628, b6\n"
"1:  ldw .D2T2 *b4++, b0\n"
"    nop 4\n"
"    stw .D2T2 b0, *b6++\n"
"    cmpltu .L2 b4, b5, b1\n"
"  [b1] b .S2 1b\n"
"    nop 5\n"
"    mvkl .S2 0x018000C0, b4\n"            /* EXPMASK0-3 all masked, EVTCLR0-3 all, INTXCLR */
"    mvkh .S2 0x018000C0, b4\n"
"    mvk .S2 -1, b0\n"
"    stw .D2T2 b0, *b4\n"
"    stw .D2T2 b0, *+b4[1]\n"
"    stw .D2T2 b0, *+b4[2]\n"
"    stw .D2T2 b0, *+b4[3]\n"
"    mvkl .S2 0x01800040, b4\n"
"    mvkh .S2 0x01800040, b4\n"
"    stw .D2T2 b0, *b4\n"
"    stw .D2T2 b0, *+b4[1]\n"
"    stw .D2T2 b0, *+b4[2]\n"
"    stw .D2T2 b0, *+b4[3]\n"
"    mvkl .S2 0x01800184, b4\n"
"    mvkh .S2 0x01800184, b4\n"
"    mvk .S2 1, b0\n"
"    stw .D2T2 b0, *b4\n"
"    ldw .D2T2 *b4, b1\n"
"    nop 4\n"
"    ZERO 0xC7000000, 0xC7074628\n"
"    ZERO 0xC70A90D4, 0xC70A90D8\n"
"    ZERO 0xC70A90E4, 0xC70A90E8\n"
"    ZERO 0xC70A90F4, 0xC70A90F8\n"
"    ZERO 0xC70A9104, 0xC70A9108\n"
"    ZERO 0xC70A9E34, 0xC70AD400\n"
"    ZERO 0xC70AD600, 0xC70AD9F0\n"
"    mvkl .S2 0xC70A1160, b0\n"            /* BOOT_ENTRY */
"    mvkh .S2 0xC70A1160, b0\n"
"    b .S2 b0\n"
"    nop 5\n"
"return_end:\n"
"    .text\n"
"    .global stock_jump\n"
"stock_jump:\n"
"    mvc .S2 csr, b0\n"
"    clr .S2 b0, 0, 0, b0\n"
"    mvc .S2 b0, csr\n"
"    mvk .S2 0, b0\n"
"    mvc .S2 b0, ier\n"
"    mvkl .S2 0xFFF0, b0\n"
"    mvkh .S2 0xFFF0, b0\n"
"    mvc .S2 b0, icr\n"
"    mv .L2X a4, b0\n"
"    b .S2 b0\n"
"    nop 5\n"
);

/* A script in RAM the PRU reads, op by op: type (the op, and an argument in bits 31-8), address, value. */
static u32 script_at, script_ops;
static void op(u32 type, u32 address, u32 value, u32 arg)
{
    u32 at = script_at + 12 * script_ops++;
    REG32(at) = type | arg << 8;
    REG32(at + 4) = address;
    REG32(at + 8) = value;
}
static u32 next_op(void) { return script_at + 12 * script_ops; }

/* PRU0's script for the way back, and PRU1's keeper, both into place; PRU1 left stopped (PRU0 starts it). The
 * values are Enaga's as it hands over, as in STEP 15 (its emulator runs and unit session 16's STEP 14). */
static void load_pru(void)
{
    u32 i, watch;
    const u32 mdctl15 = REG32(PSC0 + PSC_MDCTL + 4 * PSC0_DSP);
    const u32 hold = REG32(GPIO_OUT45) & POWER_BITS;
    REG32(PRU0_CONTROL) = 0;
    REG32(PRU1_CONTROL) = 0;
    for (i = 0; i < sizeof pru_script_code / 4; i++) {
        REG32(PRU0_IRAM + 4 * i) = pru_script_code[i];
        REG32(PRU1_IRAM + 4 * i) = pru_script_code[i];
    }
    for (i = 0; i < 0x200; i += 4) { REG32(PRU0_DRAM + i) = 0; REG32(PRU1_DRAM + i) = 0; }

    script_at = PRU1_DRAM + 0x20;             /* the keeper, from PRU1's own data RAM (its address 0x20) */
    script_ops = 0;
    op(WRITE, GPIO_SET45, hold, 0);
    op(DELAY, 0, 10u * PRU_US, 0);
    op(JUMP, 0, 0x20, 0);
    REG32(PRU1_DRAM + PRU_D_SCRIPT) = 0x20;

    script_at = SCRIPT_RAM;
    script_ops = 0;
    op(DELAY, 0, 3000000u * PRU_US, 0);       /* stock's start-up drops the hold for its first 0.5 s */
    watch = next_op();                        /* until stock lets go of the hold: every 10 us, so the GPIO */
    op(SKIPZERO, GPIO_OUT45, POWER_HOLD, 24); /* module isn't read without a break */
    op(DELAY, 0, 10u * PRU_US, 0);
    op(JUMP, 0, watch, 0);
    op(SKIPZERO, GPIO_IN23, POWER_KEY, 12);   /* POWER not held (stock's auto power-off): let it go off */
    op(END, 0, 0, 0);
    op(WRITE, GPIO_SET45, hold, 0);           /* the power held again, and the keeper on */
    op(WRITE, PRU1_CONTROL_LOCAL, 3, 0);
    op(WRITE, PSC0 + PSC_MDCTL + 4 * PSC0_DSP, mdctl15 & ~0x100u, 0);   /* LRST low: the DSP held */
    op(DELAY, 0, 100u * PRU_US, 0);
    if (module_on(PSC1, PSC1_USB0)) {         /* the computer sees the unit leave; Enaga connects again */
        op(WRITE, USB0_CTRLR, 1, 0);
        op(DELAY, 0, 1000u * PRU_US, 0);
    }
    if (module_on(PSC1, PSC1_MCASP0)) op(WRITE, MCASP0_GBLCTL, 0, 0);   /* no DMA event after ECR below */
    if (module_on(PSC0, PSC0_EDMA_CC)) {      /* no new DMA events, none pending, no interrupts */
        op(WRITE, EDMA_CC0 + 0x1028, ~0u, 0); /* EECR */
        op(WRITE, EDMA_CC0 + 0x1058, ~0u, 0); /* IECR */
        op(WRITE, EDMA_CC0 + 0x1008, ~0u, 0); /* ECR */
        op(WRITE, EDMA_CC0 + 0x1040, ~0u, 0); /* SECR */
        op(WRITE, EDMA_CC0 + 0x1070, ~0u, 0); /* ICR */
        op(DELAY, 0, 1000u * PRU_US, 0);      /* transfers in flight finish */
    }
    op(WRITE, I2C0 + 0x04, 0, 0);             /* I2C0 as at reset: interrupts off, held in reset */
    op(WRITE, I2C0 + 0x24, 0, 0);
    op(WRITE, KICK0R, KICK0, 0);
    op(WRITE, KICK1R, KICK1, 0);
    op(WRITE, PINMUX8, REG32(PINMUX8) & ~PINMUX8_POWER, 0);   /* the bootloader's power-on path, as for stock */
    op(WRITE, HOST1CFG, STUB, 0);
    op(DELAY, 0, 100u * PRU_US, 0);
    op(WRITE, PSC0 + PSC_MDCTL + 4 * PSC0_DSP, mdctl15 | 0x100u, 0);    /* and let go, at the stub */
    op(DELAY, 0, 20000000u * PRU_US, 0);      /* Enaga stops the keeper as it starts; if it never does, this */
    op(WRITE, PRU1_CONTROL_LOCAL, 0, 0);      /* lets the unit switch off */
    op(END, 0, 0, 0);
    REG32(PRU0_DRAM + PRU_D_SCRIPT) = SCRIPT_RAM;
    REG32(PRU0_DRAM + PRU_D_MARK) = STOCK_MARK;
}

/* POWER pressed on the ready page. Never returns. */
void stock_start(void)
{
    static const u32 edma[5] = { 0x1028u, 0x1058u, 0x1008u, 0x1040u, 0x1070u };   /* EECR IECR ECR SECR ICR */
    static const u32 intmux[3] = { 0x07060504u, 0x0B0A0908u, 0x0F0E0D0Cu };
    static const u32 cache_ops[3] = { 0x01845044u, 0x01845004u, 0x01845028u };    /* L1D, L2 wb-inv; L1P inv */
    const u8 *m = system_block;
    volatile u32 *to32;
    u32 i, p, n;
    log_line("TO STOCK FIRMWARE");
    if (!module_on(PSC0, PSC0_PRU)) psc_enable(PSC0, PSC0_PRU);
    backstop_stop();
    irq_global_disable();
    REG32(TIMER2 + 0x20) = 0;                 /* the backstop's timer stopped, its exception masked, every */
    REG32(TIMER2 + 0x24) = 0;                 /* event flag clear */
    for (i = 0; i < 4; i++) { REG32(0x018000C0u + 4 * i) = ~0u; REG32(0x01800040u + 4 * i) = ~0u; }
    profile_stop();                           /* TIMER64P3, the PC sampler (profile.c) */
    REG32(PDCCMD) = 0x0000FFFFu;              /* IDLE as at reset, not powering the megamodule down (timer.c) */
    if (!module_on(PSC0, PSC0_SPI0)) module_set(PSC0, PSC0_SPI0, 3);   /* the flash, which Enaga switched off and
                                                 stock saves its settings to, on as the bootloader leaves it.
                                                 UART1's EDMA event goes off with the others below (EECR) */
    load_pru();
    REG32(MCASP0_GBLCTL) = 0;
    if (module_on(PSC1, PSC1_USB0)) {         /* USB0: the computer sees the unit leave, then the module through */
        u32 sink = 0;                         /* reset, as at power-on */
        REG32(USB0_CTRLR) = 1;
        for (i = 0; i < 20000; i++) sink += REG32(PSC1 + PSC_PTSTAT);   /* about 1 ms */
        (void)sink;
        module_set(PSC1, PSC1_USB0, 0);
        module_set(PSC1, PSC1_USB0, 3);
    }
    REG32(I2C0 + 0x24) = 0;                   /* I2C0 held in reset, its interrupts off */
    REG32(I2C0 + 0x04) = 0;
    REG32(KICK0R) = KICK0;
    REG32(KICK1R) = KICK1;
    REG32(SYSCFG0 + 0x120) &= 0xF0000000u;    /* PINMUX0, 2: McASP0's pins, 4: I2C0's, as at power-on (Hako) */
    REG32(SYSCFG0 + 0x128) &= 0x00FFFFFFu;
    REG32(SYSCFG0 + 0x130) &= ~0xFF00u;
    REG32(PINMUX8) &= ~PINMUX8_POWER;
    REG32(GPIO_OUT89) &= ~(1u << 15);         /* GP8[15], the codec's reset: an input */
    REG32(GPIO_DIR89) |= 1u << 15;
    if (module_on(PSC0, PSC0_EDMA_CC))
        for (i = 0; i < 5; i++) REG32(EDMA_CC0 + edma[i]) = ~0u;
    if (module_on(PSC1, PSC1_MCASP0)) module_set(PSC1, PSC1_MCASP0, 0);   /* McASP0 off, as at power-on */
    for (i = 0; i < 3; i++) REG32(INTMUX1 + 4 * i) = intmux[i];
    for (i = 0; i < sizeof boot_copy / 4; i++) ((volatile u32 *)STASH)[i] = boot_copy[i];
    to32 = (volatile u32 *)STUB;
    for (p = (u32)return_target; p < (u32)return_end; p += 4) *to32++ = *(const u32 *)p;
    for (i = 0, p = 36, n = le32(m + 32); i < n; i++) {   /* stock's sections into place */
        volatile u8 *to = (volatile u8 *)le32(m + p + 4);
        u32 len = le32(m + p + 8), k;
        for (k = 0; k < len; k++) to[k] = m[p + 12 + k];
        p += 12 + len;
    }
    for (i = 0; i < 3; i++) {                 /* L1D and L2 written back and invalidated, L1P invalidated */
        REG32(cache_ops[i]) = 1;
        while (REG32(cache_ops[i]) & 1) {}
    }
    /* The caches as the bootloader left them at Enaga's start (start.s keeps them: L2 all RAM, L1D half RAM,
     * MAR 128, 192-195 and 199 cacheable), not Enaga's all-cache set-up. Stock's start-up copies data into L1D
     * RAM at 0x11F00000 before it sets its own sizes: with L1D all cache, that store lands in the cache's own
     * storage, and Lofi-12 XT 1.5.205's start-up then read a handler address of 0 (unit session 17; found by the
     * emulator agent). L2 is clean (above) before it becomes RAM; an L1D or L1P size change writes back and
     * invalidates that cache itself. Nothing after this is called: stock_start never returns. */
    REG32(L2CFG) = (REG32(L2CFG) & ~7u) | (cache_at_entry[0] & 7u);
    (void)REG32(L2CFG);
    REG32(L1PCFG) = cache_at_entry[1] & 7u;
    (void)REG32(L1PCFG);
    REG32(L1DCFG) = cache_at_entry[2] & 7u;
    (void)REG32(L1DCFG);
    for (i = 0; i < 8; i++) REG32(MAR(192 + i)) = cache_at_entry[3 + i] & 1u;
    REG32(MAR(128)) = cache_at_entry[11] & 1u;
    REG32(PRU0_CONTROL + 0xC) = 0;            /* PRU0 on its way: the 3 s start now */
    REG32(PRU0_CONTROL) = 0xB;
    stock_jump(le32(m + 28));
}
