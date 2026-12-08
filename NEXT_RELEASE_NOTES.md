# Pending Changes for Next Release (`v2.2.1` / `v2.3.0`)

## USB Host & Tethering / USB-Ethernet Fixes (`ZTE ZXHN F6600P`)

- **Include `kmod-usb-dwc3-generic-plat` in `DEVICE_PACKAGES` (`port/image/Makefile.f6600p`):**
  - `dwc3-generic-plat.ko` is packaged separately from `kmod-usb-dwc3` in OpenWrt and is required for `zte,zx279128s-dwc3` (`0x09100000`) to probe at boot.
- **Fix DWC3 2.80a xHCI Command Ring Hang (`port/dts/zx279128s-zte-f6600p.dts`):**
  - Added `snps,usb2-lpm-disable`, `snps,dis_u2_susphy_quirk`, `snps,dis_u3_susphy_quirk`, and `snps,dis_enblslpm_quirk` to `&usb`.
  - Prevents `Timeout while waiting for configure endpoint command` / `Abort failed to stop command ring: -110` (`HC died`) when USB 2.0 devices (e.g. Android phones switching into RNDIS tethering, USB-to-Ethernet adapters) trigger USB2 LPM or PHY suspend.
- **Built-in USB Networking / Tethering Drivers (`port/image/Makefile.f6600p`):**
  - Added `kmod-usb-net`, `kmod-usb-net-cdc-ether`, `kmod-usb-net-rndis`, and `kmod-usb-net-cdc-ncm` for out-of-the-box Android USB tethering, 4G/5G USB dongles, and CDC USB-to-Ethernet adapters.
