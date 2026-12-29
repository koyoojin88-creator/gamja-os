/* SPDX-License-Identifier: GPL-3.0-or-later */
/* 도는 자리는 boot.h 의 HOME, 스택은 STACK 부터 아래로 */
ENTRY(_start)
SECTIONS
{
	. = 0x4FF04000;
	.text : { *start.o(.text) *(.text*) }
	.rodata : { *(.rodata*) }
	.data : { *(.data*) . = ALIGN(32); }
	_data_end = .;
	.bss (NOLOAD) : { *(.bss*) *(COMMON) . = ALIGN(32); }
	_bss_end = .;
	ASSERT(_bss_end < 0x4FFE0000, "스택과 겹친다")
	ASSERT(_data_end - _start < 0x10000, "64KB 를 넘는다")
	/DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) *(.comment) *(.note*) }
}
