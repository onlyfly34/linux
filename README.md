# linux

Kernel trees for the boards I work on: ATEN PDUs on Nuvoton NUC970/NUC977, and
MediaTek Filogic (MT7988) boards running Synology DSM. Each board family lives on
its own branches; this `main` branch only holds this README and the mirror sync job.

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
