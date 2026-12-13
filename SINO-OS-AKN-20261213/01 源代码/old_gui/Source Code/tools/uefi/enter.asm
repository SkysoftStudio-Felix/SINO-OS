bits 64
default rel
extern handoff
global enter32, image_start, image_end
section .text
image_start:
enter32:
    cli
    cld
    lea rsi,[payload]
    lea rbx,[handoff]
    lgdt [gdtr]
    push 8
    lea rax,[compat]
    push rax
    retfq
bits 32
compat:
    mov eax,cr0
    and eax,0x7fffffff
    mov cr0,eax
    mov ecx,0xc0000080
    rdmsr
    and eax,~0x100
    wrmsr
    mov eax,cr4
    and eax,~0x20
    mov cr4,eax
    mov ax,16
    mov ds,ax
    mov es,ax
    mov ss,ax
    mov edi,0x200000
    mov ecx,(image_end-payload)/4
    rep movsd
    mov esi,0x200000+9*512
    mov edi,0x11000
    mov ecx,KERNEL_DWORDS
    rep movsd
    mov esi,ebx
    mov edi,0x4000
    mov ecx,2048
    rep movsd
    jmp 8:0x11000
section .rdata
align 8
gdt: dq 0,0x00cf9a000000ffff,0x00cf92000000ffff
gdtr: dw 23
      dq gdt
align 16
payload: incbin "payload.bin"
image_end:
