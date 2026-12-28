# The MediaTek cards without the kernel module: MT7921AU over USB, MT7922 and MT7921 over vfio-pci

- `card.cpp`: the adapter as an `MtCard` (`src/mt_card.h`): start-up, streams, the sample ring.
- `base.h`: the radio's base state. A PCIe card has it from the Wi-Fi driver that ran before; a USB adapter that was just plugged in has nothing.
- `kernel/`: stands in for the kernel, so that `mediatek/driver/sdr_mcu.c` and `sdr_rf.c` compile here unchanged.
- `kernel/sdr_fw_usb.h`, `kernel/sdr_fw_vfio.h`: `mediatek/firmware/sdr_fw.S` assembled for USB, and for the PCIe cards (`SDR_ROOM`: a stream sends only what the event ring has room for). After a change there both, and the module's `kernel/sdr_fw.h` (without an option):

      python3 mediatek/firmware/build_fw.py mediatek/firmware/sdr_fw.S src/mt7921u/kernel/sdr_fw_usb.h --usb --cross mediatek/.toolchain/nds32/bin/nds32le-elf-
      python3 mediatek/firmware/build_fw.py mediatek/firmware/sdr_fw.S src/mt7921u/kernel/sdr_fw_vfio.h --vfio --cross mediatek/.toolchain/nds32/bin/nds32le-elf-

Only for the PCIe cards:

- `pcie_link.h`: registers and the event ring, through devourer's `src/mt7921`. After a stop the chip's memory is read only once the ring is empty and nothing comes any more (`settle()`).
- `tx.h`, `tx.c`: transmitting. The module's `mediatek/driver/sdr_tx.c` with what it uses of the kernel.
- `../wsdr_mtcard.cpp`: the card for another program, which sends it the module's calls through a socket: `mediatek/tools/sdr_tx.py` where there is no `/dev/mt7921_sdr`. When that one ends, however it does, the transmission is cut off and the card closed.
- `pcie_guard.h`: the process that ends what a dead program left: transmitter off, a half sent transfer finished, registers back, chip reset, in this order. If the program died while the chip was started, loaded or closed, it starts the chip once more and closes it. Without it such a card may need a cold boot.
- `guard_test.cpp`: that process against a made-up card, with kills at random moments. `fault_test.cpp`: what goes wrong without a kill. Both run anywhere: `ulimit -v 900000; mt_guard_test 300; mt_fault_test`.
- `half_test.cpp`: on a real card: transfers broken off, and the program stopped or killed with the transmitter on. `mt_half_test BDF load US` kills it US microseconds after the boot ROM began to load the program. `mt_half_test BDF stall MS...` receives at 320 MB/s and lets nobody empty the event ring for that long (`-MS`: suspends the program): the chip has to wait, for one gap, and the ring must not fill (not looked at while suspended).

`base.h` is from one adapter (EDUP AX3000, die 0x79728a10); the die is checked before anything is written.
