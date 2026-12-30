# OpenWrt for ZTE ZXHN F6600P (ZTE/Sanechips ZX279128S)

OpenWrt (`Linux 6.18.55`, `sanechips` target) board port, device tree, opt-in GPON/OMCI stack, native `sysupgrade` handler, and `0x168` firmware container packer for the **ZTE ZXHN F6600P** (`HW V9.1.41`, **SPI-NAND**, TM / Unifi Malaysia AX3000 Wi-Fi 6 GPON ONT), layered on top of the shared `ZX279128R/S` kernel/offload/LuCI stack in [`JingAr87/laughing-waffle`](https://github.com/JingAr87/laughing-waffle).

> **Status (`v2.7.3`):** **Live-verified on hardware!** All 4 Gigabit Ethernet ports (factory MACs + hardware PPE offload), dual-band `MT7916AN` AX3000 Wi-Fi 6 (`HE40` + `HE160`, **`1.7 Gbps` avg / `1.8 Gbps` peak DL, `950–1000 Mbps` UL (`1.1 Gbps` peak)** via Mini-WED), **IPv6 hardware offload**, **WireGuard**, **live CPU overclocking (`1000–1500 MHz`)**, **experimental 6 GHz Wi-Fi 6E switcher**, **USB 2.0 + USB 3.0**, **opt-in native GPON + OMCI + bidirectional VLAN/PPPoE HW PPE offload (`2.0 Gbps DL / 1.2 Gbps UL` at `~0%` CPU) + ASIC DSCP → PON priority queue QoS**, on-die SoC thermal sensor, all 13 front-panel LEDs, persistent `~18.9 MiB` JFFS2 overlay, **config-preserving LuCI `sysupgrade`**, and Stock Slot 1 rollback (`x3060z-fwslot`) are verified on hardware.

![OpenWrt LuCI Status on ZTE ZXHN F6600P](images/f6600p-luci-status.png)

| ZXIC Hardware Monitor (Temps, CPU OC & Mini-WED) | GPON Optics, Live O5 & Configurable OMCI (`v2.7.1`) |
| :---: | :---: |
| ![ZXIC Hardware Monitor Top](images/f6600p-zxic-hw-top.png) | ![ZXIC Hardware Monitor GPON & OMCI](images/f6600p-zxic-hw-gpon.png) |

---

## Hardware Support Matrix

| Feature | ZTE ZXHN F6600P (HW V9.1.41, **SPI-NAND Only**) |
|---|---|
| **SoC / RAM / Flash** | Sanechips `ZX279128S` (2× Cortex-A9 @ 1 GHz, live OC `1000–1500 MHz`, soft-float) / 256 MiB DDR3 / **128 MiB SPI-NAND (`FORESEE F35SQB001G`)** *(parallel NAND revisions are **not supported**)* |
| **Wi-Fi 6 Radio** | MediaTek `MT7916AN` (AX3000, dual-PCIe `14c3:7906` + `14c3:790a` Gen 2, 2.4 GHz `HE40` + 5 GHz `HE160`, experimental 6 GHz switcher) |
| **Ethernet** | 4× integrated GbE PHYs (`LAN1` = `wan`, `LAN2..4` = `lan1..3`, MDIO `0xa..0xd`, HW PPE/IDM flow offload) |
| **USB** | USB 2.0 (`480 Mbps`) + **USB 3.0 SuperSpeed (`5 Gbps`)** (`dwc3-generic-plat`, `xhci-hcd`, `usb-storage`, `usb-net`, FAT32/ext4) |
| **GPON** | **Opt-in** (`enabled=0`, `tx_disable=1` by default) — `zx279128s-gpon` MAC, `f6600p-bob` (`GN25L95` cal + DDM), `f6600p-omcid` (ITU-T G.988 baseline OMCI, configurable `SFU ME 11` / `HGU ME 329 VEIP`, `ME 256`/`257`/`7`, optional `OMCI_REBOOT`), PON/LOS LEDs, **bidirectional VLAN + PPPoE HW PPE offload (`2.0G DL / 1.2G UL`)**, and **ASIC DSCP → T-CONT priority queue QoS** |
| **Bootloader** | `U-Boot V9.1.10P10N9` (**Non-Secure Boot**, `0x168` CRC32 container + JFFS2 `/0uImage`) |
| **OpenWrt Flash Slot** | **Slot 0** (`kernel1` @ `0x01a00000`, 32 MiB) — **Stock Slot 1 (`kernel2` @ `0x03a00000`) preserved!** |
| **Writable Overlay** | `~18.9 MiB` JFFS2 (`rootfs_data`) |
| **LuCI `sysupgrade`** | Supported & verified (preserves settings via `JFFS2_EOF` into `rootfs_data`; no TFTP needed after initial install) |
| **Thermal / Monitor** | Live SoC temp (`temp@94100034`) + `MT7916AN` `hwmon` + **Status → ZXIC Hardware** (`zxic_hw`: temps chart, CPU/IRQ, Mini-WED counters, CPU OC, 5G/6G switcher, GPON/OMCI controls, dual-slot switcher) |
| **LEDs & Buttons** | All 13 front-panel cutouts (14 LED entries) + polled Reset, WPS, and WLAN buttons verified |

---

## Hardware Photos & UART Pinout

| Top-Side PCB | Bottom-Side PCB |
| :---: | :---: |
| ![ZTE ZXHN F6600P Top-Side PCB](images/f6600p-pcb-top.jpg) | ![ZTE ZXHN F6600P Bottom-Side PCB](images/f6600p-pcb-bottom.jpg) |
| `ZX279128S` + `MT7916AN` (under heatsinks), 4× GbE, POTS, USB, GPON SC/APC fiber pigtail, and 4 internal antennas | `FORESEE F35SQB001G` WSON-8 SPI-NAND flash (`D1A1`/`D4A1` top-right) and front-panel LED footprints (`POWER`–`USB`) |

### UART Pinout (`115200 8N1`, 3.3 V Logic)

![ZTE ZXHN F6600P UART Pinout](images/f6600p-uart-pinout.jpg)

4-pin UART header (`X1A3` area, top to bottom in the photo above; labels correspond to the USB-UART adapter leads):
1. **`GND`** — Ground
2. **`TXD`** — Router `RX` (connect USB-UART `TXD`; use a 3.3 V adapter or voltage divider)
3. **`RXD`** — Router `TX` (connect USB-UART `RXD`)
4. **`VCC`** — 3.3 V (square pad, **leave unconnected**)

*(Note: SPL prints early boot status on UART, while stage-2 U-Boot serial is stubbed — see [`BRINGUP_LOG_F6600P.md`](BRINGUP_LOG_F6600P.md#1-verified-hardware--uart-pinout).)*

---

## Flashing Guide

> **Warning:** This port is strictly for **SPI-NAND (`FORESEE F35SQB001G`, 128 MiB)** F6600P hardware with **Non-Secure U-Boot**. Parallel NAND F6600P revisions are **not supported** (tracked in [issue #1](../../issues/1)). Flashing third-party firmware carries inherent risk — back up your flash first. Installing OpenWrt writes **Slot 0 (`kernel1` @ `0x01a00000`)** and leaves **U-Boot (`mtd0`)** and **Stock Slot 1 (`kernel2` @ `0x03a00000`)** untouched.
>
> **Power Supply Note:** Use a solid **12 V / ≥2 A** power adapter. Undersized 12 V supplies can cause brownout resets (and transient `Boot NAND / no nand! ERR!!!` boot-strap misreads) during `MT7916AN` 5 GHz TX spikes.

### Special Finding: Stock U-Boot TFTP Recovery Authentication (`TftpHandler`)
Disassembling stage-2 `U-Boot V9.1.10P10N9` (`TftpHandler` @ `0x4602b380`) revealed two important quirks on post-2024 ISP-customized F6600P builds (`V9.1.10P2N7`):
1. **Stage-2 U-Boot UART is stubbed:** `zte_serial` (`0x4603faec`) has `putc`/`getc`/`tstc` compiled as no-ops, so serial console produces no stage-2 output and cannot be interrupted via UART.
2. **Reset-Button TFTP Recovery requires ZTE OACK `user`/`pass` auth (`root` / `root`):** Holding the Reset button for **5–6 seconds** on power-on triggers `downver version` (`ipaddr=192.168.1.1`, `serverip=192.168.1.100`, `fullfile=upgrade.bin`) with **zero RSA/signature verification** (only IEEE CRC32 over the `0x168` header and payload). However, when Reset-button recovery is active, `TftpHandler` enforces a custom **TFTP `OACK` authentication check** requiring `user` and `pass` options decrypted via AES-128-ECB with the public **NIST FIPS-197** example key (`2b7e151628aed2a6abf7158809cf4f3c`) and matched against `root` / `root` (decoded from `env_na`/`env_pa` = `=@@;`), yielding the 16-byte OACK token `74 2a 80 a9 22 ce 4b 66 6d 3a ba 66 11 6c 15 b9`. Standard TFTP servers (`dnsmasq`, `tftpd64`) do not send these options, causing U-Boot to abort immediately (`NetState = 3`) and reboot.
   - Full protocol write-up and ready-to-use Python recovery TFTP server (`zte_tftp_server.py`): **[JingAr87/refactored-octo-waffle](https://github.com/JingAr87/refactored-octo-waffle)**

Because **Secure Boot is OFF** (`non secure boot` / `non secure uboot`, zero RSA keys in SPL/U-Boot), there are **two initial installation paths**:

### 1. First-Time Install
**Option A: Reset-Button TFTP Recovery (Recommended, No Hardware Tools)**
1. Download `openwrt-sanechips-generic-zte_zxhn-f6600p-squashfs-factory.bin` from [Releases](../../releases), verify its SHA256 against `SHA256SUMS.txt`, and rename it to **`upgrade.bin`**.
2. Assign static IP **`192.168.1.100/24`** (gateway `192.168.1.1`) to your PC's Ethernet adapter and connect it to **LAN1**.
3. Run `zte_tftp_server.py` from [JingAr87/refactored-octo-waffle](https://github.com/JingAr87/refactored-octo-waffle) (sends the required `user`/`pass` OACK tokens for `root`/`root`):
   ```sh
   sudo python3 zte_tftp_server.py upgrade.bin   # Linux / macOS (or run as Administrator on Windows)
   ```
4. Power on the F6600P while holding the **Reset** button for **~6 seconds** until the TFTP transfer begins (`~13 MB/s`). Release Reset and wait ~60–90 seconds for U-Boot to flash Slot 0 and reboot into OpenWrt.

**Option B: External SPI-NAND Programmer (Offline Fallback)**
1. Back up the full 128 MiB SPI-NAND dump first (`FORESEE F35SQB001G`, 3.3 V, WSON-8).
2. Write `openwrt-sanechips-generic-zte_zxhn-f6600p-squashfs-factory.bin` to **`kernel1` (`0x01a00000`)**, leaving `u-boot` (`0x00000000`) and Stock `kernel2` (`0x03a00000`) untouched.

### 2. First Boot Setup
1. Connect via Ethernet (**LAN2–LAN4** are LAN; **LAN1** is WAN) or open Wi-Fi (`OpenWrt-ZXIC` / `OpenWrt-ZXIC-5G`, which come up ~60 s after boot via deferred radio bind) and open **`http://192.168.1.1/`** (`root`, no password initially).
2. **Immediately** set a root password (**System → Administration**) and WPA2/WPA3 Wi-Fi passwords (**Network → Wireless**).

### 3. Future OpenWrt Upgrades (1-Click LuCI `sysupgrade`)
1. Download `openwrt-sanechips-generic-zte_zxhn-f6600p-squashfs-sysupgrade.bin`.
2. In LuCI, go to **System → Backup / Flash Firmware → Flash new firmware image**, upload `*-squashfs-sysupgrade.bin`, keep **Keep settings and retain the current configuration** checked *(fixed & verified in `v2.7.2`+)*, and click **Continue**.

### 4. Rolling Back to Stock Firmware (Slot 1)
Because Stock firmware remains untouched in Slot 1 (`kernel2` @ `0x03a00000`), you can inspect or switch slots over SSH (or from **Status → ZXIC Hardware**) without reflashing:
```sh
x3060z-fwslot status    # Inspect active BootImageNum and both slots
```
To boot Stock Slot 1 (`BootImageNum=0x00000001`), switch the active slot in `others` (`mtd6`) and reboot.

---

## Opt-In GPON & OMCI Quick-Start (`v2.6.0`–`v2.7.3`)

GPON is **disabled by default** (`gpon.global.enabled=0`, `tx_disable=1`, kernel modules not autoloaded) so the laser never fires accidentally on boot, reboot, or crash. It has been bench-verified alongside two other ONUs on a shared F7607P splitter (**0 `ROGUE` alarms**, **0 `SDi`**, **0% neighbor packet loss**, clean `O5 Working`).

Configure everything under **LuCI → Status → ZXIC Hardware** or via UCI (`gpon.global`):
- **`gpon_sn`** (`auto` reads `/tagparam/paramtag`, or a custom 4-char ASCII Vendor ID + 8 hex chars such as `ZTEGxxxxxxxx` / `HWTCxxxxxxxx`)
- **`ploam_pwd`** (ASCII ≤10 chars or hex SLID)
- **`omci_mode`**:
  - `sfu` (default) — `ME 11` (`PPTP ETH UNI` `0x0101`–`0x0104`, covers TM Unifi `0x0101` & Maxis HSBB `0x0102`)
  - `hgu` — `ME 329` (`VEIP` `0x0101`) for HGU/router lines
- **`omci_hw_ver`** (`ME 256 ONU-G` Version, default `V9.1.10`)
- **`omci_equip_id`** (`ME 257 ONU2-G` Equipment ID, default `F6600P`)
- **`omci_sw_ver0` / `omci_sw_ver1`** (`ME 7 Software Image` banks 0 & 1, default `V9.1.10`)
- **`omci_reboot`**: `0` (default, ACK & ignore `OMCI_REBOOT`) / `1` (ACK, wait 1 s, then reboot)
- **PPPoE Hardware Offload (`fw4` note):** To offload `pppoe-gpon_wan` over `pon0.500` / `pon0.621` through the hardware PPE, add an unmanaged `proto='none'` interface on `pon0` assigned to the `wan` firewall zone so `flowtable ft` resolves `pppoe-gpon_wan → pon0.500 → pon0`.

---

## Known Notes
- **Hardware Acceleration (`v2.2`–`v2.7.3`, Mini-WED + PPE):** Built on the shared `ZX279128S` stack in [`JingAr87/laughing-waffle`](https://github.com/JingAr87/laughing-waffle): Integrated DMA (`0x921c8000`, `GIC_SPI 38`), `page_pool` zero-copy recycling, stock `SMCT` (`11/11/128`), `UOPC` empty-resume, TM RED shared-buffer init (`0` drops), and zero-skb DL/UL Mini-WED hooks (`004`–`007`).
  - **GPON VLAN 500 + PPPoE (`v2.7.2`+, 2.5G BRAS, IPv4 NAT + IPv6 routing):** **`2.0 Gbps` DL / `1.2 Gbps` UL** across 2× LAN clients at **`0.01` CPU load (~0% CPU)**, saturating the ITU-T G.984 `2.488G / 1.244G` GPON physical ceiling with zero BMU leaks.
  - **Wi-Fi 6 (`HE160`) ↔ GPON (Mini-WED + PPE):** **`1.7 Gbps` avg / `1.8 Gbps` peak DL**, **`950–1000 Mbps` UL (`1.1 Gbps` peak)**, **99.7% zero-skb Mini-WED DL hit rate**, `0` drops / `0` leaks across 62M+ packets.
  - **ASIC DSCP → PON Priority Queue QoS (`v2.7.3`):** CLA Table 9 + `ZX_CLA_W2_QID_DSCP_EN` automatically maps upstream GPON IPv4/IPv6 DSCP into 8 Strict-Priority hardware queues on `T-CONT 1` (`q0` CS1 → `q1` CS0 → `q6` EF → `q7` CS6/CS7), verified at **`892 Mbps` (`EF`) vs `78 Mbps` (`CS0`)** (~11:1 hardware preemption at ~0% CPU) for low-latency gaming/VoIP/DNS under saturated upload.
- **`sysupgrade` Config Preservation (`v2.7.2`+):** `platform.sh` appends `JFFS2_EOF` (`0xdeadc0de`) after SquashFS when piping to `mtd -j`, so normal `sysupgrade` (with "Keep settings") preserves `/etc/config`, Dropbear keys, and root password automatically.
- **Deferred Wi-Fi Startup (~60 s):** `mt7915e` is bound after early boot (`S95`) so SSH/LuCI always come up first. `11-mt76-caldata` automatically extracts `/wlan/caldata` (`196,608 B`) from `mtd8` (`wlan`) to `/lib/firmware/mediatek/mt7916_eeprom.bin`.
- **Chassis Port Mapping:** Physical **LAN1** → `wan` (`phy 0x0a`, factory WAN MAC from `/tagparam/paramtag` `+0x6e`), **LAN2 / LAN3 / LAN4** → `lan1 / lan2 / lan3` (`phy 0x0b..0x0d`, factory LAN MAC `+0x62`).
- **Firmware Packing & USB Fixes:** `pack_f6600p.py` passes `-m none` to `mkfs.jffs2` to prevent U-Boot LZO rejection, and DWC3 USB host quirks + `usb-net` / `dwc3-generic-plat` are enabled.
- **On-Die SoC Thermal Sensor:** `temp@94100034` (`zxic,tempsensor`) exposes live SoC temperature at `/sys/class/thermal/thermal_zone0/temp` alongside `mt7915_phy0`/`phy1` in `/sys/class/hwmon/`.

---

## Repository Layout
- [`port/`](port/) — OpenWrt `sanechips` board overlay:
  - [`port/dts/zx279128s-zte-f6600p.dts`](port/dts/zx279128s-zte-f6600p.dts) — Verified Device Tree (Ethernet PHYs, `GIC_SPI 38` IDM IRQ, `MT7916AN` PCIe, USB 3.0 `dwc3`, 14 LEDs, polled buttons, SPI-NAND layout, thermal sensor).
  - [`port/gpon/`](port/gpon/) — `f6600p-bob.c` (`GN25L95` BoB cal loader & DDM CLI) and `f6600p-omcid.c` (configurable ITU-T G.988 baseline OMCI daemon).
  - [`port/pack_f6600p.py`](port/pack_f6600p.py) — Standalone `0x168` slot-header packer & verifier (`360/360` byte-exact self-test against stock `kernel1`/`kernel2`, `-m none` JFFS2).
  - [`port/image/Makefile.f6600p`](port/image/Makefile.f6600p) — OpenWrt `target/linux/sanechips/image/Makefile` device stanza.
  - [`port/base-files/`](port/base-files/) — Calibration loader (`11-mt76-caldata`), factory MAC loader (`02_network`), LED triggers (`01_leds`), opt-in GPON config/init (`etc/config/gpon`, `etc/init.d/gpon`), native `sysupgrade` (`lib/upgrade/platform.sh`), and slot inspector (`x3060z-fwslot`).
- [`images/`](images/) — EXIF-stripped hardware PCB photos, labeled UART pinout, LuCI Status & `zxic_hw` screenshots.
- [`STAGE1_2_REPORT.md`](STAGE1_2_REPORT.md) — SPI-NAND partition inventory & Non-Secure U-Boot verification.
- [`PROJECT_FINDINGS_F6600P.md`](PROJECT_FINDINGS_F6600P.md) — Offline hardware, partition, GPIO/LED, and `0x168` slot-header reverse-engineering.
- [`BRINGUP_LOG_F6600P.md`](BRINGUP_LOG_F6600P.md) — UART pinout, stage-2 U-Boot disassembly, TFTP OACK auth root cause, and live bring-up log.
- [`COMMUNITY_RESEARCH_F6600P.md`](COMMUNITY_RESEARCH_F6600P.md) — Notes on post-2024 ZTE firmware, regional ISP context, and `ZX279128S` OpenWrt projects.

---

## Credits & Acknowledgments
- **Navid Ghahremani** & the **`sanechips` target (`pr-zte-zxhn-h3600`, mirrored at `Zlion-Y/openwrt-sanechips-mirror`)** — Linux 6.18 `ZX279128S` SoC bring-up (`zx279128s-eth`, `pcie-zx279128s`, `zx-qspi`, `L2C-310` IO-read lock, JFFS2 program-once).
- **`Zlion-Y/zte-e2631-openwrt`** — `ZX279128S` router conventions and deferred `mt7915e` Wi-Fi bring-up scripts.
- **OpenWrt & MediaTek `mt76` contributors** — OpenWrt build system, LuCI, and `mt7915e` Wi-Fi 6 driver.

## License
Licensed under **GPL-2.0-only**. Device Tree files are dual-licensed `GPL-2.0-only OR BSD-2-Clause`.
