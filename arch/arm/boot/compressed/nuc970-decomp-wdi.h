/* SPDX-License-Identifier: GPL-2.0 */
/*
 * ATEN PDUs (Nuvoton NUC970/NUC977): feed the external watchdog while the
 * zImage decompresses.
 *
 * An off-SoC watchdog resets the board unless its WDI input toggles within
 * about 3 s (PE4102: PB12, legacy GPIO 44; PE8108: PI15, legacy GPIO 271;
 * set by CONFIG_NUC970_DECOMP_WDI_GPIO). U-Boot feeds it until it jumps to
 * the zImage and the kernel resumes from an early_initcall
 * (arch/arm/mach-nuc970), but an LZMA/XZ decompression in between takes
 * longer than that.
 *
 * decompress_progress() is called once per input byte by the range decoders;
 * toggle the pin every 1 KiB. U-Boot leaves it as a GPIO output with the
 * GPIO clock on, so only DATAOUT is touched. The decompressor maps I/O 1:1
 * (uncached) and may not use writable static data, hence the physical
 * address and the position-based divider.
 */
#ifndef NUC970_DECOMP_WDI_H
#define NUC970_DECOMP_WDI_H

#define NUC970_WDI_NR		CONFIG_NUC970_DECOMP_WDI_GPIO
/* GPIO base 0xb8003000, ports A..J 0x40 apart, DATAOUT at +0x04 */
#define NUC970_WDI_DATAOUT	(0xb8003004u + (NUC970_WDI_NR / 32) * 0x40u)
#define NUC970_WDI_BIT		(1u << (NUC970_WDI_NR % 32))

#define decompress_progress(pos)					\
	do {								\
		if (((unsigned long)(pos) & 0x3ff) == 0)		\
			*(volatile unsigned int *)NUC970_WDI_DATAOUT ^=	\
				NUC970_WDI_BIT;				\
	} while (0)

#endif /* NUC970_DECOMP_WDI_H */
