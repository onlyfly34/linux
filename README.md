# linux

Kernels for ATEN PDUs (Nuvoton NUC970) and Synology DSM on MediaTek Filogic (MT7988).

```mermaid
flowchart LR
  classDef src fill:#f1f3f4,stroke:#5f6368,color:#202124
  classDef mirror fill:#e8f0fe,stroke:#1a73e8,color:#202124
  classDef work fill:#e6f4ea,stroke:#188038,color:#202124
  classDef plan fill:#fef7e0,stroke:#e37400,color:#202124,stroke-dasharray:5 4

  NV(["OpenNuvoton"]):::src
  KO(["kernel.org stable"]):::src
  NV ==> n310["nuvoton-3.10"]:::mirror
  NV ==> n510["nuvoton-5.10"]:::mirror
  KO ==> s54["linux-5.4.y"]:::mirror
  KO ==> s510["linux-5.10.y"]:::mirror
  KO ==> s612["linux-6.12.y"]:::mirror
  KO ==> s618["linux-6.18.y"]:::mirror

  subgraph PDU ["for Nuvoton NUC970 (ATEN PDUs)"]
    n310p["nuvoton-3.10-pdu"]:::work
    n510p["nuvoton-5.10-pdu"]:::work
    c510N["5.10-for-Nuvoton"]:::work
    c618N["6.18-for-Nuvoton"]:::work
  end
  n310 --> n310p
  n510 --> n510p
  s510 --> c510N
  s618 --> c618N
  n510 -.-> c510N

  subgraph DSM ["for Synology DSM on Filogic"]
    f54["filogic-5.4"]:::plan
    f510["filogic-5.10"]:::plan
    f612["filogic-6.12"]:::plan
    f618["filogic-6.18"]:::plan
    c510F["5.10-for-filogic"]:::plan --> d510["5.10-for-dsm-on-filogic"]:::plan
    c612F["6.12-for-filogic"]:::plan --> d612["6.12-for-dsm-on-filogic"]:::plan
    c618F["6.18-for-filogic"]:::plan --> d618["6.18-for-dsm-on-filogic"]:::plan
    f54 -.-> f510
    f510 -.-> c510F
    f612 -.-> c612F
    f618 -.-> c618F
  end
  s54 --> f54
  s510 --> f510
  s612 --> f612
  s618 --> f618
  s510 --> c510F
  s612 --> c612F
  s618 --> c618F

  style PDU fill:none,stroke:#188038,stroke-width:2px
  style DSM fill:none,stroke:#e37400,stroke-width:2px
```

Bold: daily mirror. Arrow: based on. Dotted: changes ported from. Dashed: planned.

- **Mirrors** (blue) are fast-forwarded daily by [sync-upstream](.github/workflows/sync-upstream.yml) ([mirrors.conf](mirrors.conf)). Never commit on them.
- **Work branches** are rebased onto their base, tested on hardware, and pushed with `--force-with-lease`.
- **filogic-X** is `linux-X.y` plus MediaTek's patches (OpenWrt + mtk-openwrt-feeds), regenerated rather than rebased.
- **Tags**: `<board>-r<N>`, same name in the buildroot repo. `pe4102aj-r1` = kernel `5156c2b` + buildroot `b6dcb13`.
- No vendor binaries, vendor OTA images or Synology `.pat` / `rd.bin` / `.itb`.
