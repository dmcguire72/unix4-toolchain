#include "example/instruction.h"
int dataA[8];
int *dataB;

free();
printf();
b();

s_payload()
{
    int off;

    dataB = calloc(7, 4);
    if (dataB == 0)
        exit(1);

    off = 0;
    dataB[off++] = op2(INST_MOV, EA_IMM, EA_PUSH);
    dataB[off++] = "hi\n";
    e_pcall(dataB, &off, printf);
    e_payload(dataB, &off, b);

    off = 0;
    dataA[off++] = op2(INST_MOV, EA_IMM, EA_PUSH);
    dataA[off++] = dataB;
    e_pcall(dataA, &off, free);
    e_sysexit(dataA, &off, 42);
}

a()
{
    s_payload();
    b();
}

b()
{
    target();
}

c()
{
    int off;
    off = 0;
    e_payload(b, &off, dataA);
    target();
}

target()
{
    int off;
    off = 0; e_payload(a, &off, dataB);
    off = 0; e_payload(b, &off, c);
    off = 0; e_payload(target, &off, a);
    b();
}

main()
{
    a();
    return 0;
}
