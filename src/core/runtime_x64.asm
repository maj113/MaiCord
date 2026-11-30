; First-party x64 compiler support for the Windows images. It runs only after the processor check (Haswell: AVX2,
; BMI1; tools/check_processor_entry.py proves that nothing calls it before). Every vector instruction is VEX-encoded
; and every 256-bit path ends with vzeroupper, so each entry returns with the upper halves of the YMM registers as
; it found them and a caller needs no vzeroupper before the call. The size dispatch falls through to the sizes the
; client uses most (tools/perf probe: most copies are 0 to 32 bytes, most fills 8 to 16, most compares 33).

OPTION CASEMAP:NONE

PUBLIC _fltused
_fltused EQU 0

_TEXT SEGMENT

; Up to 192 bytes memmove loads everything before it stores, so memcpy and memmove share one overlap-safe body
; that reads only the caller's range.
PUBLIC memcpy
PUBLIC memmove
memcpy LABEL NEAR
memmove PROC
    mov rax, rcx
    cmp r8, 192
    ja move_above_192
    cmp r8, 64
    ja move_65_to_192
    cmp r8, 16
    ja move_17_to_64
move_up_to_16:
    cmp r8d, 8
    jae move_8_to_16
    cmp r8d, 4
    jae move_4_to_7
    cmp r8d, 1
    ja move_2_to_3
    jb move_done
    movzx r9d, BYTE PTR [rdx]
    mov BYTE PTR [rcx], r9b
move_done:
    ret
move_2_to_3:
    movzx r9d, WORD PTR [rdx]
    movzx r10d, BYTE PTR [rdx+r8-1]
    mov WORD PTR [rcx], r9w
    mov BYTE PTR [rcx+r8-1], r10b
    ret
move_4_to_7:
    mov r9d, DWORD PTR [rdx]
    mov r10d, DWORD PTR [rdx+r8-4]
    mov DWORD PTR [rcx], r9d
    mov DWORD PTR [rcx+r8-4], r10d
    ret
move_8_to_16:
    mov r9, QWORD PTR [rdx]
    mov r10, QWORD PTR [rdx+r8-8]
    mov QWORD PTR [rcx], r9
    mov QWORD PTR [rcx+r8-8], r10
    ret
move_17_to_64:
    cmp r8, 32
    ja move_33_to_64
move_17_to_32:
    vmovdqu xmm0, XMMWORD PTR [rdx]
    vmovdqu xmm1, XMMWORD PTR [rdx+r8-16]
    vmovdqu XMMWORD PTR [rcx], xmm0
    vmovdqu XMMWORD PTR [rcx+r8-16], xmm1
    ret
move_33_to_64:
    vmovdqu ymm0, YMMWORD PTR [rdx]
    vmovdqu ymm1, YMMWORD PTR [rdx+r8-32]
    vmovdqu YMMWORD PTR [rcx], ymm0
    vmovdqu YMMWORD PTR [rcx+r8-32], ymm1
    vzeroupper
    ret
move_65_to_192:
    cmp r8, 128
    ja move_129_to_192
move_65_to_128:
    vmovdqu ymm0, YMMWORD PTR [rdx]
    vmovdqu ymm1, YMMWORD PTR [rdx+32]
    vmovdqu ymm2, YMMWORD PTR [rdx+r8-64]
    vmovdqu ymm3, YMMWORD PTR [rdx+r8-32]
    vmovdqu YMMWORD PTR [rcx], ymm0
    vmovdqu YMMWORD PTR [rcx+32], ymm1
    vmovdqu YMMWORD PTR [rcx+r8-64], ymm2
    vmovdqu YMMWORD PTR [rcx+r8-32], ymm3
    vzeroupper
    ret
move_129_to_192:
    vmovdqu ymm0, YMMWORD PTR [rdx]
    vmovdqu ymm1, YMMWORD PTR [rdx+32]
    vmovdqu ymm2, YMMWORD PTR [rdx+64]
    vmovdqu ymm3, YMMWORD PTR [rdx+96]
    vmovdqu ymm4, YMMWORD PTR [rdx+r8-64]
    vmovdqu ymm5, YMMWORD PTR [rdx+r8-32]
    vmovdqu YMMWORD PTR [rcx], ymm0
    vmovdqu YMMWORD PTR [rcx+32], ymm1
    vmovdqu YMMWORD PTR [rcx+64], ymm2
    vmovdqu YMMWORD PTR [rcx+96], ymm3
    vmovdqu YMMWORD PTR [rcx+r8-64], ymm4
    vmovdqu YMMWORD PTR [rcx+r8-32], ymm5
    vzeroupper
    ret

    ; More than 192 bytes: blocks of 192 away from the source's unread bytes, then the rest (1 to 192 bytes) as
    ; above. A destination below the source, or past its end, is copied upward.
move_above_192:
    mov r9, rcx
    sub r9, rdx
    cmp r9, r8
    jb move_backward
    ; The blocks are stored 32-byte aligned. The unaligned head goes first unless the source starts fewer than 32
    ; bytes above the destination, where that store would overwrite source bytes not yet read.
    mov r9, rcx
    neg r9
    and r9d, 31
    jz move_forward
    mov r10, rdx
    sub r10, rcx
    cmp r10, 32
    jb move_forward
    vmovdqu ymm0, YMMWORD PTR [rdx]
    vmovdqu YMMWORD PTR [rcx], ymm0
    add rcx, r9
    add rdx, r9
    sub r8, r9
    cmp r8, 192
    jbe move_rest
move_forward:
    vmovdqu ymm0, YMMWORD PTR [rdx]
    vmovdqu ymm1, YMMWORD PTR [rdx+32]
    vmovdqu ymm2, YMMWORD PTR [rdx+64]
    vmovdqu ymm3, YMMWORD PTR [rdx+96]
    vmovdqu ymm4, YMMWORD PTR [rdx+128]
    vmovdqu ymm5, YMMWORD PTR [rdx+160]
    vmovdqu YMMWORD PTR [rcx], ymm0
    vmovdqu YMMWORD PTR [rcx+32], ymm1
    vmovdqu YMMWORD PTR [rcx+64], ymm2
    vmovdqu YMMWORD PTR [rcx+96], ymm3
    vmovdqu YMMWORD PTR [rcx+128], ymm4
    vmovdqu YMMWORD PTR [rcx+160], ymm5
    add rcx, 192
    add rdx, 192
    sub r8, 192
    cmp r8, 192
    ja move_forward
    jmp move_rest
    ; The destination overlaps the source from above: the same downward from the end.
move_backward:
    add rcx, r8
    add rdx, r8
move_backward_block:
    sub rcx, 192
    sub rdx, 192
    vmovdqu ymm0, YMMWORD PTR [rdx]
    vmovdqu ymm1, YMMWORD PTR [rdx+32]
    vmovdqu ymm2, YMMWORD PTR [rdx+64]
    vmovdqu ymm3, YMMWORD PTR [rdx+96]
    vmovdqu ymm4, YMMWORD PTR [rdx+128]
    vmovdqu ymm5, YMMWORD PTR [rdx+160]
    vmovdqu YMMWORD PTR [rcx], ymm0
    vmovdqu YMMWORD PTR [rcx+32], ymm1
    vmovdqu YMMWORD PTR [rcx+64], ymm2
    vmovdqu YMMWORD PTR [rcx+96], ymm3
    vmovdqu YMMWORD PTR [rcx+128], ymm4
    vmovdqu YMMWORD PTR [rcx+160], ymm5
    sub r8, 192
    cmp r8, 192
    ja move_backward_block
    sub rcx, r8
    sub rdx, r8
    ; The rest jumps straight to its size's copy, past the branches of the entry.
move_rest:
    cmp r8, 128
    ja move_129_to_192
    cmp r8, 64
    ja move_65_to_128
    cmp r8, 32
    ja move_33_to_64
    vzeroupper
    cmp r8, 16
    ja move_17_to_32
    jmp move_up_to_16
memmove ENDP

PUBLIC memset
memset PROC
    mov rax, rcx
    cmp r8, 8
    jae set_above_7
    cmp r8d, 4
    ja set_5_to_7
    test r8d, r8d
    jz set_done
    ; 1 to 4 bytes: the bytes at 0, (count - 1) / 2, count / 2 and count - 1.
    lea r9d, [r8-1]
    mov BYTE PTR [rcx], dl
    mov BYTE PTR [rcx+r8-1], dl
    shr r9d, 1
    shr r8d, 1
    mov BYTE PTR [rcx+r9], dl
    mov BYTE PTR [rcx+r8], dl
set_done:
    ret
set_5_to_7:
    movzx edx, dl
    imul edx, edx, 01010101h
    mov DWORD PTR [rcx], edx
    mov DWORD PTR [rcx+r8-4], edx
    ret
set_above_7:
    cmp r8, 16
    ja set_above_16
    movzx edx, dl
    mov r9, 0101010101010101h
    imul rdx, r9
    mov QWORD PTR [rcx], rdx
    mov QWORD PTR [rcx+r8-8], rdx
    ret
    ; Above 16 bytes the vector paths broadcast the low byte of EDX; they need no splat in a general register.
set_above_16:
    vmovd xmm0, edx
    cmp r8, 32
    ja set_above_32
    vpbroadcastb xmm0, xmm0
    vmovdqu XMMWORD PTR [rcx], xmm0
    vmovdqu XMMWORD PTR [rcx+r8-16], xmm0
    ret
set_above_32:
    vpbroadcastb ymm0, xmm0
    vmovdqu YMMWORD PTR [rcx], ymm0
    cmp r8, 64
    ja set_above_64
    vmovdqu YMMWORD PTR [rcx+r8-32], ymm0
    vzeroupper
    ret
set_above_64:
    vmovdqu YMMWORD PTR [rcx+32], ymm0
    cmp r8, 128
    ja set_above_128
    vmovdqu YMMWORD PTR [rcx+r8-64], ymm0
    vmovdqu YMMWORD PTR [rcx+r8-32], ymm0
    vzeroupper
    ret
    ; More than 128 bytes (the first 64 are stored): 32-byte aligned blocks of 192 from the last 32-byte boundary
    ; within the first 64 bytes, then 32-byte stores up to the last 32 bytes (from R11), then those.
set_above_128:
    lea r10, [rcx+64]
    and r10, -32
    lea r11, [rcx+r8-32]
    lea r9, [rcx+r8-192]
    cmp r10, r9
    ja set_tail
set_block:
    vmovdqu YMMWORD PTR [r10], ymm0
    vmovdqu YMMWORD PTR [r10+32], ymm0
    vmovdqu YMMWORD PTR [r10+64], ymm0
    vmovdqu YMMWORD PTR [r10+96], ymm0
    vmovdqu YMMWORD PTR [r10+128], ymm0
    vmovdqu YMMWORD PTR [r10+160], ymm0
    add r10, 192
    cmp r10, r9
    jbe set_block
set_tail:
    cmp r10, r11
    jae set_last
set_step:
    vmovdqu YMMWORD PTR [r10], ymm0
    add r10, 32
    cmp r10, r11
    jb set_step
set_last:
    vmovdqu YMMWORD PTR [r11], ymm0
    vzeroupper
    ret
memset ENDP

; LLVM merges chains of equality comparisons into memcmp calls and keeps some of them as calls when optimizing for
; size (the client's most frequent: 33 bytes).
PUBLIC memcmp
memcmp PROC
    sub rdx, rcx
    cmp r8, 8
    jb compare_short
    mov rax, QWORD PTR [rcx]
    xor rax, QWORD PTR [rcx+rdx]
    jnz compare_word_differs
    cmp r8, 16
    jae compare_above_15
    ; 8 to 15 bytes: the last word overlaps the first.
    lea rcx, [rcx+r8-8]
    mov rax, QWORD PTR [rcx]
    xor rax, QWORD PTR [rcx+rdx]
    jnz compare_word_differs
    ret
compare_above_15:
    add rcx, 8
    mov rax, QWORD PTR [rcx]
    xor rax, QWORD PTR [rcx+rdx]
    jnz compare_word_differs
    cmp r8, 32
    jae compare_long
    ; 16 to 31 bytes: the words at count - 16 and count - 8, overlapping the first two.
    lea rcx, [rcx+r8-24]
    mov rax, QWORD PTR [rcx]
    xor rax, QWORD PTR [rcx+rdx]
    jnz compare_word_differs
    add rcx, 8
    mov rax, QWORD PTR [rcx]
    xor rax, QWORD PTR [rcx+rdx]
    jnz compare_word_differs
    ret
compare_short:
    cmp r8, 4
    jb compare_tail
    mov eax, DWORD PTR [rcx]
    xor eax, DWORD PTR [rcx+rdx]
    jnz compare_word_differs
    lea rcx, [rcx+r8-4]
    mov eax, DWORD PTR [rcx]
    xor eax, DWORD PTR [rcx+rdx]
    jnz compare_word_differs
    ret
compare_tail:
    test r8, r8
    jz compare_equal
compare_bytes:
    movzx eax, BYTE PTR [rcx]
    movzx r9d, BYTE PTR [rcx+rdx]
    sub eax, r9d
    jnz compare_done
    inc rcx
    dec r8
    jnz compare_bytes
compare_equal:
    xor eax, eax
compare_done:
    ret
    ; 32 bytes or more, the first 16 equal: the third word, then blocks of 16, the last one overlapping the one
    ; before it.
compare_long:
    add rcx, 8
    mov rax, QWORD PTR [rcx]
    xor rax, QWORD PTR [rcx+rdx]
    jnz compare_word_differs
    lea r9, [rcx+r8-32]
    add rcx, 8
    cmp rcx, r9
    jae compare_last_block
compare_block:
    vmovdqu xmm0, XMMWORD PTR [rcx]
    vpcmpeqb xmm0, xmm0, XMMWORD PTR [rcx+rdx]
    vpmovmskb eax, xmm0
    xor eax, 0FFFFh
    jnz compare_block_differs
    add rcx, 16
    cmp rcx, r9
    jb compare_block
compare_last_block:
    mov rcx, r9
    vmovdqu xmm0, XMMWORD PTR [rcx]
    vpcmpeqb xmm0, xmm0, XMMWORD PTR [rcx+rdx]
    vpmovmskb eax, xmm0
    xor eax, 0FFFFh
    jnz compare_block_differs
    ret
compare_block_differs:
    tzcnt eax, eax
    jmp compare_byte_at
compare_word_differs:
    ; The lowest set bit of the XOR is in the first differing byte.
    tzcnt rax, rax
    shr eax, 3
compare_byte_at:
    add rcx, rax
    movzx eax, BYTE PTR [rcx]
    movzx ecx, BYTE PTR [rcx+rdx]
    sub eax, ecx
    ret
memcmp ENDP

; Touches each stack page of a frame the compiler is about to allocate, from the top down, so the stack's guard page
; commits them in order. Entry: RAX = the frame's size. Every register but the flags is preserved (LLVM's contract:
; X86FrameLowering::emitStackProbeCall); the caller then subtracts RAX from RSP itself.
PUBLIC __chkstk
__chkstk PROC
    push rcx
    lea rcx, [rsp+16]
    sub rcx, rax
    sub rax, 1000h
    jbe probe_last
probe_page:
    test BYTE PTR [rcx+rax], 0
    sub rax, 1000h
    ja probe_page
probe_last:
    test BYTE PTR [rcx], 0
    lea rax, [rsp+16]
    sub rax, rcx
    pop rcx
    ret
__chkstk ENDP

_TEXT ENDS
END
