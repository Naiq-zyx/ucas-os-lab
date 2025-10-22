#include <asm/biosdef.h>

// os size location (os_size could be sectors [p1-task3] or bytes [p1-task4])
.equ os_size_loc, 0x502001fc
// task number location (short)
.equ task_num_loc, 0x502001fa
// task info array offset location (uint64_t byte offset in image)
.equ task_info_addr_loc, 0x502001f2

// kernel address (move kernel to here, and jmp here to start kernel)
.equ kernel, 0x50201000

// BIOS function entry (jump here to use BIOS APIs)
.equ bios_func_entry, 0x50150000

.text
.global main

main:
	// fence on all memory and I/O
	fence

	// [p1-task1] call BIOS to print string "It's bootblock!"
	li  a7, BIOS_PUTSTR
	la	a0, msg
	jal bios_func_entry

	// TODO: [p1-task2] call BIOS to read kernel in SD card

	li	a7, BIOS_SDREAD
	la	a0, kernel
	la	s0, os_size_loc
	lh	a1, 0(s0)
	li	a2, 1
	jal bios_func_entry
	// a0: mem_address
	// a1: num_of_blocks
	// a2: block_id

	// TODO: [p1-task4] load task-related arguments and pass them to kernel
	la  s1, task_num_loc
	lh  a3, 0(s1)             // a3 <- tasknum
	la  s2, task_info_addr_loc
	ld  a4, 0(s2)             // a4 <- task_info_offset in image (bytes)


	// TODO: [p1-task2] jump to kernel to start UCAS-OS
	jal kernel

	/************************************************************/
	/* Do not touch this comment. Reserved for future projects. */
	/************************************************************/
// while(1) --> stop here
stop:
	j stop
	nop

.data

msg: .string "It's Zhiqian's bootloader...\n\r"

