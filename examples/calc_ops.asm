; calc_ops.asm - the four basic operations plus remainder on two numbers.
; Variables are declared AFTER the code, so every use below is a FORWARD
; REFERENCE that the one-pass assembler backpatches when it reaches them.
        ORG  100h
start:  MOV  AX, [num1]        ; forward ref to num1
        ADD  AX, [num2]        ; +
        MOV  [sum], AX
        MOV  AX, [num1]
        SUB  AX, [num2]        ; -
        MOV  [diff], AX
        MOV  AX, [num1]
        MUL  WORD PTR [num2]   ; *   (DX:AX = AX * num2)
        MOV  [prod], AX
        MOV  DX, 0
        MOV  AX, [num1]
        DIV  WORD PTR [num2]   ; /   AX = quotient, DX = remainder (%)
        MOV  [quot], AX
        MOV  [rem], DX
        MOV  DX, OFFSET msg    ; forward ref used as an immediate
        MOV  AH, 9
        INT  21h
        MOV  AX, [rem]
        ADD  AL, '0'           ; remainder is a single digit here
        MOV  DL, AL
        MOV  AH, 2
        INT  21h
        MOV  AH, 4Ch
        INT  21h
        HLT

num1    DW   47
num2    DW   5
sum     DW   ?
diff    DW   ?
prod    DW   ?
quot    DW   ?
rem     DW   ?
msg     DB   '47 % 5 = $'
        END
