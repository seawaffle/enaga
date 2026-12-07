/* TinyUSB MUSB port for the TI C6748's USB0 (included by dcd_musb.c for TUP_USBIP_MUSB_ENAGA).
 *
 * USB0 is a Mentor MUSB core at 0x01E00400 behind TI's wrapper at 0x01E00000, which gathers the core's interrupts:
 * INTMASKEDR (+0x38) holds them, bits 0-4 transmit endpoints 0-4, 8-12 receive endpoints, 16-24 the core's USB
 * interrupts; INTCLRR (+0x28) clears them, INTMSKSETR / INTMSKCLRR (+0x30 / +0x34) mask them, and EOIR (+0x3C) ends
 * the interrupt. That is the mode with CTRLR.UINT = 0 (the reset state), in which the core's own INTRTX / INTRRX /
 * INTRUSB must not be read, since reading clears them (SPRUH79C 33.2.8.13.1, 33.4.9, 33.4.23-33.4.27). The original
 * firmware (StarterWare) and TI's OMAP-L138 driver work this way, and so does this port (musb_dcd_int_status,
 * musb_dcd_int_pending). Enable and disable mask the
 * wrapper's sources: one that arrives meanwhile is held and raises the interrupt when unmasked.
 *
 * PHY and start-up: as the original firmware (smpltrek-re HW-12, docs/04-hardware-access.md "USB device"): CFGCHIP2
 * = 0x0972 (24 MHz reference, PHY clock from AUXCLK, data polarity normal, PHY PLL on, VBUS and session comparators
 * on, no OTG override), PSC1 module 1, CTRLR reset, the PHY's clock-good bit (CFGCHIP2 bit 17), then the masks.
 * Speed: HSENAB in POWER is set by the core's reset; dcd_connect sets or clears it as the USB SPEED setting allows
 * (musb_dcd_high_speed_allowed), and the next bus reset chirps for high speed or not. The event is 19 (USB0_INT), on
 * CPU interrupt 10 (usb.c). */
#ifndef MUSB_ENAGA_H
#define MUSB_ENAGA_H

#include <stdint.h>

#include "usb_c6748.h"
#include "usb_audio.h"

#define MUSB_CFG_SHARED_FIFO       0
#define MUSB_CFG_DYNAMIC_FIFO      1
#define MUSB_CFG_DYNAMIC_FIFO_SIZE 4096
#define MUSB_INTR_EP_TX_RX_SWAP    0
/* No RX / TX_DOUBLE_PACKET_DISABLE registers (0x340 / 0x342) on this core: double buffering is the DPB bit of
 * TXFIFOSZ / RXFIFOSZ alone (SPRUH79C 33.4). */
#define MUSB_CFG_NO_DOUBLE_PACKET_DISABLE 1

/* dcd_remote_wakeup's delay loop uses these Cortex-M names: about 1 ms of NOPs here. */
#define SystemCoreClock 372000000u
#define __NOP() __asm__ __volatile__("nop")

static const uintptr_t MUSB_BASES[] = { ENAGA_USB0 + 0x400 };

int enaga_usb_phy_start(void);                /* usb.c: PSC, CFGCHIP2, reset, PHY clock; 0 or -1 */
uint32_t tsc_read(void);                      /* hal: CPU cycles, 372 a microsecond */

/* Bulk packet timing per endpoint (dcd_musb.c; usb.c reports the drive's): for IN, the time from a packet's load
 * to its TX interrupt, which is the host taking it; for OUT, the time between packets arriving less than 2 ms
 * apart. Microseconds, summed. */
extern volatile uint32_t enaga_musb_in_packets[5], enaga_musb_in_wait_us[5];
extern volatile uint32_t enaga_musb_out_packets[5], enaga_musb_out_gap_us[5];
/* Which side waits (double-buffered bulk): at each TX interrupt that loads a packet, whether the other half still
 * held one (queued: the host is slower) or the FIFO was empty (the host waited for the interrupt); after each OUT
 * packet is read, whether the next was already waiting (backlog: the interrupt was late) or not. */
extern volatile uint32_t enaga_musb_in_empty[5], enaga_musb_in_queued[5], enaga_musb_out_backlog[5], enaga_musb_out_alone[5];
extern int usb_phy_status;                    /* usb.c: 0 once started */
extern int usb_high_speed;                    /* usb.c: the USB SPEED setting allows high speed */

static inline int musb_dcd_high_speed_allowed(uint8_t rhport)
{
    (void)rhport;
    return usb_high_speed;
}

/* Bulk FIFOs hold two packets, except MIDI's (endpoint 1) at high speed: two 512-byte packets each for MIDI and the
 * drive both ways, with EP0, would not leave room for audio in the 4 KiB (docs/design.md "High speed"). The drive's
 * stay double-buffered, as its speed needs. */
static inline int musb_dcd_double_packet(uint8_t rhport, unsigned epnum, unsigned mps)
{
    (void)rhport;
    return !(epnum == 1 && mps > 64);
}

static inline void musb_dcd_phy_init(uint8_t rhport)
{
    (void)rhport;
    if (usb_phy_status != 0) enaga_usb_phy_start();   /* usb_init starts it before dcd_init */
}

/* TinyUSB's critical sections (its event queue, a transfer's set-up) mask the core's interrupt here, in the main
 * loop. An audio interrupt that came in one ran the whole app callback with USB masked at the core, so the audio
 * IN endpoint's packets weren't loaded for most of the callback, however the callback lets USB nest, and the
 * computer put silence in each microframe that brought none (unit sessions 20 to 23: about six gaps a second, of
 * 7 frames at 30 % load, 35 at 70 %, 49 or 56 at 90 %; STATUS USB_AUDIO_IN_SIZES MISSED, one a gap). So each
 * critical section also turns the CPU's interrupts off, for its few microseconds: an audio interrupt then waits for
 * its end instead of landing inside it. Nested disables (an inner one finds the core masked already) keep the
 * outer's GIE; enable restores it, so a disable in a handler (GIE off) leaves GIE off. The core's mask is still
 * set and cleared as before. */
unsigned int irq_global_disable(void);
void irq_global_enable(void);
extern volatile unsigned enaga_musb_masked, enaga_musb_gie;   /* usb.c */

TU_ATTR_ALWAYS_INLINE static inline void musb_dcd_int_enable(uint8_t rhport)
{
    (void)rhport;
    ENAGA_REG(ENAGA_USB0_INTMSKSETR) = ENAGA_USB0_SOURCES;
    if (enaga_musb_masked) {
        enaga_musb_masked = 0;
        if (enaga_musb_gie) irq_global_enable();
    }
}

TU_ATTR_ALWAYS_INLINE static inline void musb_dcd_int_disable(uint8_t rhport)
{
    unsigned gie = irq_global_disable();
    (void)rhport;
    ENAGA_REG(ENAGA_USB0_INTMSKCLRR) = ENAGA_USB0_SOURCES;
    if (!enaga_musb_masked) {
        enaga_musb_masked = 1;
        enaga_musb_gie = gie;
    }
}

TU_ATTR_ALWAYS_INLINE static inline unsigned musb_dcd_get_int_enable(uint8_t rhport)
{
    (void)rhport;
    return (ENAGA_REG(ENAGA_USB0_INTMSKR) & ENAGA_USB0_SOURCES) != 0;
}

TU_ATTR_ALWAYS_INLINE static inline void musb_dcd_int_clear(uint8_t rhport)
{
    (void)rhport;
    ENAGA_REG(ENAGA_USB0_INTCLRR) = ENAGA_USB0_SOURCES;
}

static inline void musb_dcd_int_handler_enter(uint8_t rhport)
{
    (void)rhport;
}

extern uint32_t enaga_musb_entered;           /* dcd_musb.c: the handler's start, for musb_dcd_int_pending */
#define ENAGA_MUSB_RECHECK_US 40u

/* The status the core's INTRUSB / INTRTX / INTRRX would give, from the wrapper; cleared there as it is read. */

#define musb_dcd_int_status musb_dcd_int_status
static inline void musb_dcd_int_status(uint8_t rhport, uint_fast8_t *usb, uint_fast8_t *tx, uint_fast8_t *rx)
{
    uint32_t status = ENAGA_REG(ENAGA_USB0_INTMASKEDR);
    (void)rhport;
    enaga_musb_entered = tsc_read();
    ENAGA_REG(ENAGA_USB0_INTCLRR) = status;
    if (status & USB_AUDIO_TX_BITS) usb_audio_tx_isr(status & USB_AUDIO_TX_BITS);   /* audio's, not TinyUSB's */
    *tx = (uint_fast8_t)(status & 0x1Fu & ~USB_AUDIO_TX_BITS);
    *rx = (uint_fast8_t)((status >> 8) & 0x1Eu);
    *usb = (uint_fast8_t)((status >> 16) & 0xFFu);
}

/* The handler's re-check for packets that arrived while it worked (double buffering, a SETUP during bulk): the
 * transmit (is_rx 0) or receive endpoint bits pending in the wrapper, cleared there. In this mode the core's own
 * INTRTX / INTRRX must not be read, since a read clears them (SPRUH79C 33.4.23-33.4.27).
 * Only for ENAGA_MUSB_RECHECK_US from the handler's start: at high speed the host refills a freed FIFO half before
 * the CPU has read the other (512 bytes), so the loop ran a whole 8 KiB drive transfer, 330-350 us in one interrupt
 * on the unit (2026-11-27), past two microframes' SOFs, which USB audio moves its packets on. After that the bits
 * stay pending in the wrapper and interrupt again at once (the end of interrupt), where SOF goes first. */
static inline uint_fast8_t musb_dcd_int_pending(uint8_t rhport, int is_rx)
{
    uint32_t bits;
    (void)rhport;
    if (tsc_read() - enaga_musb_entered > ENAGA_MUSB_RECHECK_US * 372u) return 0;
    bits = ENAGA_REG(ENAGA_USB0_INTMASKEDR) & (is_rx ? 0x1E00u : 0x1Fu);
    ENAGA_REG(ENAGA_USB0_INTCLRR) = bits;
    if (bits & USB_AUDIO_TX_BITS && !is_rx) { usb_audio_tx_isr(bits & USB_AUDIO_TX_BITS); bits &= ~USB_AUDIO_TX_BITS; }
    return (uint_fast8_t)(is_rx ? bits >> 8 : bits);
}

#endif
