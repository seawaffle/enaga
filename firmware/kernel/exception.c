#include "kernel.h"

/* CPU exceptions. start.s nmi_entry records the state and calls enaga_exception on its own stack.
 *
 * An exception is the app's fault when its PC is inside the app window, or when it happened while Enaga was
 * running for the app (app_context): in the app's start-up or stop, in a call to the app from the main loop
 * (app_calling), or in its audio callback with no other interrupt nested over it. That covers a host function
 * failing on what the app gave it (a file callback that is a bad pointer) and a jump to nowhere from the app's
 * own code. The app is dropped exactly as when it calls fatal() (from either context), the reason and the
 * faulting PC are kept for Enaga's status page, and the kernel loop continues on a fresh stack. Anything else
 * is a kernel crash: audio is silenced and muted, the crash screen shows what happened, and the unit waits for
 * the power key. Internal, software and external exceptions are enabled (TSR.GEE, XEN); the only external one is
 * the watchdog's backstop (watchdog.c, backstop_tripped below). A bad data pointer does not
 * trap on this chip (a read returns garbage). Enaga state a host function was changing when it failed is left
 * as it was; the drop resets the file service (files_reset_pending) and the interrupt state (irq_unwind). */

/* EFR's flags: SXF bit 0 (SWE), IXF bit 1 (internal, with IERR), EXF bit 30 (EXCEP, external), NXF bit 31 (NMI). EXF
 * is bit 30 on the chip (unit session 7, 2026-12-01: STEP 11 was dropped as a CPU EXCEPTION while this read bit 1;
 * the Linux kernel's arch/c6x/include/asm/traps.h agrees). */
#define EFR_EXF (1u << 30)                    /* an external exception: the backstop's timer (watchdog.c) */

u32 exception_record[6];
u64 exception_stack[1024];                    /* 8 KiB; start.s starts SP at its last 8-byte slot */
u32 crash_pc, crash_efr, crash_ierr;
int kernel_crashed;

static char *hex8(char *out, u32 v)
{
    int i;
    for (i = 7; i >= 0; i--) *out++ = "0123456789ABCDEF"[(v >> (4 * i)) & 15];
    return out;
}

static void line(int y, const char *label, u32 value, u8 grey)
{
    char text[24], *p = text;
    while (*label) *p++ = *label++;
    p = hex8(p, value);
    *p = 0;
    gfx_text(0, y, text, grey);
}

void kernel_crash(const char *reason)
{
    u32 down_since = 0;
    int down = 0;
    irq_global_disable();
    backstop_stop();                          /* waiting here with interrupts off is meant */
    kernel_crashed = 1;
    audio_silence_now();
    codec_mute();
    oled_dma_finish();
    log_line("KERNEL CRASH");
    log_line(reason);
    gfx_clear(0);
    gfx_text(0, 0, "ENAGA CRASH", 15);
    gfx_text(0, 12, reason, 15);
    if (watchdog_tripped) {                   /* where the main loop was; see kernel.h */
        line(30, "PC   ", watchdog_irp, 12);
        line(40, "STAGE", kernel_stage, 12);
        line(50, "PASS ", kernel_passes, 12);
        line(60, "IRQ4 ", irq_count[4], 12);
        line(70, "IRQ6 ", irq_count[6], 12);
        line(80, "IRQ8 ", irq_count[8], 12);
        line(90, "BLKS ", audio_blocks, 12);
    } else {
        line(30, "PC   ", exception_record[0], 12);
        line(40, "EFR  ", exception_record[1], 12);
        line(50, "IERR ", exception_record[2], 12);
        line(60, "NTSR ", exception_record[3], 12);
        line(70, "SP   ", exception_record[4], 12);
        line(80, "B3   ", exception_record[5], 12);
    }
    gfx_text(0, 100, "HOLD POWER TO SWITCH", 8);
    gfx_text(0, 109, "OFF", 8);
    gfx_present();
    for (;;) {                                /* the power key, held one second, switches off */
        if (!power_key_down()) { down = 0; continue; }
        if (!down) { down = 1; down_since = tsc_read(); }
        else if (tsc_read() - down_since > 1000 * TICKS_PER_MS) { power_off(); for (;;) ; }
    }
}

static int app_context(void)                  /* was Enaga running for the app when the exception came? */
{
    if (!irq_active) return app_busy || app_calling;
    return irq_active == 1 && audio_in_callback;   /* the audio interrupt, in the callback; a nested handler is Enaga's */
}

/* The backstop's exception (EFR = EXF alone, bit 30): the tick hasn't restarted its timer for its whole period, so
 * interrupts have been off (or one handler has run) that long. An app's hang drops the app as the watchdog does; the interrupt
 * state is put back (irq_unwind: IER, no handler running) and exception_resume turns GIE on again for the kernel loop.
 * The timer runs on (the tick restarts it again from the kernel loop). */
static void backstop_tripped(u32 pc)
{
    int app = ((app_current || app_busy) && pc >= ENAGA_APP_BASE && pc < ENAGA_APP_LIMIT) || app_context();
    irq_event_clear(BACKSTOP_EVENT);          /* or EXCEP is taken again as soon as NMIE is back */
    if (!app) kernel_crash("INTERRUPTS OFF");
    crash_pc = pc;
    crash_efr = exception_record[1];
    crash_ierr = exception_record[2];
    apps_drop("APP HUNG, INTERRUPTS OFF");
    irq_unwind();
    watchdog_feed();                          /* the tick comes back before the kernel loop feeds it */
    exception_resume(kernel_loop, KERNEL_SP);
}

void enaga_exception(void)
{
    u32 pc = exception_record[0];
    if (exception_record[1] == EFR_EXF) backstop_tripped(pc);
    if (((app_current || app_busy) && pc >= ENAGA_APP_BASE && pc < ENAGA_APP_LIMIT) || app_context()) {
        crash_pc = pc;
        crash_efr = exception_record[1];
        crash_ierr = exception_record[2];
        apps_drop("CPU EXCEPTION");
        if (irq_active) irq_unwind();
        exception_resume(kernel_loop, KERNEL_SP);
    }
    kernel_crash(exception_record[1] & 1 ? "SOFTWARE EXCEPTION" : "CPU EXCEPTION");
}
