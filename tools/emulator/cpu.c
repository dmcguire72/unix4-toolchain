#include "pdp11.h"

#if defined(__GNUC__) || defined(__clang__)
#define USE_COMPUTED_GOTO 1
#define FORCE_INLINE static inline __attribute__((always_inline))
#define NOINLINE __attribute__((noinline))
#else
#define USE_COMPUTED_GOTO 0
#if defined(_MSC_VER)
#define FORCE_INLINE static __forceinline
#else
#define FORCE_INLINE static inline
#endif
#define NOINLINE
#endif

static unsigned long prof_tick;

static inline void branch(int cond, uint16_t ir)
{
	if (cond) PC += 2 * (int8_t)ir;
}

static inline void push(uint16_t v)
{
	SP -= 2;
	wrw(SP, v);
}

static inline uint16_t pop(void)
{
	uint16_t v = rdw(SP);

	SP += 2;
	return v;
}

/*
 * resolves a 6-bit pdp-11 addressing mode to an effective operand location.
 *
 * step size `inc` - for auto-increment/decrement modes, `SP` (`R6`) and `PC` (`R7`) adjust 
 * by 2 bytes (`size < 2`). R0-R5 adjust by `size` (`1` or `2`).
 * 
 * `0` - register, returns `REGBIT | reg`.
 * `1` - register deferred, returns `R[reg]` as a memory address.
 * `2` - auto-increment / immediate if `reg == 7`, Returns `R[reg]`, then adds `inc` to `R[reg]`.
 * `3` - auto-increment deferred / absolute if `reg == 7`, reads a 16-bit pointer from R[reg], 
 *   adds 2 to R[reg], and returns the pointer.
 * `4` - auto-decrement, subtracts `2` from `R[reg]`, then returns the updated `R[reg]`.
 * `5` - auto-decrement deferred, subtracts `2` from `R[reg]`, then reads and returns the 16-bit 
 *   pointer at `R[reg]`.
 * `6` - index / PC-relative if `reg == 7`, reads the 16-bit offset `x` at `PC`, advances `PC += 2`
 *   then returns `(uint16_t)(R[reg] + x)`.
 * `7` - `default`, index deferred / PC-relative deferred, reads `x` at PC, advanced `PC += 2`, and 
 *   returns the 16-bit pointer stored at `R[reg] + x`.
 */
FORCE_INLINE
uint32_t opaddr(int mode, int reg, int size)
{
	int inc = (reg >= 6 && size < 2) ? 2 : size;
	uint16_t x, a;

	switch (mode) {
	case 0: return REGBIT | reg;
	case 1: return R[reg];
	case 2: a = R[reg]; R[reg] += inc; return a;
	case 3: a = R[reg]; R[reg] += 2; return rdw(a);
	case 4: R[reg] -= inc; return R[reg];
	case 5: R[reg] -= 2; return rdw(R[reg]);
	case 6: x = rdw(PC); PC += 2; return (uint16_t)(R[reg] + x);
	default: x = rdw(PC); PC += 2; return rdw(R[reg] + x);
	}
}

/* 
 * loads a value (8-bit byte or 16-bit word) from an effective address `a` returned by `opaddr`.
 * 
 * Register: reads `R[a & 7]`. if `byte` is non-zero, masks it to the low 8 bits `(& 0377)`. 
 * otherwise returns the full 16 bits.
 * 
 * Memory: if byte is non-zero, validates the address and returns `mem[a]`. otherwise reads 
 * a 16-bit word via `rdw(a)`.
 */
FORCE_INLINE
uint16_t ldv(uint32_t a, int byte)
{
	if (a & REGBIT) {
		uint16_t v = R[a & 7];

		return byte ? v & 0377 : v;
	}
	if (byte) {
		mchk(a);
		return mem[a];
	}
	return rdw(a);
}

/* 
 * stores a value `v` (8-bit byte or 16-bit word) to an effective address `a` returned by `opaddr`.
 * 
 * Register: if `byte` is non-zero, preserves the high 8 bits of `R[a & 7]` (`& 0177400`) and overwrites 
 * only the low 8 bits (`v && 0377`). otherwise overwrites the entire 16-bit register.
 * 
 * Memory: if 'byte' is non-zero, memory is validated, and returns `mem[a]`. otherwise reads a 16-bit
 * word via `wrw(a, v)`.
 */
FORCE_INLINE
void stv(uint32_t a, uint16_t v, int byte)
{
	if (a & REGBIT) {
		if (byte) R[a & 7] = (R[a & 7] & 0177400) | (v & 0377);
		else R[a & 7] = v;
	} else if (byte) {
		mchk_w(a);
		mem[a] = (uint8_t)v;
	} else {
		wrw(a, v);
	}
}


/* 
 * executes PDP-11 two-operand instructions, extracting source (`sm`, `sr`) and dest (`dm`, `dr`)
 * operands from `ir`.
 */
FORCE_INLINE
void double_op(uint16_t ir, int opc, int byte)
{
	int sm = (ir >> 9) & 7, sr = (ir >> 6) & 7;
	int dm = (ir >> 3) & 7, dr = ir & 7;
	uint16_t s, d, r;
	uint32_t sa, da;
	uint16_t sign = byte ? 0x80 : 0x8000;

	switch (opc) {
	case OP_MOV:
		sa = opaddr(sm, sr, byte ? 1 : 2);
		s = ldv(sa, byte);
		da = opaddr(dm, dr, byte ? 1 : 2);
		nz(s, byte);
		fV = 0;
		if (byte) {
			if (da & REGBIT) R[da & 7] = (uint16_t)(int16_t)(int8_t)s;
			else { mchk_w(da); mem[da] = (uint8_t)s; }
		} else {
			stv(da, s, 0);
		}
		return;
	case OP_CMP:
		sa = opaddr(sm, sr, byte ? 1 : 2);
		s = ldv(sa, byte);
		da = opaddr(dm, dr, byte ? 1 : 2);
		d = ldv(da, byte);
		r = s - d;
		nz(r, byte);
		fV = ((s ^ d) & (s ^ r) & sign) != 0;
		fC = byte ? (s & 0xff) < (d & 0xff) : s < d;
		return;
	case OP_BIT:
		sa = opaddr(sm, sr, byte ? 1 : 2);
		s = ldv(sa, byte);
		da = opaddr(dm, dr, byte ? 1 : 2);
		d = ldv(da, byte);
		nz(s & d, byte);
		fV = 0;
		return;
	case OP_BIC:
		sa = opaddr(sm, sr, byte ? 1 : 2);
		s = ldv(sa, byte);
		da = opaddr(dm, dr, byte ? 1 : 2);
		d = ldv(da, byte);
		r = d & ~s;
		nz(r, byte);
		fV = 0;
		stv(da, r, byte);
		return;
	case OP_BIS:
		sa = opaddr(sm, sr, byte ? 1 : 2);
		s = ldv(sa, byte);
		da = opaddr(dm, dr, byte ? 1 : 2);
		d = ldv(da, byte);
		r = d | s;
		nz(r, byte);
		fV = 0;
		stv(da, r, byte);
		return;
	default:
		sa = opaddr(sm, sr, 2);
		s = ldv(sa, 0);
		da = opaddr(dm, dr, 2);
		d = ldv(da, 0);
		if (!byte) {
			uint32_t t = (uint32_t)s + d;

			r = t;
			fV = (~(s ^ d) & (s ^ r) & 0x8000) != 0;
			fC = (t >> 16) & 1;
		} else {
			r = d - s;
			fV = ((s ^ d) & (d ^ r) & 0x8000) != 0;
			fC = d < s;
		}
		nz(r, 0);
		stv(da, r, 0);
		return;
	}
}

/*
 * executes EIS instructions using `op` as the sub-opcode,
 * `rg` (bits 8-6) as the register, and bits 5-0 as the second operand.
 */
FORCE_INLINE
void eis_op_exec(uint16_t ir, int op)
{
	int rg = (ir >> 6) & 7, dm = (ir >> 3) & 7, dr = ir & 7;
	uint16_t s, d, r;
	uint32_t da;

	switch (op) {
	case EIS_MUL: {
		int32_t res;

		da = opaddr(dm, dr, 2);
		s = ldv(da, 0);
		res = (int32_t)(int16_t)R[rg] * (int16_t)s;
		if (rg & 1) R[rg] = res;
		else { R[rg] = res >> 16; R[rg | 1] = res; }
		fN = res < 0;
		fZ = res == 0;
		fV = 0;
		fC = res < -32768 || res > 32767;
		return;
	}
	case EIS_DIV: {
		int64_t dv, q;
		int16_t sv;

		da = opaddr(dm, dr, 2);
		sv = ldv(da, 0);
		dv = (int32_t)((uint32_t)R[rg] << 16 | R[rg | 1]);
		if (sv == 0) {
			fN = 0; fZ = 1; fV = 1; fC = 1;
			return;
		}
		if (dv == INT32_MIN && sv == -1) {
			fN = 0; fZ = 0; fV = 1; fC = 0;
			return;
		}
		q = dv / sv;
		fN = q < 0;
		if (q > 32767 || q < -32768) {
			fV = 1; fZ = 0; fC = 0;
			return;
		}
		R[rg] = (uint16_t)q;
		R[rg | 1] = (uint16_t)(dv % sv);
		fZ = q == 0;
		fV = 0;
		fC = 0;
		return;
	}
	case EIS_ASH: {
		int n, k;
		int16_t v, cur;

		da = opaddr(dm, dr, 2);
		n = ldv(da, 0) & 077;
		v = R[rg];
		if (n & 040) n -= 64;
		fV = fC = 0;
		cur = v;
		if (n > 0) {
			for (k = 0; k < n; k++) {
				fC = ((uint16_t)cur >> 15) & 1;
				cur = (int16_t)((uint16_t)cur << 1);
				if ((cur < 0) != (v < 0)) fV = 1;
			}
		} else if (n < 0) {
			for (k = 0; k < -n; k++) {
				fC = cur & 1;
				cur >>= 1;
			}
		}
		R[rg] = (uint16_t)cur;
		nz(R[rg], 0);
		return;
	}
	case EIS_ASHC: {
		int n, k;
		int32_t v, cur;

		da = opaddr(dm, dr, 2);
		n = ldv(da, 0) & 077;
		v = (int32_t)((uint32_t)R[rg] << 16 | R[rg | 1]);
		if (n & 040) n -= 64;
		fV = fC = 0;
		cur = v;
		if (n > 0) {
			for (k = 0; k < n; k++) {
				fC = ((uint32_t)cur >> 31) & 1;
				cur = (int32_t)((uint32_t)cur << 1);
				if ((cur < 0) != (v < 0)) fV = 1;
			}
		} else if (n < 0) {
			for (k = 0; k < -n; k++) {
				fC = cur & 1;
				cur >>= 1;
			}
		}
		R[rg] = (uint32_t)cur >> 16;
		R[rg | 1] = (uint16_t)cur;
		fN = cur < 0;
		fZ = cur == 0;
		return;
	}
	case EIS_XOR:
		s = R[rg];
		da = opaddr(dm, dr, 2);
		d = ldv(da, 0);
		r = d ^ s;
		nz(r, 0);
		fV = 0;
		stv(da, r, 0);
		return;
	case EIS_SOB:
		if (--R[rg] != 0) PC -= 2 * (ir & 077);
		return;
	}
	trap_sig(V4_SIGINS);
}

static void eis_op(uint16_t ir)
{
	eis_op_exec(ir, (ir >> 9) & 7);
}


/*
 *  Executes PDP-11 single-operand instructions, dispatched by `op`.
 */
FORCE_INLINE
void single_op_exec(uint16_t ir, int op, int byte)
{
	int dm = (ir >> 3) & 7, dr = ir & 7;
	uint16_t m = byte ? 0xff : 0xffff;
	uint16_t sb = byte ? 0x80 : 0x8000;
	uint16_t v;
	int c, nc;
	uint32_t da;

	switch (op) {
	case SOP_CLR:
		da = opaddr(dm, dr, byte ? 1 : 2);
		fN = 0; fZ = 1; fV = fC = 0;
		stv(da, 0, byte);
		return;
	case SOP_COM:
		da = opaddr(dm, dr, byte ? 1 : 2);
		v = ~ldv(da, byte);
		stv(da, v, byte);
		nz(v, byte);
		fV = 0; fC = 1;
		return;
	case SOP_INC:
		da = opaddr(dm, dr, byte ? 1 : 2);
		v = ldv(da, byte);
		fV = (v & m) == (sb - 1);
		v++;
		stv(da, v, byte);
		nz(v, byte);
		return;
	case SOP_DEC:
		da = opaddr(dm, dr, byte ? 1 : 2);
		v = ldv(da, byte);
		fV = (v & m) == sb;
		v--;
		stv(da, v, byte);
		nz(v, byte);
		return;
	case SOP_NEG:
		da = opaddr(dm, dr, byte ? 1 : 2);
		v = ldv(da, byte);
		fV = (v & m) == sb;
		v = -v;
		stv(da, v, byte);
		nz(v, byte);
		fC = (v & m) != 0;
		return;
	case SOP_ADC:
		da = opaddr(dm, dr, byte ? 1 : 2);
		v = ldv(da, byte);
		c = fC;
		fV = c && (v & m) == (sb - 1);
		fC = c && (v & m) == m;
		v += c;
		stv(da, v, byte);
		nz(v, byte);
		return;
	case SOP_SBC:
		da = opaddr(dm, dr, byte ? 1 : 2);
		v = ldv(da, byte);
		c = fC;
		fV = c && (v & m) == sb;
		fC = c && (v & m) == 0;
		v -= c;
		stv(da, v, byte);
		nz(v, byte);
		return;
	case SOP_TST:
		da = opaddr(dm, dr, byte ? 1 : 2);
		v = ldv(da, byte);
		nz(v, byte);
		fV = fC = 0;
		return;
	case SOP_ROR:
		da = opaddr(dm, dr, byte ? 1 : 2);
		v = ldv(da, byte);
		nc = v & 1;
		v = (v & m) >> 1;
		if (fC) v |= sb;
		stv(da, v, byte);
		nz(v, byte);
		fC = nc;
		fV = fN ^ fC;
		return;
	case SOP_ROL:
		da = opaddr(dm, dr, byte ? 1 : 2);
		v = ldv(da, byte);
		nc = (v & sb) != 0;
		v = v << 1;
		if (fC) v |= 1;
		stv(da, v, byte);
		nz(v, byte);
		fC = nc;
		fV = fN ^ fC;
		return;
	case SOP_ASR:
		da = opaddr(dm, dr, byte ? 1 : 2);
		v = ldv(da, byte);
		nc = v & 1;
		v = ((v & m) >> 1) | (v & sb);
		stv(da, v, byte);
		nz(v, byte);
		fC = nc;
		fV = fN ^ fC;
		return;
	case SOP_ASL:
		da = opaddr(dm, dr, byte ? 1 : 2);
		v = ldv(da, byte);
		nc = (v & sb) != 0;
		v = v << 1;
		stv(da, v, byte);
		nz(v, byte);
		fC = nc;
		fV = fN ^ fC;
		return;
	case SOP_MARK:
		if (!byte) {
			SP = PC + 2 * (ir & 077);
			PC = R[5];
			R[5] = pop();
			return;
		}
		break;
	case SOP_MFPI:
		da = opaddr(dm, dr, 2);
		v = ldv(da, 0);
		push(v);
		nz(v, 0);
		fV = 0;
		return;
	case SOP_MTPI:
		v = pop();
		da = opaddr(dm, dr, 2);
		nz(v, 0);
		fV = 0;
		stv(da, v, 0);
		return;
	case SOP_SXT:
		if (!byte) {
			da = opaddr(dm, dr, 2);
			v = fN ? 0xffff : 0;
			fZ = !fN;
			fV = 0;
			stv(da, v, 0);
			return;
		}
		break;
	}
	trap_sig(V4_SIGINS);
}

FORCE_INLINE
void single_op(uint16_t ir, int byte)
{
	single_op_exec(ir, (ir >> 6) & 077, byte);
}

/*
 * executes miscellaneous control, jump, return, and byte-swap instructions. 
 */
FORCE_INLINE
void misc_op_exec(uint16_t ir, int op)
{
	int dm = (ir >> 3) & 7, dr = ir & 7;
	uint16_t t;
	uint32_t da;

	switch (op) {
	case MISC_GRP_SPECIAL:
		switch (ir) {
		case OP_HALT:
			trap_sig(V4_SIGBUS);
		case OP_WAIT:
		case OP_RESET:
			return;
		case OP_RTI:
		case OP_RTT:
			t = pop();
			{
				uint16_t ps = pop();

				PC = t;
				set_ps_user(ps);
				if (fT && ir == OP_RTI)
					trap_sig(V4_SIGTRC);
			}
			return;
		case OP_BPT:
			trap_sig(V4_SIGTRC);
		case OP_IOT:
			trap_sig(V4_SIGIOT);
		}
		trap_sig(V4_SIGINS);
	case MISC_GRP_JMP:
		da = opaddr(dm, dr, 2);
		if (da & REGBIT) trap_sig(V4_SIGINS);
		PC = da;
		return;
	case MISC_GRP_RTS:
		if ((ir & OP_RTS_MASK) == OP_RTS_VAL) {
			if (dr == 7 && UNLIKELY(trace & TR_FUNC))
				trace_ret(SP);
			PC = R[dr];
			R[dr] = pop();
			return;
		}
		if ((ir & OP_SPL_MASK) == OP_SPL_VAL)
			return;
		if ((ir & OP_CC_MASK) == OP_CC_VAL) {
			int set = ir & 020;

			if (ir & 1) fC = set != 0;
			if (ir & 2) fV = set != 0;
			if (ir & 4) fZ = set != 0;
			if (ir & 010) fN = set != 0;
			return;
		}
		break;
	case MISC_GRP_SWAB:
		da = opaddr(dm, dr, 2);
		t = ldv(da, 0);
		t = t >> 8 | t << 8;
		stv(da, t, 0);
		fN = (t & 0x80) != 0;
		fZ = (t & 0xff) == 0;
		fV = fC = 0;
		return;
	}
	trap_sig(V4_SIGINS);
}

static void misc_op(uint16_t ir)
{
	misc_op_exec(ir, ir >> 6);
}

FORCE_INLINE
void jsr_op(uint16_t ir)
{
	int rg = (ir >> 6) & 7;
	uint16_t t;
	uint32_t da = opaddr((ir >> 3) & 7, ir & 7, 2);

	if (da & REGBIT) trap_sig(V4_SIGINS);
	t = da;
	SP -= 2;
	wrw(SP, R[rg]);
	R[rg] = PC;
	PC = t;
	if (rg == 7 && UNLIKELY(trace & TR_FUNC))
		trace_call(ir, t);
	if (rg == 7 && UNLIKELY(hooks_on))
		jsr_hook(t);
}

/*
 * executes one instruction (fetch, decode, execute).
 */
FORCE_INLINE void exec_inst(void)
{
	uint16_t ir;

	inst_pc = PC;
	ir = rdw(PC);
	PC += 2;

	switch (ir >> 12) {
	case GRP_MOV:  double_op(ir, OP_MOV,  0); return;
	case GRP_CMP:  double_op(ir, OP_CMP,  0); return;
	case GRP_BIT:  double_op(ir, OP_BIT,  0); return;
	case GRP_BIC:  double_op(ir, OP_BIC,  0); return;
	case GRP_BIS:  double_op(ir, OP_BIS,  0); return;
	case GRP_ADD:  double_op(ir, OP_ADD,  0); return;
	case GRP_MOVB: double_op(ir, OP_MOV,  1); return;
	case GRP_CMPB: double_op(ir, OP_CMP,  1); return;
	case GRP_BITB: double_op(ir, OP_BIT,  1); return;
	case GRP_BICB: double_op(ir, OP_BIC,  1); return;
	case GRP_BISB: double_op(ir, OP_BIS,  1); return;
	case GRP_SUB:  double_op(ir, OP_ADD,  1); return;
	case GRP_EIS:  eis_op(ir); return;
	case GRP_FP:   fstep(ir); return;
	case GRP_MISC:
		if (ir < MISC_SPECIAL_LIMIT) {
			misc_op(ir);
			return;
		}
		if (ir < BRANCH_JSR_LIMIT) {
			switch (ir & OP_LOW_MASK) {
			case BR_BR:   branch(1, ir); return;
			case BR_BNE:  branch(!fZ, ir); return;
			case BR_BEQ:  branch(fZ, ir); return;
			case BR_BGE:  branch(!(fN ^ fV), ir); return;
			case BR_BLT:  branch(fN ^ fV, ir); return;
			case BR_BGT:  branch(!(fZ | (fN ^ fV)), ir); return;
			default:      branch(fZ | (fN ^ fV), ir); return;
			}
		}
		if ((ir & OP_JSR_MASK) == OP_JSR_VAL) {
			jsr_op(ir);
			return;
		}
		single_op(ir, 0);
		return;
	}

	switch (ir & OP_LOW_MASK) {
	case BR_BPL:  branch(!fN, ir); return;
	case BR_BMI:  branch(fN, ir); return;
	case BR_BHI:  branch(!(fC | fZ), ir); return;
	case BR_BLOS: branch(fC | fZ, ir); return;
	case BR_BVC:  branch(!fV, ir); return;
	case BR_BVS:  branch(fV, ir); return;
	case BR_BCC:  branch(!fC, ir); return;
	case BR_BCS:  branch(fC, ir); return;
	case OP_EMT:  trap_sig(V4_SIGEMT);
	case OP_TRAP: v4sys(ir & OP_TRAP_VEC_MASK); return;
	}
	single_op(ir, 1);
}

/*
 * runs one instruction, then takes the trace trap if the T bit was set when
 * the instruction started (vector 014, delivered as SIGTRC).  An instruction
 * that traps itself never gets here, where any other trap cancels the pending 
 * trace trap.
 */
FORCE_INLINE void step_one(void)
{
	int tbit = 0;

	if (UNLIKELY(sig_pending || prof_scale || trace || fT || slow_mode)) {
		if (sig_pending) check_signals();
		if (prof_scale && ++prof_tick >= PROF_TICK_RATE) {
			prof_tick = 0;
			prof_sample();
		}
		if (trace & TR_CPU)
			trace_cpu();
		if (slow_mode) {
			inst_pc = PC;
			throttle_inst(rdw(PC));
		}
		tbit = fT;
	}

	exec_inst();
	if (UNLIKELY(tbit))
		trap_sig(V4_SIGTRC);
}

/*
 * calls `step_one()`.
 */
void step(void)
{
	step_one();
}

#if USE_COMPUTED_GOTO

static NOINLINE void exec_inst_once(void)
{
	exec_inst();
}

/*
 * executes instructions continuously using a computed-goto dispatch table
 * indexed by the upper 10 bits of the instruction register (`ir >> 6`).
 */
void run_cpu(void)
{
	static void *dispatch_tbl[1024];
	static int dispatch_ready;
	void *const *dispatch;
	uint16_t ir;

	if (UNLIKELY(!dispatch_ready)) {
		int i;

		for (i = 0; i < 1024; i++) {
			uint16_t op = (uint16_t)(i << 6);

			switch (op >> 12) {
			case GRP_MOV:  dispatch_tbl[i] = &&L_MOV;  break;
			case GRP_CMP:  dispatch_tbl[i] = &&L_CMP;  break;
			case GRP_BIT:  dispatch_tbl[i] = &&L_BIT;  break;
			case GRP_BIC:  dispatch_tbl[i] = &&L_BIC;  break;
			case GRP_BIS:  dispatch_tbl[i] = &&L_BIS;  break;
			case GRP_ADD:  dispatch_tbl[i] = &&L_ADD;  break;
			case GRP_MOVB: dispatch_tbl[i] = &&L_MOVB; break;
			case GRP_CMPB: dispatch_tbl[i] = &&L_CMPB; break;
			case GRP_BITB: dispatch_tbl[i] = &&L_BITB; break;
			case GRP_BICB: dispatch_tbl[i] = &&L_BICB; break;
			case GRP_BISB: dispatch_tbl[i] = &&L_BISB; break;
			case GRP_SUB:  dispatch_tbl[i] = &&L_SUB;  break;
			case GRP_EIS:
				switch ((op >> 9) & 7) {
				case EIS_MUL:  dispatch_tbl[i] = &&L_MUL;  break;
				case EIS_DIV:  dispatch_tbl[i] = &&L_DIV;  break;
				case EIS_ASH:  dispatch_tbl[i] = &&L_ASH;  break;
				case EIS_ASHC: dispatch_tbl[i] = &&L_ASHC; break;
				case EIS_XOR:  dispatch_tbl[i] = &&L_XOR;  break;
				case EIS_SOB:  dispatch_tbl[i] = &&L_SOB;  break;
				default:       dispatch_tbl[i] = &&L_ILL;  break;
				}
				break;
			case GRP_FP:
				dispatch_tbl[i] = &&L_FP;
				break;
			case GRP_MISC:
				if (op < MISC_SPECIAL_LIMIT) {
					switch (op >> 6) {
					case MISC_GRP_SPECIAL: dispatch_tbl[i] = &&L_MISC_SPECIAL; break;
					case MISC_GRP_JMP:     dispatch_tbl[i] = &&L_MISC_JMP;     break;
					case MISC_GRP_RTS:     dispatch_tbl[i] = &&L_MISC_RTS;     break;
					case MISC_GRP_SWAB:    dispatch_tbl[i] = &&L_MISC_SWAB;    break;
					default:               dispatch_tbl[i] = &&L_ILL;          break;
					}
				} else if (op < BRANCH_JSR_LIMIT) {
					switch (op & OP_LOW_MASK) {
					case BR_BR:  dispatch_tbl[i] = &&L_BR;  break;
					case BR_BNE: dispatch_tbl[i] = &&L_BNE; break;
					case BR_BEQ: dispatch_tbl[i] = &&L_BEQ; break;
					case BR_BGE: dispatch_tbl[i] = &&L_BGE; break;
					case BR_BLT: dispatch_tbl[i] = &&L_BLT; break;
					case BR_BGT: dispatch_tbl[i] = &&L_BGT; break;
					default:     dispatch_tbl[i] = &&L_BLE; break;
					}
				} else if ((op & OP_JSR_MASK) == OP_JSR_VAL) {
					dispatch_tbl[i] = &&L_JSR;
				} else {
					switch ((op >> 6) & 077) {
					case SOP_CLR:  dispatch_tbl[i] = &&L_CLR;  break;
					case SOP_COM:  dispatch_tbl[i] = &&L_COM;  break;
					case SOP_INC:  dispatch_tbl[i] = &&L_INC;  break;
					case SOP_DEC:  dispatch_tbl[i] = &&L_DEC;  break;
					case SOP_NEG:  dispatch_tbl[i] = &&L_NEG;  break;
					case SOP_ADC:  dispatch_tbl[i] = &&L_ADC;  break;
					case SOP_SBC:  dispatch_tbl[i] = &&L_SBC;  break;
					case SOP_TST:  dispatch_tbl[i] = &&L_TST;  break;
					case SOP_ROR:  dispatch_tbl[i] = &&L_ROR;  break;
					case SOP_ROL:  dispatch_tbl[i] = &&L_ROL;  break;
					case SOP_ASR:  dispatch_tbl[i] = &&L_ASR;  break;
					case SOP_ASL:  dispatch_tbl[i] = &&L_ASL;  break;
					case SOP_MARK: dispatch_tbl[i] = &&L_MARK; break;
					case SOP_MFPI: dispatch_tbl[i] = &&L_MFPI; break;
					case SOP_MTPI: dispatch_tbl[i] = &&L_MTPI; break;
					case SOP_SXT:  dispatch_tbl[i] = &&L_SXT;  break;
					default:       dispatch_tbl[i] = &&L_ILL;  break;
					}
				}
				break;
			default:
				switch (op & OP_LOW_MASK) {
				case BR_BPL:  dispatch_tbl[i] = &&L_BPL;  break;
				case BR_BMI:  dispatch_tbl[i] = &&L_BMI;  break;
				case BR_BHI:  dispatch_tbl[i] = &&L_BHI;  break;
				case BR_BLOS: dispatch_tbl[i] = &&L_BLOS; break;
				case BR_BVC:  dispatch_tbl[i] = &&L_BVC;  break;
				case BR_BVS:  dispatch_tbl[i] = &&L_BVS;  break;
				case BR_BCC:  dispatch_tbl[i] = &&L_BCC;  break;
				case BR_BCS:  dispatch_tbl[i] = &&L_BCS;  break;
				case OP_EMT:  dispatch_tbl[i] = &&L_EMT;  break;
				case OP_TRAP: dispatch_tbl[i] = &&L_TRAP; break;
				default:
					switch ((op >> 6) & 077) {
					case SOP_CLR:  dispatch_tbl[i] = &&L_CLRB; break;
					case SOP_COM:  dispatch_tbl[i] = &&L_COMB; break;
					case SOP_INC:  dispatch_tbl[i] = &&L_INCB; break;
					case SOP_DEC:  dispatch_tbl[i] = &&L_DECB; break;
					case SOP_NEG:  dispatch_tbl[i] = &&L_NEGB; break;
					case SOP_ADC:  dispatch_tbl[i] = &&L_ADCB; break;
					case SOP_SBC:  dispatch_tbl[i] = &&L_SBCB; break;
					case SOP_TST:  dispatch_tbl[i] = &&L_TSTB; break;
					case SOP_ROR:  dispatch_tbl[i] = &&L_RORB; break;
					case SOP_ROL:  dispatch_tbl[i] = &&L_ROLB; break;
					case SOP_ASR:  dispatch_tbl[i] = &&L_ASRB; break;
					case SOP_ASL:  dispatch_tbl[i] = &&L_ASLB; break;
					case SOP_MFPI: dispatch_tbl[i] = &&L_MFPI; break;
					case SOP_MTPI: dispatch_tbl[i] = &&L_MTPI; break;
					default:       dispatch_tbl[i] = &&L_ILL;  break;
					}
					break;
				}
				break;
			}
		}
		dispatch_ready = 1;
	}

	dispatch = dispatch_tbl;

#define NEXT() do {                                                 \
	if (UNLIKELY(sig_pending || prof_scale || trace || fT || slow_mode)) \
		goto L_SLOW;                                                \
	inst_pc = PC;                                                   \
	ir = rdw(PC);                                                   \
	PC += 2;                                                        \
	goto *dispatch[ir >> 6];                                        \
} while (0)

	NEXT();

L_SLOW:
	if (sig_pending) check_signals();
	if (prof_scale && ++prof_tick >= PROF_TICK_RATE) {
		prof_tick = 0;
		prof_sample();
	}
	if (trace & TR_CPU)
		trace_cpu();
	inst_pc = PC;
	ir = rdw(PC);
	if (slow_mode)
		throttle_inst(ir);
	if (UNLIKELY(fT)) {
		exec_inst_once();
		trap_sig(V4_SIGTRC);
	}
	PC += 2;
	goto *dispatch[ir >> 6];

	/* double-operand word instructions */
L_MOV:  double_op(ir, OP_MOV, 0); NEXT();
L_CMP:  double_op(ir, OP_CMP, 0); NEXT();
L_BIT:  double_op(ir, OP_BIT, 0); NEXT();
L_BIC:  double_op(ir, OP_BIC, 0); NEXT();
L_BIS:  double_op(ir, OP_BIS, 0); NEXT();
L_ADD:  double_op(ir, OP_ADD, 0); NEXT();

	/* double-operand byte instructions and SUB */
L_MOVB: double_op(ir, OP_MOV, 1); NEXT();
L_CMPB: double_op(ir, OP_CMP, 1); NEXT();
L_BITB: double_op(ir, OP_BIT, 1); NEXT();
L_BICB: double_op(ir, OP_BIC, 1); NEXT();
L_BISB: double_op(ir, OP_BIS, 1); NEXT();
L_SUB:  double_op(ir, OP_ADD, 1); NEXT();

	/* EIS instructions */
L_MUL:  eis_op_exec(ir, EIS_MUL);  NEXT();
L_DIV:  eis_op_exec(ir, EIS_DIV);  NEXT();
L_ASH:  eis_op_exec(ir, EIS_ASH);  NEXT();
L_ASHC: eis_op_exec(ir, EIS_ASHC); NEXT();
L_XOR:  eis_op_exec(ir, EIS_XOR);  NEXT();
L_SOB:  eis_op_exec(ir, EIS_SOB);  NEXT();

	/* floating-point instructions */
L_FP:   fstep(ir); NEXT();

	/* miscellaneous instructions */
L_MISC_SPECIAL: misc_op_exec(ir, MISC_GRP_SPECIAL); NEXT();
L_MISC_JMP:     misc_op_exec(ir, MISC_GRP_JMP);     NEXT();
L_MISC_RTS:     misc_op_exec(ir, MISC_GRP_RTS);     NEXT();
L_MISC_SWAB:    misc_op_exec(ir, MISC_GRP_SWAB);    NEXT();

	/* branches (000400 - 003777) */
L_BR:   branch(1, ir);                  NEXT();
L_BNE:  branch(!fZ, ir);                NEXT();
L_BEQ:  branch(fZ, ir);                 NEXT();
L_BGE:  branch(!(fN ^ fV), ir);         NEXT();
L_BLT:  branch(fN ^ fV, ir);            NEXT();
L_BGT:  branch(!(fZ | (fN ^ fV)), ir);  NEXT();
L_BLE:  branch(fZ | (fN ^ fV), ir);     NEXT();

	/* JSR */
L_JSR:  jsr_op(ir); NEXT();

	/* single-operand word instructions */
L_CLR:  single_op_exec(ir, SOP_CLR,  0); NEXT();
L_COM:  single_op_exec(ir, SOP_COM,  0); NEXT();
L_INC:  single_op_exec(ir, SOP_INC,  0); NEXT();
L_DEC:  single_op_exec(ir, SOP_DEC,  0); NEXT();
L_NEG:  single_op_exec(ir, SOP_NEG,  0); NEXT();
L_ADC:  single_op_exec(ir, SOP_ADC,  0); NEXT();
L_SBC:  single_op_exec(ir, SOP_SBC,  0); NEXT();
L_TST:  single_op_exec(ir, SOP_TST,  0); NEXT();
L_ROR:  single_op_exec(ir, SOP_ROR,  0); NEXT();
L_ROL:  single_op_exec(ir, SOP_ROL,  0); NEXT();
L_ASR:  single_op_exec(ir, SOP_ASR,  0); NEXT();
L_ASL:  single_op_exec(ir, SOP_ASL,  0); NEXT();
L_MARK: single_op_exec(ir, SOP_MARK, 0); NEXT();
L_MFPI: single_op_exec(ir, SOP_MFPI, 0); NEXT();
L_MTPI: single_op_exec(ir, SOP_MTPI, 0); NEXT();
L_SXT:  single_op_exec(ir, SOP_SXT,  0); NEXT();

	/* branches (100000 - 103777) and traps */
L_BPL:  branch(!fN, ir);         NEXT();
L_BMI:  branch(fN, ir);          NEXT();
L_BHI:  branch(!(fC | fZ), ir);  NEXT();
L_BLOS: branch(fC | fZ, ir);     NEXT();
L_BVC:  branch(!fV, ir);         NEXT();
L_BVS:  branch(fV, ir);          NEXT();
L_BCC:  branch(!fC, ir);         NEXT();
L_BCS:  branch(fC, ir);          NEXT();
L_TRAP: v4sys(ir & OP_TRAP_VEC_MASK); NEXT();

	/* single-operand byte instructions (MFPD/MTPD share L_MFPI/L_MTPI) */
L_CLRB: single_op_exec(ir, SOP_CLR, 1); NEXT();
L_COMB: single_op_exec(ir, SOP_COM, 1); NEXT();
L_INCB: single_op_exec(ir, SOP_INC, 1); NEXT();
L_DECB: single_op_exec(ir, SOP_DEC, 1); NEXT();
L_NEGB: single_op_exec(ir, SOP_NEG, 1); NEXT();
L_ADCB: single_op_exec(ir, SOP_ADC, 1); NEXT();
L_SBCB: single_op_exec(ir, SOP_SBC, 1); NEXT();
L_TSTB: single_op_exec(ir, SOP_TST, 1); NEXT();
L_RORB: single_op_exec(ir, SOP_ROR, 1); NEXT();
L_ROLB: single_op_exec(ir, SOP_ROL, 1); NEXT();
L_ASRB: single_op_exec(ir, SOP_ASR, 1); NEXT();
L_ASLB: single_op_exec(ir, SOP_ASL, 1); NEXT();

L_EMT:  trap_sig(V4_SIGEMT);
L_ILL:  trap_sig(V4_SIGINS);

#undef NEXT
}

#else

/*
 * calls `step_one()` in an infinite loop.
 */
void run_cpu(void)
{
	for (;;)
		step_one();
}

#endif