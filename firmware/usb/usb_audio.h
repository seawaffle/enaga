/* USB audio (usb_audio.c): endpoint addresses for usb.c's descriptor, and the audio interrupt's side. */
#ifndef USB_AUDIO_H
#define USB_AUDIO_H

#define USB_AUDIO_EP_OUT 0x03                  /* isochronous, adaptive: the computer's audio */
#define USB_AUDIO_EP_IN  0x83                  /* isochronous, asynchronous: the unit's output */

/* The IN endpoint's transmit interrupt (musb_enaga.h takes it from the wrapper before TinyUSB sees it): a FIFO
 * half freed by a packet's leaving, in IN mode 4. */
#define USB_AUDIO_TX_BIT (1u << (USB_AUDIO_EP_IN & 0x0F))
void usb_audio_tx_isr(void);

#endif
