# rZVM LED preview for Raspberry Pi Zero 2 W

This local preview runs a small subset of Z# on 64-bit Raspberry Pi OS.
The C23 loader uses the Z# parser or bytecode reader. RYPE evaluates
the whole LED sequence before the Linux driver requests GPIO17. No graphics,
Python runtime, network connection or shared RYPE library is required.

## Install and simulate

Copy `rZVM-LED-Pi64.tar.gz` to your Pi home directory. If SSH is already
enabled, you can use `scp rZVM-LED-Pi64.tar.gz username@pi-address:~/` from
the folder containing the download. Replace both the username and the address.
See [Raspberry Pi's SCP instructions](https://www.raspberrypi.com/documentation/computers/remote-access.html#share-files-with-scp).

Run these commands as your usual Pi user, without sudo.

```sh
cd ~
tar -xzf rZVM-LED-Pi64.tar.gz
cd rZVM-LED-Pi64
sh install.sh
~/.local/bin/rzvm simulate Blink.zsharp
```

Keep the extracted folder for editing. The installer checks the supplied files,
installs the two executables into `~/.local/bin` and leaves existing different
executables alone. The simulation lists five flashes from 0 to 5000 ms without
accessing hardware. `Toggle.zsharp` gives a single one-second flash.

## Connect a two-legged indicator LED

**Leave an unidentified light disconnected.** This example assumes a standard
low-current red indicator LED. Do not connect a bulb, LED strip, USB light,
5 V module or mains device directly to the GPIO pins.

1. Shut the Pi down and disconnect its power. Check that the 40-pin header
   is fitted. If you see only bare holes, use a board with a fitted header or
   have a suitable header installed before using jumper wires.
2. Connect **physical pin 11** (BCM GPIO17) through a **330 Ω resistor** to
   the LED’s long leg (anode). Connect the short leg (cathode) to **physical
   pin 6** (GND). Check pin numbers and polarity before restoring power.
   See the [pin layout](https://gpiozero.readthedocs.io/en/stable/cli_pinout.html),
   [Pi GPIO electrical guidance](https://www.raspberrypi.com/documentation/computers/raspberry-pi.html#gpio)
   and [LED example](https://projects.raspberrypi.org/en/projects/physical-computing-with-scratch/1).
3. Power up and run the following from the Pi.

```sh
cd ~/rZVM-LED-Pi64
~/.local/bin/rzvm run Blink.zsharp --gpio17
```

The runtime starts low and requests low again before releasing the pin,
including on Ctrl+C. The kernel controls the line after release.
See [Linux GPIO line ownership](https://docs.kernel.org/userspace-api/gpio/gpio-v2-get-line-ioctl.html).
The two examples were tested under ARM emulation with simulated GPIO.
Real hardware has yet to be verified.

## Change the pattern

```zsharp
zsharp = type.script

noticed room Light[] (
    import rzvm.GPIO():

    noticed brain Start[] (
        rzvm.GPIO.Pins.LED.Toggle[17]:
        wait(1s):
        rzvm.GPIO.Pins.LED.Toggle[17]:
    )
)
```

Use `rzvm.GPIO.Pins.LED.Write[17, alive]:` for on or
`rzvm.GPIO.Pins.LED.Write[17, dead]:` for off. Timing is best effort.
The editable `Blink.zsharp` uses whole milliseconds and an integer counter.
Simulate after editing. The supplied `.zbc` files remain unchanged by edits.

The smaller `~/.local/bin/rzvm-tiny` player accepts only bytecode.
Run `~/.local/bin/rzvm-tiny simulate Blink.zbc` to try it. Both players
support `run FILE.zbc --gpio17`. To rebuild bytecode, use a Gen 2 Z#
compiler in the folder with the supplied project settings, for example
`zsharp compile Blink.zsharp -o Blink.zbc`. The provider is built into
these rZVM players. A normal desktop ZVM does not drive GPIO.

## Limits and troubleshooting

Only run trusted local programs. This preview supports one ordinary room,
one public Start brain, the single rzvm.GPIO import, one optional nonnegative
integer counter, addition, >=, branches, fixed waits, and the two LED methods.
It rejects unsupported instructions. Programs are limited to 64 KiB, 256
instructions, 32 stack slots, 32,768 executed steps, 512 LED and wait events
combined, and 60 seconds of waits. Use finite loops.

If the GPIO request fails, check `id -nG`, `ls -l /dev/gpiochip0` and
`cat /proc/device-tree/model`. The user needs GPIO access. The board must
identify as a Zero 2 W with the expected controller and an unused GPIO17.
The preview requires the Linux GPIO v2 API. It refuses to guess another pin.
For a bare-board layout see [Raspberry Pi's GPIO header notes](https://www.raspberrypi.com/documentation/computers/raspberry-pi.html#40-pin-gpio-header).
