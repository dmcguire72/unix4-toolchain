extern int end;
extern int ppid;
int emthit 0;
onemt()
{
    emthit = 1;
}

int disp[1] { 0 };
int spots_ready 0;

streq(a, b)
char *a, *b;
{
	while (*a == *b) {
		if (*a == 0)
			return(1);
		a++;
		b++;
	}
	return(0);
}

fmtoct6(v, buf)
int v;
char *buf;
{
	int i;

	buf[6] = 0;
	for (i = 5; i >= 0; i--) {
		buf[i] = '0' + (v & 7);
		v = (v >> 3) & 017777;
	}
}

fmtbin16(v, buf)
int v;
char *buf;
{
	int i;

	for (i = 0; i < 16; i++) {
		if (v & 0100000)
			buf[i] = '1';
		else
			buf[i] = '0';
		v = v << 1;
	}
}

show_switches()
{
	int p, sw, i, any, pid, n;
	char ch;

	p = addr(disp);
	sw = p + 1;
	printf("flip UP switches:");
	any = 0;
	for (i = 15; i >= 0; i--) {
		if ((sw >> i) & 1) {
			printf(" %d", i);
			any = 1;
		}
	}
	if (!any)
		printf(" none");
	printf("\n");
	if (getcsw() == sw)
		return;
	printf("flip switches into place to start\n");
	emthit = 0; signal(7, onemt);
	pid = tfork();
	if (pid == 0) {
		for (;;) {
			n = read(0, &ch, 1);
			if (n <= 0 || ch == '\n')
				break;
		}
		kill(ppid, 7);
		exit(0);
	}
	if (pid == -1) {
		for (;;) {
			n = read(0, &ch, 1);
			if (n <= 0 || ch == '\n')
				break;
		}
		signal(7, 0);
		return;
	}
	while (!emthit) {
		if (getcsw() == sw)
			break;
		nap();
	}
	signal(7, 0);
	kill(pid, 9);
	wait();
}

usage(prog)
char *prog;
{
	printf("usage: %s [-1..-6] [--<section>-only]\n", prog);
	printf("  -1, --bounce-only    data lamps: bouncing light\n");
	printf("  -2, --counter-only   data lamps: binary counter\n");
	printf("  -3, --address-only   address lamps: walking address bits\n");
	printf("  -4, --kernel-only    kernel lamp: forking\n");
	printf("  -5, --error-only     address error lamp\n");
	printf("  -6, --switches-only  switch register in binary\n");
}

part1()
{
	int i, j;

	printf("1. data: bouncing\n");
	for (i = 0; i < 2; i++) {
		disp[0] = 1;
		for (j = 0; j < 15; j++) {
			delay();
			disp[0] = disp[0] << 1;
		}
		for (j = 0; j < 15; j++) {
			delay();
			disp[0] = (disp[0] >> 1) & 077777;
		}
	}
}

part2()
{
	int i;

	printf("2. data: binary\n");
	disp[0] = 0;
	for (i = 0; i < 40; i++) {
		disp[0] = disp[0] + 1;
		delay();
	}
}

part3()
{
	int lo, p, bit, rep;

	printf("3. addr: walking\n");
	lo = addr(&end);
	if (!spots_ready) {
		if (brk(0100020) < 0) {
			printf("lights: sbrk failed\n");
			return;
		}
		for (bit = 9; bit <= 15; bit++) {
			p = 1 << bit;
			if (!ult(p, lo))
				putspot(p);
		}
		spots_ready = 1;
	}
	for (rep = 0; rep < 3; rep++) {
		for (bit = 9; bit <= 15; bit++) {
			p = 1 << bit;
			if (!ult(p, lo))
				callat(p);
		}
	}
}

part4()
{
	int i, pid;

	printf("4. kernel: forking\n");
	for (i = 0; i < 200; i++) {
		pid = fork();
		if (pid == 0)
			exit(0);
		if (pid != -1)
			wait();
		disp[0] = ~disp[0];
	}
}

part5()
{
	int i;

	printf("5. address error lamp\n");
	for (i = 20; i > 0; i--) {
		buserr();
		disp[0] = i;
		delay();
	}
}

part6()
{
	int pid, cur, sw, n;
	char ch, buf[17];

	printf("6. switches in binary (press Enter to restart)\n");
	pid = fork();
	if (pid == 0) {
		cur = getcsw();
		for (;;) {
			disp[0] = cur;
			fmtbin16(cur, buf);
			buf[16] = '\n';
			write(1, buf, 17);
			for (;;) {
				nap();
				sw = getcsw();
				if (sw != cur) {
					cur = sw;
					break;
				}
			}
		}
	}
	for (;;) {
		n = read(0, &ch, 1);
		if (n <= 0 || ch == '\n')
			break;
	}
	if (pid != -1) {
		kill(pid, 9);
		wait();
	}
}

main(argc, argv)
int argc;
char *argv[];
{
	int i, mask;
	char *s;

	mask = 0;
	for (i = 1; i < argc; i++) {
		s = argv[i];
		if (streq(s, "-h") || streq(s, "--help")) {
			usage(argv[0]);
			exit(0);
		} else if (streq(s, "--bounce-only")) {
			mask = mask | 1;
		} else if (streq(s, "--counter-only")) {
			mask = mask | 2;
		} else if (streq(s, "--address-only")) {
			mask = mask | 4;
		} else if (streq(s, "--kernel-only")) {
			mask = mask | 8;
		} else if (streq(s, "--error-only")) {
			mask = mask | 16;
		} else if (streq(s, "--switches-only")) {
			mask = mask | 32;
		} else if (s[0] == '-' && s[1] != 0 && s[1] != '-') {
			s++;
			while (*s) {
				if (*s >= '1' && *s <= '6') {
					mask = mask | (1 << (*s - '1'));
				} else {
					printf("%s: unknown option -%c\n",
						argv[0], *s);
					usage(argv[0]);
					exit(1);
				}
				s++;
			}
		} else {
			printf("%s: unknown option %s\n", argv[0], s);
			usage(argv[0]);
			exit(1);
		}
	}
	if (mask == 0)
		mask = 0177;

	show_switches();
    sleep(3);

	for (;;) {
		if (mask & 1)
			part1();
		if (mask & 2)
			part2();
		if (mask & 4)
			part3();
		if (mask & 8)
			part4();
		if (mask & 16)
			part5();
		if (mask & 32)
			part6();
	}
}