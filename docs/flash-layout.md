# Flash partition layout

`partitions.csv` is the only place that defines the flash layout: 8 MB on the
Atom S3 Lite, two 3 MiB OTA slots. The tools read it. The flash size and the
file name are also set in `platformio.ini` and `sdkconfig.defaults` and must
agree with it. A 4 MB chip needs a new table and edits in those two files.

Needs: PlatformIO (`docs/spec/toolchain.md`), Python 3, a USB cable for the
flash step.

## Current layout (8 MB)

| Region | Offset | Size | Holds |
|---|---|---|---|
| bootloader | `0x0` | `0x8000` | second-stage bootloader, does the rollback |
| partition table | `0x8000` | `0x1000` | generated from `partitions.csv` |
| `nvs` | `0x9000` | `0x6000` (24 KiB) | settings, credentials, BSEC state |
| `otadata` | `0xf000` | `0x2000` | active slot and rollback state |
| `phy_init` | `0x11000` | `0x1000` | unused: PHY data is built into the image |
| (gap) | `0x12000` | `0xE000` | app partitions must start on 64 KiB |
| `ota_0` | `0x20000` | `0x300000` (3 MiB) | firmware slot A |
| `ota_1` | `0x320000` | `0x300000` (3 MiB) | firmware slot B |
| (free) | `0x620000` | `0x1E0000` | unused; no filesystem, assets are in the image |

The images use 36-38 % of a slot (`atoms3` 1,180,992 B). `check.sh` fails an
image that leaves less than 10 % of the smallest app slot free; with 3 MiB
slots that is 2,831,155 B.

```bash
python3 e4x-modules/tools/size_report.py atoms3 atoms3-nobsec atoms3-env4
```

```text
env                  image      limit       slot   used
atoms3             1180992    2831155    3145728  37.5%  ok
atoms3-nobsec      1136064    2831155    3145728  36.1%  ok
atoms3-env4        1133200    2831155    3145728  36.0%  ok
```

## What depends on the layout

| Where | What it holds | Change when |
|---|---|---|
| `partitions.csv` | the layout itself | always |
| `platformio.ini`: `board_build.partitions` | file name of the table | the file is renamed |
| `platformio.ini`: `board_upload.flash_size` (unset) | flash size for the table check and `esptool`; without it the board file `m5stack-atoms3` supplies `8MB` | the chip size differs |
| `sdkconfig.defaults`: `CONFIG_ESPTOOLPY_FLASHSIZE_8MB` | flash size written into the image headers | the chip size differs |
| `sdkconfig.defaults`: `CONFIG_PARTITION_TABLE_CUSTOM_FILENAME`, `CONFIG_PARTITION_TABLE_FILENAME` | file name of the table | the file is renamed |
| `e4x-modules/tools/size_report.py`, `tools/mock_server.py`, `tools/device_smoke.py` | smallest app slot (size limit, OTA upload limit, oversize upload test) | never: they read the table through `e4x-modules/tools/partition_table.py` |

The firmware has no partition offset or size compiled in. OTA takes the
target slot from `esp_ota_get_next_update_partition()`, so the upload limit
(`413`) follows the slot size. Settings and BSEC state find the `nvs`
partition by type.

The flash size is written into the bootloader and app image headers. A chip
smaller than the header fails to start (`Probe failed`); a larger chip works
but uses only the header size and logs a warning. PlatformIO warns at build
time when `board_upload.flash_size` and the SDK flash size differ.

The table sits at `0x8000` and is written only over USB. OTA replaces the
app slots and never the table.

## Switch to a 4 MB chip

The table below keeps the 8 MB offsets for everything before the slots and
shrinks both slots to 1.875 MiB (`0x1E0000`). The last 128 KiB stay free.
It was built and checked on the host for the ESP32-S3 only, not flashed on a
4 MB board.

1. Save the table as `partitions-4mb.csv` in the repository root.

   ```csv
   # Name,   Type, SubType, Offset,   Size
   nvs,      data, nvs,     0x9000,   0x6000
   otadata,  data, ota,     0xf000,   0x2000
   phy_init, data, phy,     0x11000,  0x1000
   ota_0,    app,  ota_0,   0x20000,  0x1E0000
   ota_1,    app,  ota_1,   0x200000, 0x1E0000
   ```

2. In `platformio.ini`, section `[idf]`, point to the new table and set the
   flash size.

   ```ini
   board_build.partitions = partitions-4mb.csv
   board_upload.flash_size = 4MB
   ```

3. In `sdkconfig.defaults`, replace the flash size and both file names.

   ```text
   CONFIG_ESPTOOLPY_FLASHSIZE_4MB=y
   CONFIG_PARTITION_TABLE_CUSTOM_FILENAME="partitions-4mb.csv"
   CONFIG_PARTITION_TABLE_FILENAME="partitions-4mb.csv"
   ```

4. Delete the generated per-env configs, then build.

   ```bash
   find . -maxdepth 1 -name 'sdkconfig.*' ! -name sdkconfig.defaults -delete
   pio run -e atoms3
   ```

   The build prints no `Flash memory size mismatch` warning.

5. Check that the images fit the new slots. All three must say `ok`.

   ```bash
   python3 e4x-modules/tools/size_report.py --partitions partitions-4mb.csv \
           atoms3 atoms3-nobsec atoms3-env4
   ```

   ```text
   env                  image      limit       slot   used
   atoms3             1180992    1769472    1966080  60.1%  ok
   atoms3-nobsec      1136064    1769472    1966080  57.8%  ok
   atoms3-env4        1133200    1769472    1966080  57.6%  ok
   ```

6. Flash over USB, because the table changes (`<PORT>` is the serial port,
   for example `/dev/cu.usbmodem1101`).

   ```bash
   pio run -e atoms3 -t upload --upload-port <PORT>
   ```

> **Warning:** a board that already ran the 8 MB layout may have `otadata`
> pointing at `ota_1`, which now sits at another offset. Erase `otadata`
> before the first start so the bootloader runs `ota_0`. `nvs` keeps its
> offset, so settings and credentials survive.
>
> ```bash
> ~/.platformio/penv/bin/python ~/.platformio/packages/tool-esptoolpy/esptool.py \
>   --port <PORT> erase_region 0xf000 0x2000
> ```

Confirm the flash size in the built images (run it before the flash step if
you prefer); both lines must say `4MB`.

```bash
for f in bootloader firmware; do
  ~/.platformio/penv/bin/python ~/.platformio/packages/tool-esptoolpy/esptool.py \
    image_info --version 2 .pio/build/atoms3/$f.bin | grep 'Flash size'
done
```

```text
Flash size: 4MB
Flash size: 4MB
```
