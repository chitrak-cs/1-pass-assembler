# 8086 One-Pass Assembler + Simulator (Calculator)

Lab problem: *Design of an 8086 Simulator/Assembler which supports basic operations of a
calculator (+, -, *, % etc.) following the working principle of a One-Pass Assembler.*

Written in C11 (gcc + make), standard library only. See [PLAN.md](PLAN.md) for the strategy.

## Files

| Path | Purpose |
|------|---------|
| `src/assembler.c` | The one-pass assembler (symbol table, backpatching list, listing) |
| `src/simulator.c` | 8086 CPU simulator that executes the generated machine code |
| `src/calculator.c` | Expression -> 8086 assembly -> assemble -> run |
| `src/main.c` | Command line interface (`asm`, `run`, `calc`) |
| `src/util.c` | string-builder / list helpers |
| `examples/` | Sample assembly programs |
| `tests/` | `test_onepass.c` (436 checks), `cli_tests.sh` |

## Build, test, usage

```sh
make                                              # builds ./onepass
make test                                         # unit tests + CLI tests
./onepass asm  examples/loop_sum.asm -o out.com --lst
./onepass run  out.com [--trace]
./onepass calc "(3+4)*5 % 7"
make clean
```

Options: `-o`, `--lst`, `--origin`, `--trace`, `--show-asm`. If the folder is on a `noexec` mount, build from a copy in a normal directory.

## How the one-pass algorithm works

1. Read the source once. For each line: strip comment, take the optional `label:`, then the mnemonic and operands.
2. **Label / variable defined** -> add to the *symbol table* and **backpatch** every pending fix-up for that symbol.
3. **Instruction** -> encode real 8086 bytes and append to the output.
4. **Forward reference** (symbol not defined yet) -> emit zero bytes of the *correct, fixed size* and put a fix-up
   `(address, kind, symbol)` in the pending list (the *Table of Incomplete Instructions*).
5. End of file: anything left pending is an `undefined symbol` error.

Because the instruction length must be known immediately, forward-referenced fields have a fixed size:
direct address = `disp16`, `JMP`/`Jcc`/`LOOP` = `rel8`, `CALL` = `rel16`, `OFFSET label` = `imm16`.
(So a forward jump farther than -128..+127 bytes is reported as an error, as in a real one-pass assembler without jump relaxation.)

## Usage

```bash
./onepass calc "(7+3)*4 % 6"            # -> (7+3)*4 % 6 = 4
./onepass calc "2*(3+4)" --show-asm     # also show generated asm, listing, symbols, backpatch log
./onepass calc -- "-17 % 5"             # use -- before an expression starting with '-'
./onepass calc                          # interactive calculator

./onepass asm examples/calc_ops.asm -o calc_ops.com --lst calc_ops.lst
./onepass run examples/calc_ops.asm [--trace]

make test                               # run all tests
```

Calculator semantics: 16-bit **signed** arithmetic (-32768..32767, wraps on overflow), operators
`+ - * / %`, unary `-`, parentheses. `/` truncates toward zero and `%` takes the sign of the left operand
(this is how `IDIV` behaves). Division by zero raises the 8086 *divide error*.

## Supported 8086 subset

`MOV PUSH POP ADD SUB AND OR XOR CMP INC DEC NEG NOT MUL IMUL DIV IDIV CBW CWD JMP Jcc(all) LOOP CALL RET INT HLT NOP`
Directives: `ORG DB DW EQU END` (`DB`/`DW` accept lists, `'strings'`, `?`, `n DUP(v)`).
Operands: `AX..DI`, `AL..BH`, immediates (`10`, `0Ah`, `0x0A`, `101b`, `'A'`), `OFFSET label`, direct memory
(`[1234h]`, `var`, `[var+2]`), `[BX] [SI] [DI] [BX+SI] [BX+DI]`, `BYTE PTR` / `WORD PTR`.
`INT 21h`: `AH=02h` print char, `AH=09h` print `$`-string, `AH=4Ch` exit.
Not supported: segment registers, `[BP]` addressing, shifts, string instructions, `ADC/SBB`, `TEST`, `XCHG`.

## Example: listing with forward references (`./onepass asm examples/loop_sum.asm`)

```
ADDR  MACHINE CODE        LINE  SOURCE   (* = contained a forward reference, backpatched)
...
010E  75 05             *   8          JNE  bad               ; forward reference
```
```
line 8: forward reference to 'BAD' (rel8 hole at 010Fh) -> added to pending list
line 11: 'BAD' defined = 0115h -> backpatched rel8 at 010Fh (used on line 8)
```

## Tests

`tests/test_onepass.c`: byte-exact encodings, forward/backward references, backpatching, `EQU`/data, error cases, simulator (flags, MUL/DIV/IDIV, jumps, stack, memory, DOS output, divide error), calculator (precedence, signed `/` and `%`, wrap-around, 150 random expressions checked against C arithmetic).
`tests/cli_tests.sh`: command line behaviour and exit codes.
