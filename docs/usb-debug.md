# The USB debug port

A unit running Enaga has a second USB MIDI port, the debug port, for seeing into the unit and driving it from a
computer. With `tools/usb_debug.py` you can:
- follow the log as it happens, including your app's `enaga::log` lines;
- read Enaga's state: the app, crashes, audio load, USB, MIDI and SD counters;
- take screenshots of the unit's display as PNG files;
- press keys, turn knobs and press pads, from the command line or from a Python script.

Together with USB MIDI and USB audio, this means an app can be tried on a real unit by a script: press things, check
the screen and the log, listen to the sound. You don't need to photograph the display, and no one has to sit at the
unit.

The debug port doesn't change anything for apps. It sends nothing until a computer asks. An app's own USB MIDI keeps
working beside it: the debug traffic never holds MIDI up by more than four USB packets (about 0.3 ms).

## Setting up

You need Python 3.9 or newer and python-rtmidi, on Windows, macOS or Linux:

```
pip install python-rtmidi
python3 -B tools/usb_debug.py status
```

Connect the unit by USB first. The tool finds the debug port by asking each Enaga MIDI port in turn, and prints the
one it chose on its first line:

```
usb_debug: ENAGA 1.0.0 10 on MIDIOUT2 (Enaga SmplTrek) 5 / MIDIIN2 (Enaga SmplTrek) 4
```

The port's name differs by system: "Enaga Debug" where the system uses the USB descriptor's names, and
"MIDIIN2 / MIDIOUT2 (Enaga SmplTrek)" on Windows. `python3 -B tools/usb_debug.py ports` lists the MIDI ports, and
`--port NAME` (any part of the name) picks one.

Things to know:
- **One program at a time.** On Windows, only one program can open a MIDI port at once. Close anything that has the
  debug port open before running the tool. A DAW or MIDI monitor on the ordinary "Enaga SmplTrek" port is fine.
- **WSL.** WSL doesn't see the PC's MIDI ports, so run the tool with Windows' own Python.
- **Matching versions.** The tool needs the firmware it came with. If `status` says no Enaga port answered, check
  which Enaga is installed.

## Commands

`enaga unit COMMAND` runs these (`enaga unit log`, `enaga unit screen shot.png`): it is the same as
`python3 -B tools/usb_debug.py COMMAND`, which the examples below use. `enaga send` and `enaga install` build an app
folder first and then send it.

| Command | Does |
|---|---|
| `log` | the log: the last 32 lines at once, then each new line as it is logged, until Ctrl-C. `--out FILE` also writes the lines to FILE |
| `status` | Enaga's state, one `NAME VALUE` line per item (below) |
| `screen shot.png` | the display as a 512 x 512 PNG, enlarged four times |
| `press KEY [KEY ...]` | keys pressed in order, held together, then let go in reverse. `--hold MS` holds them |
| `turn ENCODER DETENTS` | a knob, A-D or VALUE, by detents. Negative values turn it anticlockwise |
| `pad PAD` | pad 0-14 pressed and let go. `--velocity 1-127` (default 100), `--hold MS` |
| `release` | lets go of everything held from the computer |
| `input` | what is held on the unit itself, not from the computer: its keys, its pads, and each knob's count of detents since start-up (protocol 11) |
| `run APP.ENA` | sends an app and starts it from the unit's memory (gone after a switch-off) |
| `install APP.ENA FOLDER [--run]` | sends an app and writes it to `/ENAGA/APPS/FOLDER/APP.ENA` (and starts it) |
| `peek ADDRESS [WORDS]` | words of memory (below) |
| `push LOCAL PATH` | writes a data file to the card under `/ENAGA/DATA/<FOLDER>/` (only there): written as `PATH.NEW` and renamed once whole. The running app stops first |
| `profile --app APP.ELF` | where the CPU spends its time, by function, from samples on the unit (below). `--seconds` (5), `--interval US` (1013), `--elf enaga.elf` for Enaga's own functions |
| `apps` | the apps installed: each folder, which build its package is (the payload's CRC-32) and its name (protocol 9) |
| `drive on`, `drive off` | opens USB DRIVE from wherever the unit is (the running app stops), and ends it once the computer has finished writing |
| `ports` | the MIDI ports the system shows |

Key names are those of `enaga_key` without the prefix: `STEP1`-`STEP16`, `F1`-`F8`, `OK`, `CLR`, `UP`, `DOWN`, `LEFT`,
`RIGHT`, `SELECT_LEFT`, `SELECT_RIGHT`, `OCTAVE_LEFT`, `OCTAVE_RIGHT`, `PUSH_A`-`PUSH_D` and `PUSH_VALUE` (pushing a
knob), plus `POWER`. Numbers work too.

Some examples:

```
python3 -B tools/usb_debug.py log --out session.log        # follow the log, keeping a copy
python3 -B tools/usb_debug.py press F1 POWER               # open the Enaga menu
python3 -B tools/usb_debug.py press DOWN                   # move down a line
python3 -B tools/usb_debug.py screen menu.png              # see where you are
python3 -B tools/usb_debug.py press F4 --hold 1200         # a long press
python3 -B tools/usb_debug.py pad 5 --velocity 30          # a soft hit on pad 5
```

## Logging from your app

`enaga::log(text)` adds a line to Enaga's log. The unit keeps the last 32 lines, which the STATUS page shows, and
`usb_debug.py log` shows them on the computer as they happen, within a few milliseconds. Lines are cut at 39
characters. The log is the simplest way to see what your app is doing: log events, results and errors, and follow
them on the computer.

`log` numbers the lines it receives. If lines were logged faster than the computer read them, it says how many were
lost.

## Input from the computer

Keys, knobs and pads from the computer reach your app exactly as if they were pressed on the unit. Your app needs no
code for it. The same goes for the menu and key combinations: `press F1 POWER` opens the Enaga menu.

How it behaves:
- **Each input waits for the screen.** A command returns once the unit has delivered the input and drawn a new frame
  after it, so a screenshot taken next shows the effect. A press (down and up) takes about 100 ms and a screenshot
  about 50 ms. A whole command line takes about 250 ms, because Python starts and opens the port each time; a script
  doesn't pay that more than once.
- **Pads give press, pressure and release, but no raw readings.** `on_pad_press`, `on_pad_pressure` and
  `on_pad_release` are called. `on_pad`, the raw pressure reading, is not, because those readings come from the pad
  hardware itself.
- **POWER only with F1.** POWER is refused unless F1 is held, because on its own it would switch the unit off. A
  computer can't switch the unit off.
- **A mark on the display.** While the computer holds anything, a small bright square shows at the top right of the
  unit's display. It is not part of your app's frame and doesn't appear in screenshots.
- **The unit's own controls win.** Pressing or turning anything on the unit lets go of everything the computer held.
- **Holds end on their own.** Everything held from the computer is let go after 5 s without any request from it, so a
  script that crashes while holding a key doesn't leave it held. To hold longer, use `Client.wait` (below), which
  keeps the hold going. Unplugging USB lets go too.

## The screen in a browser

The site's [Connect page](https://seawaffle.github.io/enaga/connect/) shows the unit's display live on a drawing of
its panel, plays its keys, knobs and pads, and sends apps, over the same debug port and with the same client
(`tools/screen/debug_port.js`, which the site's build copies in; `website/static/connect/`). `tools/screen/` is the
same without the site, served from your own machine:

```sh
python3 -B tools/screen/serve.py                 # serves the page on http://localhost:8765/ and opens it
```

Use Chrome, Edge or Firefox: the page talks to the unit with Web MIDI. Click **Connect** and allow MIDI access when the
browser asks; it finds the debug port as `usb_debug.py` does. Web MIDI works only on a secure page, which
`localhost` is; that is why the page is served rather than opened as a file.

- **The screen** is polled as fast as the port answers, about 20 frames a second (a screen takes about 50 ms).
- **The unit's own keys, pads and knobs** show on the drawing as they are used, read with `INPUT` after each screen
  (protocol 11; with an older Enaga only the page's own presses show).
  **Size** and **Tint** change how it is drawn. **Save PNG** keeps the current frame at the chosen size, and
  **Pause** stops polling.
- **Input:**
  - Buttons send keys, held for as long as you hold them, and **Menu** sends F1 + POWER.
  - Knobs turn with the mouse wheel or the small arrows, and push when clicked.
  - Pads send the velocity set below them.
  - The keyboard works too; the page lists its keys. **Esc** lets go of everything.
- As with scripts, the unit shows its small square while input comes from the page, and anything pressed on the
  unit takes over.
- **Send an app:** pick an `APP.ENA`; **Run** starts it from the unit's memory, **Install** writes it to the card
  (the folder is taken from the app's name; change it if you like), **Install and run** both. The app that is
  running stops first. About 1 s for the synth.
- **One program at a time:** on Windows' older MIDI stack only one program can hold the port. Close
  `usb_debug.py` before connecting, and click **Disconnect** before using it again.

The page's protocol code, `tools/screen/debug_port.js`, also runs under Node. `tests/test_screen_page.py` drives it
against the firmware on the emulator.

## Recording a video

`enaga video` (`tools/video.py`) records what the unit shows and plays, as a video to share. It takes the sound from the
unit's USB audio input **Main**, as it left the app, and the display from the debug port:

```sh
python3 -B tools/video.py jam.mp4                 # records until Ctrl-C, then writes the video
python3 -B tools/video.py jam.mp4 --seconds 60    # or for a minute
python3 -B tools/video.py jam.mp4 --shape tall    # for a phone: 1080 x 1920, the display in the middle
```

It needs ffmpeg on the PATH and two Python packages, `pip install python-rtmidi sounddevice`.

| Option | Does |
|---|---|
| `--shape square` | the display alone, 1024 x 1024 (the default) |
| `--shape wide`, `--shape tall` | the display on black in 1920 x 1080, or 1080 x 1920 |
| `--scale 4`, `--scale 16` | half or twice those sizes; each of the display's pixels is that many of the video's, with sharp edges |
| `--yellow` | the display in the unit's own yellow instead of grey |
| `--keep` | keeps the take, `jam.take`: `sound.wav` (48 kHz, 16-bit, not compressed) and the display as it came |
| `--take jam.take` | makes a video from a kept take instead of recording, in another shape for example |
| `--sync MS` | shows the picture that much later, or earlier if negative |
| `--input`, `--port` | a part of the audio input's or the debug port's name, if the wrong one is picked |

- **The video is made after the recording,** so encoding can't disturb it. If that fails, the take stays and `--take`
  tries again.
- **Frames:** the display is fetched 30 times a second. Most apps draw 20.
- **What it costs the unit:** the app's `audio` is not held up, and only the rows that changed are sent, so most apps won't
  notice. A display that changes completely in every frame takes up to a fifth of the main loop's time.
- **Windows' microphone access** must be on, for desktop apps too: Windows counts the unit's sound as a microphone. With it
  off, the recorder can't open the input.
- **One program at a time:** on Windows' older MIDI stack, close the Connect page first.
- **WSL** doesn't see the unit: run it with Windows' own Python.
- **Silence:** Windows and macOS only let programs record if they may use the microphone (Privacy settings). On macOS
  that permission is the terminal's.
- **A busy app:** if it was late with blocks of sound while recording, the tool says so at the end.

## Scripts

`usb_debug.py` is also a Python module. Put the folder holding it on the path (for example
`PYTHONPATH=path/to/sdk/tools`), then:

```python
import usb_debug

c = usb_debug.open_port()                # finds the debug port; Client
try:
    c.log(True)
    c.log_lines(0.5)                     # the lines kept from before
    c.press("STEP1")
    lines = [text for _, text in c.log_lines(1.0)]
    assert "STEP 1 ON" in lines, lines   # whatever your app logs
    frame = c.screen()                   # 128 rows of 128 greys, 0-15
    assert frame[10][20] == 15           # a pixel your app lights
    with open("after-step1.png", "wb") as f:
        f.write(usb_debug.png(frame))
    c.pad(3, 100)                        # a pad held, with pressure, for 2 s
    c.pressure(3, 60)
    c.wait(2)
    c.pad(3, 0)
finally:
    c.log(False)
    c.release()                          # nothing left held
```

`Client` methods:

| Method | Does |
|---|---|
| `press(*keys, hold=0.0)` | keys pressed in order, held `hold` seconds, let go in reverse |
| `key(key, down)` | one key down (`True`) or up |
| `turn(encoder, detents)` | a knob, `"A"`-`"D"`, `"VALUE"` or 0-4, by detents (-8192 to 8191) |
| `pad(pad, velocity=100)` | pad 0-14 pressed with velocity 1-127, or let go with 0 |
| `pressure(pad, value)` | pressure 0-127 on a pad held with `pad()` |
| `release()` | lets go of everything held from the computer |
| `wait(seconds)` | waits, keeping held input held. Use it instead of `time.sleep` while anything is held |
| `screen()` | the display: a list of 128 rows, each 128 greys from 0 (black) to 15 |
| `log(on)` | starts or stops the log |
| `log_lines(timeout)` | `(number, text)` for the log lines that arrived, waiting up to `timeout` seconds for the first |
| `status()` | the `NAME VALUE` lines, as a list of strings |
| `hello()` | the firmware's greeting, `ENAGA <version> <protocol>` |
| `peek(address, words=1)` | words of memory |

`usb_debug.png(frame)` turns a frame into PNG bytes. `usb_debug.KEYS` maps key names to numbers. The methods raise
`RuntimeError` when the unit refuses something (`POWER` without F1, pressure on a pad not held), `TimeoutError` when
no answer comes, and `ConnectionError` when the port goes away.

With USB MIDI (any MIDI library, on the "Enaga SmplTrek" port) and USB audio (the unit is a sound card: record its
output, or play into it as an input), a script can check an app's MIDI and sound as well.

## Status

`status` prints one line per item:

| Line | Shows |
|---|---|
| `VERSION` | Enaga's version |
| `BUILD` | the commit the firmware was built from (`d0eb6c1`), with `+` if it had changes not yet committed, or `unknown` |
| `UPTIME_MS` | milliseconds since power-on |
| `APP`, `APP_STATUS` | the app running, and whether it runs, failed to load, or was stopped |
| `CRASH`, `CRASH_PC` | why the last app stopped, and where, if it crashed |
| `AUDIO` | the audio engine's state, blocks run, and overruns (blocks the app's `audio()` took too long for) |
| `AUDIO_LOAD_PEAK` | the highest audio load since start-up, per mille of the block's time |
| `USB_AUDIO_OUT`, `USB_AUDIO_IN` | USB audio packets each way, with overruns and underruns |
| `USB_DRIVE` | USB DRIVE's sectors read and written, and errors |
| `USB_MIDI_LOST` | USB MIDI bytes dropped because the computer wasn't reading |
| `MIDI` | MIDI messages in (from the inputs the MIDI IN setting allows) and out, and messages dropped |
| `SD` | SD card sectors read and written, and the last error |
| `BATTERY` | 0-4, or -1 on USB or adapter power |
| `LOG_COUNT` | lines logged since start-up |
| `USB_DRIVE_TIME` | since USB DRIVE opened, per direction: 8 KiB reads (`R`) and writes (`W`), ms in the SD driver, ms between them; then chunks read ahead and written behind (the card working while USB moves the next) |
| `USB_DRIVE_PACKETS` | since USB DRIVE opened: the drive's packets to the computer and the ms it took to collect them, and packets from it and the ms between them |
| `USB_DRIVE_FIFO` | at each of those packets, whether the unit had the next one ready (`IN_QUEUED`, `OUT_ALONE`: the computer is the slower side) or not (`IN_EMPTY`, `OUT_BACKLOG`) |
| `USB_ISR` | since USB DRIVE opened: USB interrupts, their total and longest time in microseconds |
| `USB_SPEED` | `HIGH` or `FULL` once a computer has configured the unit, else `-` (the USB SPEED setting) |
| `USB_AUDIO_COST` | what sending audio to the computer costs, in CPU cycles (372 a microsecond): `WRITE` the last audio block's conversion of Main and Out 1-8 into the USB ring (the block's budget is 496,000), `LOAD` the last packet's copy into the USB FIFO (each 1 ms frame, or 125 us microframe at high speed), each with its `PEAK` since the recording started |
| `BACKSTOP` | the watchdog's backstop for hangs with interrupts off: `ON` once started, `OFF` before that and after a kernel crash or the switch-off; `KICKS` the times the 10 ms tick restarted its timer (about 100 a second; the timer only fires if they stop) |
| `AUDIO_LOAD_AVERAGE` | the audio load smoothed over about 0.34 s, per mille of the block's time |
| `AUDIO_RESTARTS` | the times since start-up the audio output stopped (an underrun of the codec's interface) and Enaga restarted it; each also logs `AUDIO RESTARTED` |
| `CARD_PAUSES` | the times since start-up the card's work gave way to the main loop in the middle of a FatFs call, while it waited on the card (docs/design.md "The card off the main loop") |
| `CARD_MAP` | `<n> US <total> MAX_US <longest>`: the cluster maps FatFs's fast seek has made since start-up (one per file read through a stream or in jumps), their time in all and the longest, in µs of wall time (given way and audio's interrupts included, so longer under load). A stream makes its map once its ring is first full, or at a seek before that |
| `CARD_TIME` | `RUN_US <a> WAIT_US <b> PAUSED_US <c> AWAY_US <d>`, µs since start-up, each wrapping at 2^32 (71 minutes): `RUN` on the card's context, `WAIT` in the SD driver's waits on the card (given way in them included), `PAUSED` given way in the middle of a round, `AWAY` in the main loop between passes with card work waiting (`PAUSED` among it). Two readings around card work: `WAIT - PAUSED` the card's own time, `RUN - (WAIT - PAUSED)` FatFs and Enaga on the CPU, `AWAY` what the main loop took from it |
| `CARD_SPACE` | `files::space` as an app would have it: its result (0, or `-12` while still counting, `-1` with no card), `FREE_KIB` and `TOTAL_KIB`; `COUNT_MS`, how long the last count after a mount took (0 when FatFs had the count already, as on FAT32 with a valid FSINFO), and `COUNTS`, how many there have been (docs/design.md "The card's free space") |

The four `USB_DRIVE_...` lines and `USB_ISR` are for work on Enaga's USB DRIVE speed. On a computer, a port on the
CPU's own USB controller (often the rear ones) can be several times faster for USB DRIVE than one on the chipset's,
and the unit's audio streams take some of the bandwidth: disable the unit's audio devices in the computer's sound
settings during a big copy if they aren't needed.

## Peek

`peek` reads words of RAM, the USB controller's wrapper registers and the system configuration registers. Other
addresses are refused. Give an address (`peek 0xC0001000 4`), or a firmware variable's name with the firmware's
symbols (`peek log_count --elf enaga.elf`). This is mostly for work on Enaga itself.

## Profile

`profile` samples where the CPU is, on the unit itself, with its caches and memory as they are (the emulator's
profiles leave out what a cache miss costs). A timer interrupts every `--interval` microseconds (1,013 by default:
no multiple of the 1,333 us audio block, so the samples don't lock to one place in it) and Enaga records the address
it interrupted, up to 8,192 samples. The tool then reads them and counts them by function, with the symbols of the
ELFs given: your app's `app.elf` (in its build folder), and Enaga's `enaga.elf` if you have it. Without one, an
address counts as `(app)` or `(Enaga)`. With `enaga.elf`, the main loop asleep between passes counts as `(idle)`.

```
python3 -B tools/usb_debug.py profile --app ~/my-synth/build/app.elf --seconds 5
5000 samples, every 1013 us
  41.2 %    2060  (idle)
  30.5 %    1525  synth::Engine::render(float*, unsigned long)
   ...
```

The sampling interrupt reaches into your `audio()`, so its code shows where it runs. Enaga's own interrupt handlers
run with interrupts off, so their time shows at the address they return to, most often `(idle)`: the handler
woke the main loop from its sleep. So `(idle)` is the time asleep plus Enaga's handlers'; your app's share is what
the table says. 8,192 samples at the default interval take 8.3 s; a longer run stops there.

## The protocol

To talk to the port from another language: every message is a SysEx with the non-commercial ID, `F0 7D 45 <command>
<data> F7`, on the debug port. Data bytes are 7-bit. Numbers go as groups of 7 bits, lowest first: a 32-bit word in 5
bytes, a 14-bit value in 2.

| Command | From the computer | The unit's answer |
|---|---|---|
| `00` | HELLO | `00` "ENAGA <version> <protocol>" |
| `01` | LOG ON | `01` <number: 3 bytes> <text> for each line kept, then each new line; `02` <count: 3 bytes> for lines lost |
| `02` | LOG OFF | none |
| `03` | STATUS | `03` <text> per line, then `03` alone |
| `04` | SCREEN | `04` <row> <128 greys> for each row, 0-127 |
| `05` | PEEK <address: 5> <words: 1-32> | `05` <address: 5> <word: 5> ... |
| `06` | KEY <key: 0-47, 48 for POWER> <1 down, 0 up> | `06`, once a frame has been drawn after it |
| `07` | TURN <encoder: 0-4> <detents: 2, two's complement> | `07`, likewise |
| `08` | PAD <pad: 0-14> <velocity: 1-127, 0 releases> | `08`, likewise |
| `09` | PRESSURE <pad> <0-127> | `09`, likewise |
| `0A` | RELEASE | `0A`, likewise |
| `0B` | APP_BEGIN <size: 5> enc(header: 64) | `0B`: the running app stops, the header is checked |
| `0C` | APP_DATA <offset: 5> enc(up to 256 bytes) | `0C` <next offset: 5>: the package's bytes, in order |
| `0D` | APP_END <flags> [folder] | `0D` once the CRC is right; flags: 1 install as /ENAGA/APPS/<folder>/APP.ENA, 2 start |
| `0F` | FILE_INFO <path> | `0F` <1 there, 0 not> <size: 5>, for a path under /ENAGA/DATA/<folder>/ (protocol 8) |
| `10` | FILE_BEGIN <size: 5> <crc: 5> <path> | `10`: a file of that size and CRC-32 follows for the path, which must be under /ENAGA/DATA/<folder>/, with no `.` or `..` parts; the running app stops first |
| `11` | FILE_DATA <offset: 5> enc(up to 256 bytes) | `11` <next offset: 5>: its bytes, in order |
| `12` | FILE_END | `12` once its size and CRC are right; it is written as `<path>.NEW` and only then renamed, so a transfer cut short leaves no half file |
| `0E` | PROFILE <op> [<interval us: 2>] | `0E` <running> <samples: 5> <address: 5> <capacity: 3> <interval us: 3>; op 1 starts the sampler afresh (50-16383 us, 1013 if not given), 0 stops it, 2 only asks. The samples, 32-bit addresses, are read with PEEK from `address` (protocol 8) |
| `13` | APPS | `13` "<crc> <folder>/<name>" for each app installed (up to 48), crc the package header's payload CRC-32 in 8 hex digits (`-` if the folder holds no package), then `13` alone; refused NO CARD (protocol 9). The Apps page compares the CRC with its build's to mark apps with newer builds |
| `14` | SCREEN_CHANGED <screen: 0-127> | `14` <row> <128 greys> for each row that differs from that screen, then `14` <screen>: this one's number, for the next request. Every row if that wasn't the last screen sent; 0 asks for all (protocol 10). `usb_debug.py`, the Connect page and `enaga video` use it, and `04` with an older Enaga (protocol below 10 in HELLO's answer) |
| `15` | INPUT | `15` <keys: 7> <pads: 3> <knobs: 5 x 2>: what is held on the unit itself, not from the computer. Keys as bits 0-47 (`enaga_key`) and 48 (POWER), pads as bits 0-14, then each knob's count of detents (A, B, C, D, VALUE) in 14 bits, wrapping; all as groups of 7 bits, lowest first (protocol 11). The Connect page asks after each screen |

`enc()` is 8-bit data as 7-bit bytes, seven at a time: a byte of their top bits (bit i for byte i), then their low 7
bits. An app sent with APP_END's start bit starts on the unit's next main-loop pass; STATUS `APP` and `APP_STATUS`
say when it runs or why not (`usb_debug.py`'s `send_app` waits for that). One started from memory leaves no boot
record, so the unit doesn't start it again at power-on.

A refused request is answered `7F <command> "<reason>"`, and an unknown command `7F <command> "UNKNOWN"`. The unit
answers one request at a time: a new one waits for the message under way to finish, then replaces the rest of the
answer. If the computer stops reading for 2 s, the unit stops sending the log and the answer. The protocol number in
HELLO's answer goes up when commands are added. `firmware/usb/usb_debug.c` has the full description.
