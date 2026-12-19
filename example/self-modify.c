int code[8];
int *p_code;

free(a);
printf(fmt);

s_code()
{
    p_code = calloc(7, 4);
    if (p_code == 0)
        exit(1);

    p_code[0] = 012746;                     /* mov $D004670, -(sp)   */
    p_code[1] = "hi\n";
    p_code[2] = 004737; p_code[3] = printf; /* jsr pc, @$printf */
    p_code[4] = 005726;                     /* tst (sp)+ */
    p_code[5] = 000137; p_code[6] = code;   /* jmp @$code */

    code[0] = 012746;                       /* mov $p_code, -(sp) */
    code[1] = p_code;
    code[2] = 004737; code[3] = free;       /* jsr pc, @$free */
    code[4] = 005726;                       /* tst (sp)+ */
    code[5] = 012700; code[6] = 42;         /* mov $052, r0 */
    code[7] = 0104401;                      /* sys exit */
}

s_payload(src, dest)
int *src;
int *dest;
{
    src[0] = 000137; src[1] = dest;         /* jmp @$dest */
}

a()
{
    s_code();
    target();
}

target()
{
    s_payload(a, p_code);
    s_payload(target, a);
}

main()
{
    a();
    target();
    return 0;
}