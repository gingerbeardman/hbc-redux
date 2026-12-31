#include "asm.h"
// warm_go(dol): copy a DOL's sections (and clear its bss) from an uncached
// view of the image into MEM1, then jump to its entry. Registers only: the
// copy overwrites the stub's stack and buffers (from 0x80005000). Each
// section goes through the cache and is stored out line by line (dcbst also
// takes it past L2), as HBC's loader does; the instruction cache is then
// invalidated before the jump.

	.text
	.globl	warm_go
warm_go:
	li	r6,0			// section 0..17
1:	slwi	r7,r6,2
	lwzx	r8,r3,r7		// file offset
	addi	r9,r7,72
	lwzx	r9,r3,r9		// load address
	addi	r10,r7,144
	lwzx	r10,r3,r10		// size
	cmpwi	r10,0
	beq	3f
	add	r8,r8,r3
	mr	r12,r9
	addi	r10,r10,3
	srwi	r10,r10,2
	mtctr	r10
2:	lwz	r11,0(r8)
	stw	r11,0(r9)
	addi	r8,r8,4
	addi	r9,r9,4
	bdnz	2b
	bl	store_out
3:	addi	r6,r6,1
	cmpwi	r6,18
	blt	1b

	lwz	r9,216(r3)		// bss
	lwz	r10,220(r3)
	cmpwi	r10,0
	beq	5f
	mr	r12,r9
	addi	r10,r10,3
	srwi	r10,r10,2
	mtctr	r10
	li	r11,0
4:	stw	r11,0(r9)
	addi	r9,r9,4
	bdnz	4b
	bl	store_out

5:	mfspr	r5,1008			// HID0 |= ICFI: invalidate the instruction cache
	ori	r6,r5,0x0800
	mtspr	1008,r6
	isync
	mtspr	1008,r5
	isync
	lwz	r12,224(r3)		// entry
	li	r3,0
	li	r4,0
	mtctr	r12
	bctr

// dcbst each line of [r12, r9), then sync.
store_out:
	clrrwi	r12,r12,5
6:	dcbst	0,r12
	addi	r12,r12,32
	cmplw	r12,r9
	blt	6b
	sync
	blr

// stub.c and ios.c are built -Os, where GCC restores registers through these libgcc
// helpers (the 32-bit SVR4 ABI's _restgpr_N_x: r11 is the frame, restore
// rN..r31 and the link register, pop the frame, return). libgcc's copies
// bring an unwind table that would land on STUB_ADDR_MAGIC; the build fails
// at link time if either file ever needs another N.
	.globl	_restgpr_21_x, _restgpr_22_x, _restgpr_23_x
	.globl	_restgpr_24_x, _restgpr_25_x, _restgpr_26_x, _restgpr_27_x
	.globl	_restgpr_28_x, _restgpr_29_x, _restgpr_30_x, _restgpr_31_x
_restgpr_21_x:
	lwz	r21,-44(r11)
_restgpr_22_x:
	lwz	r22,-40(r11)
_restgpr_23_x:
	lwz	r23,-36(r11)
_restgpr_24_x:
	lwz	r24,-32(r11)
_restgpr_25_x:
	lwz	r25,-28(r11)
_restgpr_26_x:
	lwz	r26,-24(r11)
_restgpr_27_x:
	lwz	r27,-20(r11)
_restgpr_28_x:
	lwz	r28,-16(r11)
_restgpr_29_x:
	lwz	r29,-12(r11)
_restgpr_30_x:
	lwz	r30,-8(r11)
_restgpr_31_x:
	lwz	r31,-4(r11)
	lwz	r0,4(r11)
	mtlr	r0
	mr	r1,r11
	blr
