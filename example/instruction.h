#define INST_MOV    0010000
#define INST_CMP    0020000
#define INST_ADD    0060000
#define INST_SUB    0160000
#define INST_JSR    0004000
#define INST_JMP    0000100
#define INST_RTS    0000200
#define INST_TST    0005700
#define INST_CLR    0005000
#define INST_SYS    0104400

#define M_REG       0
#define M_DEF       1
#define M_INC       2
#define M_INC_DEF   3
#define M_DEC       4
#define M_DEC_DEF   5
#define M_IDX       6
#define M_IDX_DEF   7

#define R0          0
#define R1          1
#define R2          2
#define R3          3
#define R4          4
#define R5          5
#define R_SP        6
#define R_PC        7

#define EA_IMM      027
#define EA_ABS      037
#define EA_PUSH     046
#define EA_POP      026

#define SYS_EXIT    1

ea(mode, reg)
int mode;
int reg;
{
    return (mode << 3) | reg;
}

op2(inst, src, dst)
int inst;
int src;
int dst;
{
    return inst | (src << 6) | dst;
}

op1(inst, dst)
int inst;
int dst;
{
    return inst | dst;
}

e_payload(src, offset, dest)
int *src;
int *offset;
int *dest;
{
    register int i;
    i = *offset;
    src[i] = op1(INST_JMP, EA_ABS);
    src[i + 1] = dest;
    *offset = i + 2;
}

e_pcall(src, offset, dest)
int *src;
int *offset;
int *dest;
{
    register int i;
    i = *offset;
    src[i] = op2(INST_JSR, R_PC, EA_ABS);
    src[i + 1] = dest;
    src[i + 2] = op1(INST_TST, EA_POP);
    *offset = i + 3;
}

e_sysexit(src, offset, status)
int *src;
int *offset;
int status;
{
    register int i;
    i = *offset;
    src[i] = op2(INST_MOV, EA_IMM, R0);
    src[i + 1] = status;
    src[i + 2] = op1(INST_SYS, SYS_EXIT);
    *offset = i + 3;
}