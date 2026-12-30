; Stubs of the same form as ntdll's: Vindu finds them by their names when it maps the DLL.
        THUMB
        MACRO
        CALL16 $name, $n
        EXPORT $name
        ALIGN 16
$name   PROC
        movw r12, #$n
        svc #1
        bx lr
        nop
        nop
        nop
        nop
        ENDP
        MEND
        AREA |.text$vn|, CODE, READONLY, ALIGN=4
        CALL16 NtVinduLog, 0x7001
        CALL16 NtVinduScreen, 0x7002
        CALL16 NtVinduInput, 0x7003
        CALL16 NtVinduPresent, 0x7004
        CALL16 NtVinduAppId, 0x7005
        CALL16 NtVinduTell, 0x7006
        CALL16 NtVinduSound, 0x7007
        CALL16 NtVinduResolve, 0x7008
        CALL16 NtVinduNet, 0x7009
        CALL16 NtVinduVault, 0x700A
        END
