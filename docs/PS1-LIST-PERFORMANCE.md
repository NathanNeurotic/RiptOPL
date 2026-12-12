# PS1 library performance

The filesystem PS1 list has an optional source-local snapshot (`ps1games.bin`), controlled by the existing per-device Remember Game List setting. Its version, row size, filter signature, length and checksum are checked on load. A complete identical scan skips rewriting the snapshot; a corrupt cache detected on load falls back to scanning and is replaced only after a complete successful scan. A short or failed cache write is discarded. If memory is insufficient for the aligned write buffer, the live game list remains usable.

UDPFS now shares a single root walk among ART, THM and LNG discovery. All case variants are kept in enumeration order, and an incomplete root read publishes no asset results. Fresh shares may need a second walk after standard folder creation; already resolved assets perform no further discovery I/O. This does not change the PS2 game scanner or its supported layouts.

## References and credits

- [RIPPS2 build 110 snapshot caching](https://github.com/akilluminati47/RIPPS2/blob/main/elf/patches/0110-ripps2-quicklists.patch)
- [RIPPS2 build 153 shared UDPFS enumeration](https://github.com/akilluminati47/RIPPS2/blob/main/elf/patches/0153-ripps2-udpfs-shared-enumeration.patch)
- [RIPPS2 UDPFS performance notes](https://github.com/akilluminati47/RIPPS2/blob/main/docs/udpfs-compatibility.md)

Thanks to **akilluminati47 and RIPPS2 contributors** for the upstream performance techniques referenced here. RiptOPL implements these independently using its existing scanners and asset callbacks. The upstream emulator timings are not measurements of RiptOPL or a physical-console guarantee.
