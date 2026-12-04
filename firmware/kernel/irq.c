#include "kernel.h"

/* C674x interrupt controller (SPRUFE8B chapter 5; C6748 data sheet SPRS590 table 6-13 for event numbers).
 * INTMUX1-3 at INTC + 0x104..0x10C pick the event for CPU interrupts 4-15, one byte each. Two are used: CPU
 * interrupt 4 <- event 4 (T64P0_TINT12, the watchdog tick; the original firmware's clock tick is the same event)
 * and CPU interrupt 8 <- event 8 (EDMA3_0_CC0_INT1, the DSP's shadow region 1, the audio block). Both are also
 * the reset mapping, written explicitly so the kernel does not depend on what the bootloader left. CPU
 * interrupt 6 <- event 46 (UART1_INT, the panel MCU's bytes), CPU interrupt 7 <- event 38 (UART0_INT, MIDI DIN) and
 * CPU interrupt 9 <- event 72 (GPIO_B7INT, SYNC IN), CPU interrupt 10 <- event 19 (USB0_INT) and CPU interrupt 5 <-
 * event 86 (T64P3_TINTALL, the PC sampler, profile.c) are not.
 *
 * Handlers run with interrupts off, except the app's audio callback, during which the watchdog, UART1, UART0,
 * the SYNC IN edge and USB0 may nest (audio.c), so irq_active counts the handlers running. */
#define INTC     0x01800000u
#define INTMUX1  (INTC + 0x104)
#define INTMUX2  (INTC + 0x108)
#define EVTCLR0  (INTC + 0x040)               /* EVTCLR0-3: write 1 to clear an event's flag */
#define EXPMASK0 (INTC + 0x0C0)               /* EXPMASK0-3: 0 routes the event to the CPU's exception input */

volatile int irq_active;
volatile u32 irq_count[16];
static u32 enabled;

void irq_init(void)
{
    REG32(INTMUX1) = (REG32(INTMUX1) & ~0x7F7F7F7Fu) | 4u | 86u << 8 | 46u << 16 | 38u << 24;   /* INTSEL4 = 4, 5 = 86,
                                                                                                  6 = 46, 7 = 38 */
    REG32(INTMUX2) = (REG32(INTMUX2) & ~0x7F7F7Fu) | 8u | 72u << 8 | 19u << 16;   /* INTSEL8 = 8, 9 = 72, 10 = 19 */
    irq_set_istp((u32)vectors);
}

void irq_enable(u32 mask)
{
    enabled |= mask;
    irq_enable_mask(mask);
}

void enaga_irq(unsigned number)
{
    irq_active++;
    irq_count[number & 15]++;
    if (number == IRQ_WATCHDOG) watchdog_isr();
    else if (number == IRQ_UART1) uart1_isr();
    else if (number == IRQ_UART0) uart0_isr();
    else if (number == IRQ_GPIO7) clock_gpio_isr();
    else if (number == IRQ_USB0) usb_isr();
    else if (number == IRQ_AUDIO) audio_isr();
    else if (number == IRQ_PROFILE) profile_isr();
    irq_active--;
}

void irq_unwind(void)
{
    irq_global_disable();
    irq_active = 0;
    irq_enable_mask(enabled);                 /* a nested handler masked the others */
    audio_irq_rearm();
}

/* The exception combiner (SPRUFK5, the megamodule's interrupt controller): an event whose EXPMASK bit is clear
 * raises EXCEP while its flag is set, which the CPU takes with TSR.XEN set whatever GIE says (start.s). The
 * backstop (watchdog.c) is the only user: event 25, TIMER64P2. */
void irq_event_clear(u32 event)
{
    REG32(EVTCLR0 + (event / 32u) * 4u) = 1u << (event % 32u);
}

void irq_exception_route(u32 event, int on)
{
    u32 address = EXPMASK0 + (event / 32u) * 4u, bit = 1u << (event % 32u);
    if (on) {
        irq_event_clear(event);               /* a flag left from before would raise it at once */
        REG32(address) &= ~bit;
    } else {
        REG32(address) |= bit;
        irq_event_clear(event);
    }
}
