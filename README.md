# linux

Kernels for ATEN PDUs (Nuvoton NUC970) and Synology DSM on MediaTek Filogic (MT7988).

```mermaid
%%{init: {"theme": "default"}}%%
flowchart LR
  classDef up fill:#f6f8fa,stroke:#8c959f,color:#1f2328
  classDef br fill:#ddf4ff,stroke:#0969da,stroke-width:2px,color:#1f2328
  classDef plan fill:#ffffff,stroke:#0969da,stroke-width:2px,stroke-dasharray:6 4,color:#1f2328
  KO(["kernel.org stable"]):::up
  v310(["v3.10.108"]):::up
  NV3(["Nuvoton BSP 3.10"]):::up
  n310["nuvoton-3.10"]:::br
  n310p["nuvoton-3.10-pdu"]:::br
  s54["linux-5.4.y"]:::br
  MTK54(["OpenWrt 21.02 + MTK feeds"]):::up
  f54["filogic-5.4"]:::plan
  s510["linux-5.10.y"]:::br
  v510(["v5.10.140"]):::up
  NV5(["Nuvoton BSP 5.10"]):::up
  n510["nuvoton-5.10"]:::br
  n510p["nuvoton-5.10-pdu"]:::br
  c510N["5.10-for-Nuvoton"]:::br
  f510["filogic-5.10<br/>ported from filogic-5.4"]:::plan
  c510F["5.10-for-filogic"]:::plan
  d510["5.10-for-dsm-on-filogic"]:::plan
  s612["linux-6.12.y"]:::br
  MTK612(["OpenWrt 25.12 + MTK feeds"]):::up
  f612["filogic-6.12"]:::br
  c612F["6.12-for-filogic"]:::plan
  d612["6.12-for-dsm-on-filogic"]:::plan
  s618["linux-6.18.y"]:::br
  OW618(["OpenWrt main<br/>no MTK feeds yet"]):::up
  c618N["6.18-for-Nuvoton"]:::br
  f618["filogic-6.18"]:::plan
  c618F["6.18-for-filogic"]:::plan
  d618["6.18-for-dsm-on-filogic"]:::plan

  KO --> v310
  v310 --> n310
  NV3 ==> n310
  n310 --> n310p
  KO ==> s54
  s54 --> f54
  MTK54 ==> f54
  KO ==> s510
  s510 --> v510
  v510 --> n510
  NV5 ==> n510
  n510 --> n510p
  s510 --> c510N
  n510 -.-> c510N
  s510 --> f510
  s510 --> c510F
  f510 -.-> c510F
  c510F --> d510
  KO ==> s612
  s612 --> f612
  MTK612 ==> f612
  s612 --> c612F
  f612 -.-> c612F
  c612F --> d612
  KO ==> s618
  s618 --> c618N
  s618 --> f618
  OW618 ==> f618
  s618 --> c618F
  f618 -.-> c618F
  c618F --> d618
```

Grey: upstream. Blue: branches in this repo (dashed = planned). Bold: imported from upstream. Arrow: based on. Dotted: changes ported from.

## Branches

| Branch | Based on | Adds |
|---|---|---|
| `linux-5.4.y` `linux-5.10.y` `linux-6.12.y` `linux-6.18.y` | kernel.org stable | Nothing. Mirrors |
| `nuvoton-3.10` | v3.10.108 | Nuvoton's NUC970 BSP, as published. Mirror |
| `nuvoton-3.10-pdu` | `nuvoton-3.10` | PE4102AJ: defconfig (cramfs root on SPI-NOR), 14-partition flash map, external watchdog feed |
| `nuvoton-5.10` | v5.10.140 | Nuvoton's NUC970 BSP for 5.10, as published. Mirror |
| `nuvoton-5.10-pdu` | `nuvoton-5.10` | PE4102AJ: device tree, defconfig, external watchdog feed |
| `5.10-for-Nuvoton` | `linux-5.10.y` (5.10.272) | Nuvoton's 5.10 BSP commits replayed as-is (not rewritten), the PE4102AJ board, fixes for newer stable and gcc. Kept as a bridge: 5.10 is EOL in 2026-12, the upstream-style work goes into `6.18-for-Nuvoton` |
| `6.18-for-Nuvoton` | `linux-6.18.y` (6.18.62) | NUC970 rewritten as upstream-style drivers (clk, irq, timer, UART, GPIO, SPI, EMAC, USB, RTC, crypto, DMA, watchdog), PE4102AJ device tree and defconfig. PE8108 next |
| `filogic-5.4` | `linux-5.4.y` | OpenWrt 21.02 generic and mediatek patches + mtk-openwrt-feeds 21.02, one commit per patch. Planned |
| `filogic-5.10` | `linux-5.10.y` | `filogic-5.4` forward-ported; MediaTek has no 5.10 release. Planned |
| `filogic-6.12` | `linux-6.12.y`, at the release OpenWrt 25.12 pins | OpenWrt 25.12 generic and mediatek patches + mtk-openwrt-feeds 25.12 (platform only, no Wi-Fi), one commit per patch. Generated |
| `filogic-6.18` | `linux-6.18.y` | OpenWrt main mediatek patches; mtk-openwrt-feeds has no 6.18 yet. Planned |
| `X-for-filogic` | `linux-X.y` | MT7988 support from `filogic-X`, cleaned up in upstream style. Planned |
| `X-for-dsm-on-filogic` | `X-for-filogic` | Synology DSM kernel interfaces, BPI-R4 Pro and MT7988 RFB boards. Planned |

## Upstream

| Name | URL |
|---|---|
| kernel.org stable | https://git.kernel.org/pub/scm/linux/kernel/git/stable/linux.git |
| Nuvoton BSP 3.10 | https://github.com/OpenNuvoton/NUC970_Linux_Kernel |
| Nuvoton BSP 5.10 | https://github.com/OpenNuvoton/NUC970-linux-5.10.y |
| OpenWrt | https://git.openwrt.org/openwrt/openwrt.git |
| MTK feeds | https://github.com/mediatek/mtk-openwrt-feeds |

## Rules

- **Mirrors** are fast-forwarded daily by [sync-upstream](.github/workflows/sync-upstream.yml) ([mirrors.conf](mirrors.conf)). Never commit on them.
- **Work branches** are rebased onto their base, tested on hardware, and pushed with `--force-with-lease`.
- **filogic-X** is regenerated from the patch sets, not rebased. [gen-filogic](.github/workflows/gen-filogic.yml) ([filogic.conf](filogic.conf)) checks daily and replaces the branch when the patches changed. Never commit on them.
- **Tags**: `<board>-r<N>`, same name in the buildroot repo. `pe4102aj-r1` = kernel `5156c2b` + buildroot `b6dcb13`. Every generated filogic-X is tagged `filogic-X-<date>`, compare two with `git diff <old tag> <new tag> -- <path>`.
- No vendor binaries, vendor OTA images or Synology `.pat` / `rd.bin` / `.itb`.
