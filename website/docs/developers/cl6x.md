---
slug: /developers/cl6x
sidebar_position: 4
title: Faster code with cl6x
---

<!-- SPDX-License-Identifier: MIT -->

The compiler that comes with Enaga is GCC, and it's all you need to build any app. **cl6x** is Texas Instruments' own
compiler for the unit's processor. It's an optional, free download, and it makes sound-processing loops
**2 to 10 times faster**. Install it if your app runs its own DSP in `audio()`.

## What you gain

This processor can start up to eight instructions in a cycle, and begin the next pass of a loop before the last has
finished. cl6x arranges loops that way; GCC rarely can. One loop, 64 stereo frames with a gain and a limit at ±1:

| Built by | Cycles a block |
|---|---:|
| cl6x | 289 |
| GCC | 2,655 |

(Measured on the emulator.) A block has 496,000 cycles, so one such loop hardly matters either way. A synth that runs
dozens of them for every voice is where it decides how many voices fit.

**You have some of this already.** The SDK's DSP library (filters, oscillators, reverb and the rest) comes built with cl6x, so
an app made of library blocks gets its speed with GCC alone. cl6x helps with the loops you write yourself. It makes
no difference to your app's screens, files or MIDI.

## Install it

1. Download the **C6000 code generation tools** for Linux from
   [TI's page](https://www.ti.com/tool/C6000-CGT). Enaga is tested with version 8.5.0.LTS.
2. Run the installer with your home folder's `ti` as its place, where Enaga looks for it:

   ```bash
   chmod +x ti_cgt_c6000_8.5.0.LTS_linux-x64_installer.bin
   ./ti_cgt_c6000_8.5.0.LTS_linux-x64_installer.bin --mode unattended --prefix ~/ti
   ```

3. `enaga doctor` should now show **TI cl6x** as found.

If it's somewhere else, set `ENAGA_TI_CGT` to its folder.

## Use it

cl6x builds the files of your app whose names end in `.ti.c`. GCC builds everything else. Put the heavy loops in one, as
plain C functions:

```c title="drive.ti.c"
void drive(const float *restrict in, float *restrict out, float gain, int n)
{
    int i;
    for (i = 0; i < n; i++) {
        float x = in[i] * gain;
        x = x > 1.0f ? 1.0f : x;
        out[i] = x < -1.0f ? -1.0f : x;
    }
}
```

and call them from your app:

```cpp title="app.cpp"
extern "C" void drive(const float *in, float *out, float gain, int n);
```

Then ask how the loops came out:

```bash
enaga build ~/my-synth --loops
```

```
drive.ti.c:5: pipelined, ii 2 (7 iterations at once)
```

**`pipelined` is the word to look for.** `ii 2` means a new pass starts every 2 cycles. When a loop isn't pipelined, the
line says why. The usual reasons:
- **An `if`, or a call, inside the loop.** Write `condition ? a : b`, and use the DSP library's math.
- **A division.** The processor has no divide instruction: multiply by the reciprocal.
- **Pointers that might overlap.** Mark them `restrict`, as above, if they never do.

**Without cl6x, `.ti.c` files still build,** with GCC, and work the same but slower. So anyone can build your app from its
source.

## When you publish

**The template's release workflow doesn't install cl6x,** so the app it publishes has its `.ti.c` files built by GCC. If
your app depends on the speed, add this step to `.github/workflows/release.yml`, before **Build**:

```yaml
      - name: Install TI's compiler
        run: |
          curl -sSfL --retry 3 -o /tmp/cgt.bin https://dr-download.ti.com/software-development/ide-configuration-compiler-or-debugger/MD-vqU2jj6ibH/8.5.0.LTS/ti_cgt_c6000_8.5.0.LTS_linux-x64_installer.bin
          echo "772511aa92dc36bd32622aad754c08797cefd8973bfd6c7bc1ceeb784955b37c  /tmp/cgt.bin" | sha256sum -c
          chmod +x /tmp/cgt.bin
          /tmp/cgt.bin --mode unattended --prefix "$HOME/ti"
```

The reference has more: [what fits in a block](https://github.com/seawaffle/enaga/blob/main/docs/api.md#what-fits-in-a-block), with each library function's
cost under both compilers, and
[writing inner loops for cl6x](https://github.com/seawaffle/enaga/blob/main/docs/api.md#writing-inner-loops-for-cl6x).
