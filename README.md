# i219.device

AmigaOS SANA-II Ethernet driver in development for the Intel I219-LM (8086:15d7).
The standalone build currently provides I219Info, which reads the station
address and link status through pcie.library.

Build with the m68k-amigaos toolchain using `cmake -S . -B build` and
`cmake --build build`. Licensed under MPL-2.0.
