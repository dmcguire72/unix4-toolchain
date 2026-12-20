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

#define SYS_EXIT     1
#define SYS_FORK     2
#define SYS_READ     3 
#define SYS_WRITE    4
#define SYS_OPEN     5
#define SYS_CLOSE    6
#define SYS_WAIT     7
#define SYS_CREAT    8
#define SYS_LINK     9
#define SYS_UNLINK  10
#define SYS_EXEC    11
#define SYS_CHDIR   12
#define SYS_TIME    13
#define SYS_MKNOD   14
#define SYS_CHMOD   15
#define SYS_CHOWN   16
#define SYS_BREAK   17
#define SYS_STAT    18
#define SYS_SEEK    19
#define SYS_MOUNT   21
#define SYS_UMOUNT  22
#define SYS_SETUID  23
#define SYS_GETUID  24
#define SYS_STIME   25
#define SYS_FSTAT   28
#define SYS_SMDATE  30
#define SYS_STTY    31
#define SYS_GTTY    32
#define SYS_NICE    34
#define SYS_SLEEP   35
#define SYS_SYNC    36
#define SYS_KILL    37
#define SYS_GETSWIT 38
#define SYS_DUP     41
#define SYS_PIPE    42
#define SYS_TIMES   43
#define SYS_PROFIL  44
#define SYS_SETGID  46
#define SYS_GETGID  47 
#define SYS_SIG     48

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
    src[i++] = op1(INST_JMP, EA_ABS);
    src[i++] = dest;
    *offset = i;
}

e_pcall(src, offset, dest)
int *src;
int *offset;
int *dest;
{
    register int i;
    i = *offset;
    src[i++] = op2(INST_JSR, R_PC, EA_ABS);
    src[i++] = dest;
    src[i++] = op1(INST_TST, EA_POP);
    *offset = i;
}

e_sysexit(src, offset, status)
int *src;
int *offset;
int status;
{
    register int i;
    i = *offset;
    src[i++] = op2(INST_MOV, EA_IMM, R0);
    src[i++] = status;
    src[i++] = op1(INST_SYS, SYS_EXIT);
    *offset = i;
}
