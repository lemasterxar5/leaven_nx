// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// newlib asks whether these are there before it calls them, and the plugin
// has none: null, always. Left for SaltyNX's loader to look for, each one is
// two lines of its log, ten calls to the card, in every game's start. Hidden,
// the linker itself leaves them null. (A --defsym to zero does not: in a
// plugin it becomes the address it is loaded at.) Checked in the finished
// plugin by cmake/CheckPluginElf.cmake.

.macro none name
    .weak \name
    .hidden \name
    .xword \name
.endm

// Nobody refers to this section: only what it says of the names stays.
.section .rodata.lsfg_no_syscalls, "a", %progbits
.balign 8
none __syscall_cond_broadcast
none __syscall_cond_wait
none __syscall_exit
none __syscall_getreent
none __syscall_lock_acquire
none __syscall_lock_acquire_recursive
none __syscall_lock_release
none __syscall_lock_release_recursive
none __syscall_tls_create
none __syscall_tls_delete
none __syscall_tls_get
none __syscall_tls_set
