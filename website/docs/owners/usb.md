---
slug: /owners/usb
sidebar_position: 5
title: 'USB: drive, audio and MIDI'
---

<!-- SPDX-License-Identifier: MIT -->

With Enaga, the unit on a computer's USB port is a MIDI device and an audio interface at once, with no drivers to
install, and its card can open as a drive.

## USB DRIVE

**USB DRIVE** in the menu puts the SD card on the computer as a drive, to copy apps, samples and recordings. The
app that was running stops first.

The page shows what the computer is doing. To finish, eject the drive on the computer; the page closes by itself
and the menu comes back, listing any apps you copied. Pulling the cable after the computer had the drive ends it
too. <kbd>OK</kbd> also ends it, once the computer has stopped writing; ejecting first is the safe way, because a
computer can hold writes back for a while.

On a USB port that runs at high speed, copying goes at about 3 MB/s to the card and 7 MB/s from it. Ports differ:
on a desktop, a rear port is often much faster than a front one.

## Audio

The unit is a USB audio interface, 48 kHz and 16-bit:

- **To the computer:** **Main**, the stereo mix, which any program can record. With USB SPEED at HIGH (the
  default) there is also **Multitrack**, 18 channels: Main and eight more stereo outputs that an app can fill,
  for programs that open a device with many inputs. Windows lists them as "Line" and "Digital Audio Interface".
- **From the computer:** stereo, which an app can take as its input, as it would a microphone or line in.

Set **USB SPEED** to FULL in the settings for a computer that can't use the high-speed audio (Windows before
Windows 10 version 1703): you then get stereo each way.

## MIDI

The unit is a class-compliant USB MIDI device, beside its DIN MIDI jacks. The **MIDI IN** and **MIDI OUT** settings
choose which of the two apps use, and **MIDI THRU** copies what comes in to the output. A second USB MIDI port is
Enaga's debug port, which this site's [Connect](pathname:///enaga/connect/) and
[Apps](pathname:///enaga/apps/) pages use; music programs can leave it alone.
