# brcm-emmc.device for AmigaOS 4

Kickstart module for AmigaOS 4.1 Classic under Emu68 on a Raspberry Pi 4 or 400: the SD card, without
interrupts nor DMA. It lets `diskboot.kmod` see the card the Pi started from.

- **Read-only unless the settings say otherwise**: writes return `TDERR_WriteProt`, except on the units named by `WRITE`.
  The whole card (unit 0) and hidden units can never be written to.
- A write is answered once the card has programmed the data and reports no error. Nothing is held back in the driver.
- Unit 0 is the whole card, units 1 to 4 the MBR partitions of type `0x76` (or GPT equivalents), in order.
- `brcm-emmc.config`, a text file in the KickLayout (optional): `HIDE 1` makes unit 1 impossible to open, for a partition
  that is not for AmigaOS 4. `WRITE 2` makes unit 2 writable. Several units on a line, `;` for a comment. The other units keep their numbers. A card with a
  FAT partition also needs `HIDE 0`: `diskboot` finds that partition through unit 0, and DOS may try to start from it.
- Trackdisk, TD64, NSD and SCSI-direct commands.

The driver takes the controller over from the 68k `brcm-emmc.device` of AmigaOS 3: it resets both the controller and
the card. It relies on what that driver left: card powered, 3.3 V signalling, clock divider for 50 MHz or less
(no `emmc` overclock). It then runs the card at half that speed.

## Build

```sh
make docker   # build/brcm-emmc.device.kmod, with the image amigadev/crosstools:ppc-amigaos
make test     # the card code against a model of the controller, on the PC
```

`tests/on_emu68.c` and `tests/units.c` run the same code on Emu68's PowerPC from AmigaOS 3.

In the KickLayout, before `diskboot.kmod`:

```
MODULE Pi400/brcm-emmc.device.kmod
MODULE Pi400/brcm-emmc.config
MODULE Pi400/diskboot.config
```

with `brcm-emmc.device 5 1` in `diskboot.config`.

## State

0.4. SmartFilesystem works too: a whole AmigaOS 4.1 was installed on an SFS volume and starts from it (2027-01-02). 0.3
made its `Mount` hang, because `Open` returned no error code to diskcache.library. Reading and writing run on a
Raspberry Pi 400 (2027-01-02): twelve files written by AmigaOS 4 to an FFS volume were identical after a restart of the
machine. In QEMU the image of the card was also compared from outside: the boot partition, the partition tables and the
other volume of the unit had not changed. Tried with one card only: use one you can lose.

## Limits

- The task keeps the PowerPC busy while it waits for the card.
- Register addresses are fixed (BCM2711, as Emu68 maps them), not read from the device tree.
- Messages go through `DebugPrintF()`.

## Licence

[MPL-2.0](LICENSE). The OS4 part derives from `sata.device`, `apic.intc` and `interrupt.library` of AmigaPorts (Marlon
Beijer), the start sequence of the card from Michal Schulz's `brcm-emmc.device`.
