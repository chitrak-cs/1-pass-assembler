; loop_sum.asm - sum 1..10 with a loop and a forward jump out of it.
        ORG  100h
        MOV  CX, 10
        MOV  AX, 0
again:  ADD  AX, CX
        LOOP again             ; backward reference (already defined)
        CMP  AX, 55
        JNE  bad               ; forward reference
        MOV  DX, OFFSET ok
        JMP  show
bad:    MOV  DX, OFFSET no
show:   MOV  BX, AX            ; keep the sum in BX
        MOV  AH, 9
        INT  21h
        MOV  AX, BX
        HLT
ok      DB   'sum is 55$'
no      DB   'wrong$'
