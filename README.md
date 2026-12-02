# linux

Kernel trees for the boards I work on: ATEN PDUs on Nuvoton NUC970/NUC977, and
MediaTek Filogic (MT7988) boards running Synology DSM. Each board family lives on
its own branches; this `main` branch only holds this README and the mirror sync job.

## Where each branch comes from

Thick arrow: mirror, fast-forwarded daily by the sync job. Thin arrow: the branch
is based on (rebased onto) that branch. Dotted arrow: changes are taken from there
and rewritten in upstream style; it is not a git parent. Dashed box: planned.

### Nuvoton NUC970 (ATEN PDUs)

```mermaid
flowchart LR
  classDef src fill:#f1f3f4,stroke:#5f6368,color:#202124
  classDef mirror fill:#e8f0fe,stroke:#1a73e8,color:#202124
  classDef work fill:#e6f4ea,stroke:#188038,color:#202124
  classDef vendorP fill:#fef7e0,stroke:#e37400,color:#202124,stroke-dasharray:5 4
  classDef workP fill:#e6f4ea,stroke:#188038,color:#202124,stroke-dasharray:5 4

  NV(["OpenNuvoton"]):::src
  KO(["kernel.org stable"]):::src

  NV ==> n310["nuvoton-3.10"]:::mirror --> n310p["nuvoton-3.10-pdu<br/>PE4102AJ, PE8108"]:::work
  NV ==> n510["nuvoton-5.10"]:::mirror --> n510p["nuvoton-5.10-pdu<br/>PE4102AJ"]:::work

  KO ==> s510["linux-5.10.y"]:::mirror --> c510["5.10-for-Nuvoton<br/>PE4102AJ"]:::work
  KO ==> s618["linux-6.18.y"]:::mirror --> c618["6.18-for-Nuvoton<br/>PE4102AJ, PE8108"]:::work
  n510 -. changes .-> c510
```

### MediaTek Filogic (MT7988, Synology DSM)

`filogic-X` = `linux-X.y` + MediaTek's patch sets (OpenWrt generic and mediatek
patches + mtk-openwrt-feeds). `filogic-5.10` has no MediaTek release and is
ported from `filogic-5.4`.

```mermaid
flowchart LR
  classDef src fill:#f1f3f4,stroke:#5f6368,color:#202124
  classDef mirror fill:#e8f0fe,stroke:#1a73e8,color:#202124
  classDef work fill:#e6f4ea,stroke:#188038,color:#202124
  classDef vendorP fill:#fef7e0,stroke:#e37400,color:#202124,stroke-dasharray:5 4
  classDef workP fill:#e6f4ea,stroke:#188038,color:#202124,stroke-dasharray:5 4

  KO(["kernel.org stable"]):::src

  KO ==> s54["linux-5.4.y"]:::mirror --> f54["filogic-5.4"]:::vendorP
  KO ==> s510["linux-5.10.y"]:::mirror
  KO ==> s612["linux-6.12.y"]:::mirror
  KO ==> s618["linux-6.18.y"]:::mirror

  s510 --> f510["filogic-5.10"]:::vendorP
  s510 --> c510["5.10-for-filogic"]:::workP --> d510["5.10-for-dsm-on-filogic"]:::workP
  f510 -. changes .-> c510
  f54 -. ported .-> f510

  s612 --> f612["filogic-6.12"]:::vendorP
  s612 --> c612["6.12-for-filogic"]:::workP --> d612["6.12-for-dsm-on-filogic"]:::workP
  f612 -. changes .-> c612

  s618 --> f618["filogic-6.18"]:::vendorP
  s618 --> c618["6.18-for-filogic"]:::workP --> d618["6.18-for-dsm-on-filogic"]:::workP
  f618 -. changes .-> c618
```

## Branch layers

| Layer | What it is | Branches |
|---|---|---|
| 1. Stable mirrors | kernel.org stable, untouched | `linux-5.4.y` `linux-5.10.y` `linux-6.12.y` `linux-6.18.y` |
| 2. Vendor kernels | The SoC vendor's kernel as the vendor ships it | `nuvoton-3.10` `nuvoton-5.10` (OpenNuvoton mirrors); `filogic-5.4` `filogic-6.12` `filogic-5.10` `filogic-6.18` (planned) |
| 2+. Boards on the vendor kernel | First bring-up of our boards on the vendor SDK | `nuvoton-3.10-pdu` `nuvoton-5.10-pdu` |
| 3. Clean trees | Stable base + vendor changes rewritten in upstream style + our boards | `5.10-for-Nuvoton` `6.18-for-Nuvoton`; `5.10-for-filogic` `6.12-for-filogic` `6.18-for-filogic` (planned) |
| 4. Products on a clean tree | Larger feature sets on top of layer 3 | `5.10-for-dsm-on-filogic` `6.12-for-dsm-on-filogic` `6.18-for-dsm-on-filogic` (planned) |

### Branches today

| Branch | Base | Boards |
|---|---|---|
| `nuvoton-3.10` | OpenNuvoton/NUC970_Linux_Kernel `master` (3.10.108) | mirror |
| `nuvoton-5.10` | OpenNuvoton/NUC970-linux-5.10.y `master` (5.10.140) | mirror |
| `nuvoton-3.10-pdu` | `nuvoton-3.10` | PE4102AJ; PE8108 next |
| `nuvoton-5.10-pdu` | `nuvoton-5.10` | PE4102AJ |
| `5.10-for-Nuvoton` | `linux-5.10.y` (5.10.272) + Nuvoton BSP replayed on top | PE4102AJ |
| `6.18-for-Nuvoton` | `linux-6.18.y` (6.18.62) + own NUC970 port | PE4102AJ; PE8108 next |

The `filogic-*` vendor branches are not plain mirrors: MediaTek publishes no kernel
git tree, only patch sets (mtk-openwrt-feeds on top of OpenWrt). They are assembled
as `linux-X.y` + OpenWrt generic patches + OpenWrt mediatek patches + feeds patches,
one commit per patch, with the source commit ids recorded. To follow upstream they
are regenerated, not rebased.

## Rules

- **Mirrors** (layer 1 and the Nuvoton mirrors) are fast-forwarded daily by
  [`sync-upstream.yml`](.github/workflows/sync-upstream.yml), listed in
  [`mirrors.conf`](mirrors.conf). Nobody commits on them. If upstream rewrites
  history the job fails and mails me; it never force-pushes.
- **Work branches** (layers 2+, 3, 4) follow their base by rebase, tested on the
  board, then pushed with `--force-with-lease`. The job's summary page lists how far
  each one is behind ([`report.conf`](report.conf)).
- **Tags**: every version that is flashed or released gets `<board>-r<N>`, with the
  matching rootfs tag of the same name in the buildroot repo. `pe4102aj-r1` = kernel
  `5156c2b` + buildroot `b6dcb13`.
- **Not committed**: vendor closed binaries, vendor OTA images, and Synology objects
  under its EULA (`.pat`, `rd.bin`, `.itb` built from them).
- Commits: `Sky Huang <onlyfly34@gmail.com>` with `Signed-off-by`.

## Adding a mirror

Add a line to `mirrors.conf`. For a large history give a base tag whose commit is
already in this repository (for example `v6.12`); the first run then downloads only
the commits after it. Run the workflow from the Actions tab or wait for the nightly run.
