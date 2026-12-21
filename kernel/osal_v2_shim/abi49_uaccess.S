/* SPDX-License-Identifier: GPL-2.0 */
/*
 * hi49___get_user_1 -- __get_user_1 for the hi3516cv200 4.9 blobs on a
 * kernel with CONFIG_CPU_SW_DOMAIN_PAN.
 *
 * The SDK's 4.9 kernel had software PAN off, so the blobs' inlined
 * get_user() calls __get_user_1 without opening user access first; on a PAN
 * kernel its TUSER(ldrb) then takes a domain fault. Same register contract
 * as the real one (r0 = pointer in, error out; r1 = limit in; r2 = value
 * out), and like 4.9's caller expects, nothing but lr and the flags changes.
 * See abi49.c for the rest of the 4.9 bridge.
 */
#include <linux/version.h>
#include <linux/linkage.h>
#include <linux/export.h>
#include <asm/assembler.h>
#include <asm/domain.h>

#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 0, 0)
ENTRY(hi49___get_user_1)
#ifdef CONFIG_CPU_SW_DOMAIN_PAN
	stmfd	sp!, {r3, ip, lr}
	mrc	p15, 0, ip, c3, c0, 0		@ save DACR
	bic	r3, ip, #domain_mask(DOMAIN_USER)
	orr	r3, r3, #domain_val(DOMAIN_USER, DOMAIN_CLIENT)
	mcr	p15, 0, r3, c3, c0, 0		@ user access on
	instr_sync
	bl	__get_user_1
	mcr	p15, 0, ip, c3, c0, 0		@ restore DACR
	instr_sync
	ldmfd	sp!, {r3, ip, pc}
#else
	b	__get_user_1
#endif
ENDPROC(hi49___get_user_1)
EXPORT_SYMBOL(hi49___get_user_1)
#endif
