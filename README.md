# linux

Kernels for ATEN PDUs (Nuvoton NUC970) and Synology DSM on MediaTek Filogic (MT7988).

```mermaid
flowchart LR
  classDef ext fill:#f1f3f4,stroke:#5f6368,color:#202124
  classDef br fill:#e8f0fe,stroke:#1a73e8,color:#202124
  classDef plan fill:#e8f0fe,stroke:#1a73e8,color:#202124,stroke-dasharray:5 4

  KO(["kernel.org stable<br/>git.kernel.org/pub/scm/linux/kernel/git/stable/linux.git"]):::ext

  %% 3.10
  KO --> v310(["v3.10.108"]):::ext --> n310["nuvoton-3.10"]:::br --> n310p["nuvoton-3.10-pdu"]:::br
  NV3(["OpenNuvoton BSP<br/>github.com/OpenNuvoton/NUC970_Linux_Kernel"]):::ext ==> n310

  %% 5.4
  KO ==> s54["linux-5.4.y"]:::br --> f54["filogic-5.4"]:::plan
  MTK54(["MediaTek SDK, OpenWrt 21.02<br/>github.com/mediatek/mtk-openwrt-feeds<br/>git.openwrt.org/openwrt/openwrt.git"]):::ext ==> f54

  %% 5.10
  KO --> v510(["v5.10.140"]):::ext --> n510["nuvoton-5.10"]:::br --> n510p["nuvoton-5.10-pdu"]:::br
  NV5(["OpenNuvoton BSP<br/>github.com/OpenNuvoton/NUC970-linux-5.10.y"]):::ext ==> n510
  KO ==> s510["linux-5.10.y"]:::br
  s510 --> c510N["5.10-for-Nuvoton"]:::br
  n510 -.-> c510N
  s510 --> f510["filogic-5.10"]:::plan
  f54 -.-> f510
  s510 --> c510F["5.10-for-filogic"]:::plan --> d510["5.10-for-dsm-on-filogic"]:::plan
  f510 -.-> c510F

  %% 6.12
  KO ==> s612["linux-6.12.y"]:::br --> f612["filogic-6.12"]:::plan
  MTK612(["MediaTek SDK, OpenWrt 25.12<br/>github.com/mediatek/mtk-openwrt-feeds<br/>git.openwrt.org/openwrt/openwrt.git"]):::ext ==> f612
  s612 --> c612F["6.12-for-filogic"]:::plan --> d612["6.12-for-dsm-on-filogic"]:::plan
  f612 -.-> c612F

  %% 6.18
  KO ==> s618["linux-6.18.y"]:::br
  s618 --> c618N["6.18-for-Nuvoton"]:::br
  s618 --> f618["filogic-6.18"]:::plan
  MTK618(["MediaTek SDK, next OpenWrt<br/>github.com/mediatek/mtk-openwrt-feeds<br/>git.openwrt.org/openwrt/openwrt.git"]):::ext ==> f618
  s618 --> c618F["6.18-for-filogic"]:::plan --> d618["6.18-for-dsm-on-filogic"]:::plan
  f618 -.-> c618F
```

Grey: upstream. Blue: branches in this repo (dashed = planned). Bold: imported from upstream. Arrow: based on. Dotted: changes ported from.

- **Mirrors** (`linux-*.y`, `nuvoton-3.10`, `nuvoton-5.10`) are fast-forwarded daily by [sync-upstream](.github/workflows/sync-upstream.yml) ([mirrors.conf](mirrors.conf)). Never commit on them.
- **Work branches** are rebased onto their base, tested on hardware, and pushed with `--force-with-lease`.
- **filogic-X** is `linux-X.y` plus MediaTek's patches (OpenWrt + mtk-openwrt-feeds), regenerated rather than rebased.
- **Tags**: `<board>-r<N>`, same name in the buildroot repo. `pe4102aj-r1` = kernel `5156c2b` + buildroot `b6dcb13`.
- No vendor binaries, vendor OTA images or Synology `.pat` / `rd.bin` / `.itb`.
