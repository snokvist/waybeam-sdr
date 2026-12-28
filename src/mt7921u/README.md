# MT7921AU over USB

- `card.cpp`: the adapter as an `MtCard` (`src/mt_card.h`): start-up, streams, the sample ring.
- `base.h`: the radio's base state. A PCIe card has it from the Wi-Fi driver that ran before; a USB adapter that was just plugged in has nothing.
- `kernel/`: stands in for the kernel, so that `mediatek/driver/sdr_mcu.c` and `sdr_rf.c` compile here unchanged.
- `kernel/sdr_fw.h`: `mediatek/firmware/sdr_fw.S` assembled for USB. After a change there:

      python3 mediatek/firmware/build_fw.py mediatek/firmware/sdr_fw.S src/mt7921u/kernel/sdr_fw.h --usb --cross mediatek/.toolchain/nds32/bin/nds32le-elf-

`base.h` is from one adapter (EDUP AX3000, die 0x79728a10); the die is checked before anything is written.
