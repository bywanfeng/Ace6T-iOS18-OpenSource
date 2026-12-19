# SM8845 shared support (pre-implementation)

This local source tree is a research scaffold for the OnePlus Ace 6T PLR110. No UniXNU SoC driver or firmware is implemented here yet.

The matched Android inputs are `soc_id=685` (`0x2ad`), revision `1.0`, `qcom,alor` base DTB entry 4 and `macan-CN` DTBO entry 0 from stock build `PLR110_16.0.10.500(CN01)`. Project evidence is in `E:\project\unixnu\docs\hardware-inventory.md`. The base DTB's `/memory/reg` is zero, so no RAM map or load address is asserted here.

Do not treat this directory as a bootable SoC implementation. Shared platform values and component selection must be added only after resource, ownership, and firmware checks.

