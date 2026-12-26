; Test-only thunk: runs one XPAK slot bridge with the register file in a
; Registers block (rcx), then stores every register and the flags back.
;   +00h..+78h rax rcx rdx rbx (rsp) rbp rsi rdi r8..r15
;   +80h flags (out)   +88h value placed at [rsp+0C8h] of the caller frame
;   +90h bridge address
.code
xpak_slots_thunk PROC
    push rbx
    push rbp
    push rsi
    push rdi
    push r12
    push r13
    push r14
    push r15
    push rcx
    sub rsp, 108h
    mov rax, [rcx+88h]
    mov [rsp+0C8h], rax
    mov r11, [rcx+90h]
    mov rax, [rcx]
    mov rdx, [rcx+10h]
    mov rbx, [rcx+18h]
    mov rbp, [rcx+28h]
    mov rsi, [rcx+30h]
    mov rdi, [rcx+38h]
    mov r8, [rcx+40h]
    mov r9, [rcx+48h]
    mov r10, [rcx+50h]
    mov r12, [rcx+60h]
    mov r13, [rcx+68h]
    mov r14, [rcx+70h]
    mov r15, [rcx+78h]
    mov rcx, [rcx+8]
    call r11
    pushfq
    push rcx
    mov rcx, [rsp+118h]
    mov [rcx], rax
    mov [rcx+10h], rdx
    mov [rcx+18h], rbx
    mov [rcx+28h], rbp
    mov [rcx+30h], rsi
    mov [rcx+38h], rdi
    mov [rcx+40h], r8
    mov [rcx+48h], r9
    mov [rcx+50h], r10
    mov [rcx+60h], r12
    mov [rcx+68h], r13
    mov [rcx+70h], r14
    mov [rcx+78h], r15
    pop rax
    mov [rcx+8], rax
    pop rax
    mov [rcx+80h], rax
    add rsp, 108h
    pop rcx
    pop r15
    pop r14
    pop r13
    pop r12
    pop rdi
    pop rsi
    pop rbp
    pop rbx
    ret
xpak_slots_thunk ENDP
END
