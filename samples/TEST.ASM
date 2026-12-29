format ELF64 executable
entry _start

segment readable executable
_start:
    mov eax, 1
    mov edi, 1
    lea rsi, [msg]
    mov edx, msg_len
    int 0x80
    mov eax, 60
    xor edi, edi
    int 0x80

segment readable writeable
msg: db "Hello from FASM on Xeno!", 0xA
msg_len = $ - msg
