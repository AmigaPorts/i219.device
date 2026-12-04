# i219.device

**i219.device has been superseded by intelgigabit.device**, which supports
the Intel I219-LM (8086:15d7). [Intel Gigabit driver](https://github.com/AmigaPorts/intelgigabit.device)

To migrate Roadshow, install `intelgigabit.device` in `DEVS:Networks/`.
Replace the old `I219` NetInterfaces profile with the supplied
`NetInterfaces/IntelGigabit` profile for DHCP. If you have a custom profile,
change its `device=` entry to `intelgigabit.device` and keep your network
settings. Restart AmigaOS to load the new driver.

A SANA-II Ethernet driver for the Intel I219-LM (8086:15d7) on AmigaOS 3.x.
It uses pcie.library and supports Roadshow on the HP EliteBook 840 G5.

Install `i219.device` in `DEVS:Networks/` and copy `NetInterfaces/I219` to
`DEVS:NetInterfaces/` for DHCP. Build with the m68k-amigaos toolchain using
`cmake -S . -B build` and `cmake --build build`. See [sources and licensing](SOURCES.md).
