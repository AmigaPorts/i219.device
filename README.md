# i219.device

A SANA-II Ethernet driver for the Intel I219-LM (8086:15d7) on AmigaOS 3.x.
It uses pcie.library and supports Roadshow on the HP EliteBook 840 G5.

Install `i219.device` in `DEVS:Networks/` and copy `NetInterfaces/I219` to
`DEVS:NetInterfaces/` for DHCP. Build with the m68k-amigaos toolchain using
`cmake -S . -B build` and `cmake --build build`. See [sources and licensing](SOURCES.md).
