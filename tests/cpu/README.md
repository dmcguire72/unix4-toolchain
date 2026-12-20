```sh
gcc -O1 -w -D_GNU_SOURCE -DVM_PDP11 -I. -IPDP11 \
    scp.c sim_console.c sim_fio.c sim_timer.c sim_sock.c sim_tmxr.c \
    sim_ether.c sim_tape.c sim_disk.c sim_serial.c sim_video.c sim_imd.c \
    sim_card.c PDP11/*.c -o pdp11 -lm -lpthread

SIMH=/path/to/pdp11 tests/cpu/run.sh --count 8000 --seed 1
SIMH=... tests/cpu/run.sh --family eis --count 3000
SIMH=... tests/cpu/run.sh --ir 071000
SIMH=... tests/cpu/run.sh --faults
```
