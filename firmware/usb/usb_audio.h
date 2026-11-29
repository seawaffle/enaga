/* USB audio (usb_audio.c): endpoint addresses for usb.c's descriptor, and the audio interrupt's side. */
#ifndef USB_AUDIO_H
#define USB_AUDIO_H

#define USB_AUDIO_EP_OUT 0x03                  /* isochronous, adaptive: the computer's audio */
#define USB_AUDIO_EP_IN  0x83                  /* isochronous, asynchronous: the unit's output, stereo (Main) */
#define USB_AUDIO_EP_ALL 0x84                  /* the same, all 18 channels (Main and Out 1-8), high speed only */

/* The IN endpoints' transmit interrupts (musb_enaga.h takes them from the wrapper before TinyUSB sees them): a FIFO
 * half freed by a packet's leaving. */
#define USB_AUDIO_TX_BITS ((1u << (USB_AUDIO_EP_IN & 0x0F)) | (1u << (USB_AUDIO_EP_ALL & 0x0F)))
void usb_audio_tx_isr(unsigned bits);

#endif
