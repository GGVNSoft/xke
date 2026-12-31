; crt1.o — стартовый код для TCC-сгенерированных программ Xeno
; Linux x64 ABI: на входе [rsp]=argc, [rsp+8]=argv[0], ...
format ELF64

section '.text' executable

public _start
extrn main
extrn _exit

_start:
    mov     rdi, [rsp]           ; argc
    lea     rsi, [rsp+8]         ; argv
    and     rsp, -16             ; выравнивание под System V ABI
    call    main
    mov     edi, eax
    call    _exit
    hlt
