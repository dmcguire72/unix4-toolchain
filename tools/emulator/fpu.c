/*
 *   Copyright (c) 1993-2015, Robert M Supnik
 *
 *   Permission is hereby granted, free of charge, to any person obtaining a
 *   copy of this software and associated documentation files (the "Software"),
 *   to deal in the Software without restriction, including without limitation
 *   the rights to use, copy, modify, merge, publish, distribute, sublicense,
 *   and/or sell copies of the Software, and to permit persons to whom the
 *   Software is furnished to do so, subject to the following conditions:
 *
 *   The above copyright notice and this permission notice shall be included in
 *   all copies or substantial portions of the Software.
 *
 *   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 *   IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 *   FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
 *   ROBERT M SUPNIK BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER
 *   IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
 *   CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
 *
 *   Except as contained in this notice, the name of Robert M Supnik shall not be
 *   used in advertising or otherwise to promote the sale, use or other dealings
 *   in this Software without prior written authorization from Robert M Supnik.
 *
 * Model
 * -----
 * Accumulators hold the raw PDP-11 format in a uint64_t (sign, 8 bit excess
 * 128 exponent, 55 bit fraction with a hidden bit), so every result is
 * computed with the same truncation, guard bits and round-half-up behaviour as
 * the hardware and never goes through the host's floating point.
 *
 * - single precision reads/writes only the high 32 bits of an accumulator
 *   (the low 32 bits are left alone, as on the real machine)
 * - an exponent of 0 is a zero; sign set with exponent 0 is "undefined
 *   variable" (-0), which traps when FIUV is set
 * - divide by zero, illegal opcodes and illegal modes always record an
 *   error; overflow, underflow, undefined variable and conversion errors only
 *   when their FPS enable bit is set. With FID clear a recorded error becomes
 *   SIGFPT once the instruction has completed
 * - divide by zero, undefined variable and illegal modes turn the
 *   instruction into a no-op; the other errors let it complete
 */

#include "pdp11.h"

#include <math.h>
#include <string.h>

#if defined(__GNUC__) || defined(__clang__)
#define USE_COMPUTED_GOTO 1
#define FORCE_INLINE static inline __attribute__((always_inline))
#else
#define USE_COMPUTED_GOTO 0
#if defined(_MSC_VER)
#define FORCE_INLINE static __forceinline
#else
#define FORCE_INLINE static inline
#endif
#endif

uint64_t ac[FP_NUM_AC];
uint16_t fps;
uint16_t fec, fea;
int fpN, fpZ, fpV, fpC;

static int fp_trap;
static int fp_reg;
static int fp_imm;

void fp_reset(void)
{
	int i;

	for (i = 0; i < FP_NUM_AC; i++) ac[i] = 0;
	fps = 0;
	fec = fea = 0;
	fpN = fpZ = fpV = fpC = 0;
	fp_trap = 0;
}

static inline int f_exp(uint64_t x)
{
	return (int)(x >> FP_EXP_POS) & FP_EXP_FIELD;
}

static inline uint64_t f_frac(uint64_t x)
{
	return (x & FP_FRAC_MASK) | FP_HB;
}

static inline uint64_t f_clean(uint64_t x)
{
	return f_exp(x) ? x : 0;
}

static double fp_to_double(uint64_t x)
{
	int e = f_exp(x);
	double d;

	if (e == 0) return 0.0;
	d = ldexp((double)f_frac(x), e - FP_BIAS - FP_DBL_INT_BITS);
	return (x & FP_SIGN) ? -d : d;
}

double fp_ac_double(int i)
{
	uint64_t x = ac[i];

	if (!DBL) x &= FP_HI32;
	return fp_to_double(x);
}

static int fp_raise(int code)
{
	static const uint16_t enable[] = {
		0, 0, 0, FPS_FIC, FPS_FIV, FPS_FIU, FPS_FIUV
	};

	if (code >= FEC_ICVT && code <= FEC_UNDFV && !(fps & enable[code >> 1]))
		return 0;
	fps |= FPS_FER;
	fec = code;
	fea = inst_pc;
	if (!(fps & FPS_FID)) fp_trap = 1;
	return 1;
}

static void fp_setcc(uint64_t r, int v)
{
	fpN = (r & FP_SIGN) != 0;
	fpZ = f_exp(r) == 0;
	fpV = v;
	fpC = 0;
}

static uint16_t get_fps(void)
{
	return (fps & ~FPS_CC) |
	       (fpN << FPS_CC_N_SHIFT) |
	       (fpZ << FPS_CC_Z_SHIFT) |
	       (fpV << FPS_CC_V_SHIFT) |
	       (fpC << FPS_CC_C_SHIFT);
}

#pragma region ARITHMETIC

static void fp_norm(uint64_t *frac, int *exp)
{
	uint64_t f = *frac;
	int e = *exp;

	while (!(f & FP_NORM)) {
		f <<= 1;
		e--;
	}
	*frac = f;
	*exp = e;
}

static int fp_pack(uint64_t *res, int exp, uint64_t frac, int rnd)
{
	if (rnd && !TRUNC) {
		frac += DBL ? FP_RND_DBL : FP_RND_SNG;
		if (frac & FP_CARRY) {
			frac >>= 1;
			exp++;
		}
	}
	frac >>= FP_GUARD;
	*res = (*res & FP_SIGN) |
	       ((uint64_t)(exp & FP_EXP_FIELD) << FP_EXP_POS) |
	       (frac & FP_FRAC_MASK);
	if (exp > FP_EXP_FIELD) {
		if (!fp_raise(FEC_OVFLO)) *res = 0;
		return 1;
	}
	if (exp <= 0 && !fp_raise(FEC_UNFLO)) *res = 0;
	return 0;
}

static int fp_round_sng(uint64_t *x)
{
	uint64_t r = *x + FP_RND_CVT;

	if ((r ^ *x) & FP_SIGN) {
		r ^= FP_SIGN;
		*x = fp_raise(FEC_OVFLO) ? r : 0;
		return 1;
	}
	*x = r;
	return 0;
}

static int fp_add(uint64_t *fac, uint64_t src)
{
	uint64_t a = *fac, b = src, af, bf, t;
	int ae, be, diff;

	if ((a & ~FP_SIGN) < (b & ~FP_SIGN)) {
		t = a; a = b; b = t;
	}
	ae = f_exp(a);
	be = f_exp(b);
	if (ae == 0) {
		*fac = be ? b : 0;
		return 0;
	}
	*fac = a;
	if (be == 0) return 0;
	diff = ae - be;
	if (diff >= 60) return 0;

	af = f_frac(a) << FP_GUARD;
	bf = f_frac(b) << FP_GUARD;
	bf >>= diff;
	if ((a ^ b) & FP_SIGN) {
		af -= bf;
		if (af == 0) {
			*fac = 0;
			return 0;
		}
		fp_norm(&af, &ae);
	} else {
		af += bf;
		if (af & FP_CARRY) {
			af >>= 1;
			ae++;
		}
	}
	return fp_pack(fac, ae, af, 1);
}

static uint64_t fp_fracmul(uint64_t a, uint64_t b)
{
	uint64_t c = b << FP_GUARD;
	uint64_t a0 = a & FP_LO32, a1 = a >> 32;
	uint64_t c0 = c & FP_LO32, c1 = c >> 32;
	uint64_t p00 = a0 * c0, p01 = a0 * c1, p10 = a1 * c0, p11 = a1 * c1;
	uint64_t mid = (p00 >> 32) + (p01 & FP_LO32) + (p10 & FP_LO32);
	uint64_t lo = (p00 & FP_LO32) | (mid << 32);
	uint64_t hi = p11 + (p01 >> 32) + (p10 >> 32) + (mid >> 32);

	return (hi << 8) | (lo >> 56);
}

static int fp_mul(uint64_t *fac, uint64_t src)
{
	int ae = f_exp(*fac), be = f_exp(src);
	uint64_t frac;

	if (ae == 0 || be == 0) {
		*fac = 0;
		return 0;
	}
	ae += be - FP_BIAS;
	frac = fp_fracmul(f_frac(*fac), f_frac(src));
	*fac ^= src;
	if (!(frac & FP_NORM)) {
		frac <<= 1;
		ae--;
	}
	return fp_pack(fac, ae, frac, 1);
}

static int fp_div(uint64_t *fac, uint64_t src)
{
	int ae = f_exp(*fac), be = f_exp(src), count, i;
	uint64_t n, d, quo = 0, bit;

	if (ae == 0) {
		*fac = 0;
		return 0;
	}
	n = f_frac(*fac) << FP_GUARD;
	d = f_frac(src) << FP_GUARD;
	ae = ae - be + FP_BIAS + 1;
	*fac ^= src;

	if (DBL) {
		count = FP_GUARD + 56;
		bit = 1;
	} else {
		count = FP_GUARD + 24;
		bit = 1ULL << 32;
	}
	for (i = count; i > 0 && n != 0; i--) {
		quo <<= 1;
		if (n >= d) {
			n -= d;
			quo |= bit;
		}
		n <<= 1;
	}
	if (i > 0) quo <<= i;

	if (!(quo & FP_NORM)) {
		quo <<= 1;
		ae--;
	}
	return fp_pack(fac, ae, quo, 1);
}

static int fp_mod(uint64_t *fac, uint64_t src, uint64_t *fra)
{
	int ae = f_exp(*fac), be = f_exp(src), n, fe;
	uint64_t frac, mask, ff;

	if (ae == 0 || be == 0) {
		*fra = 0;
		*fac = 0;
		return 0;
	}
	ae += be - FP_BIAS;
	frac = fp_fracmul(f_frac(*fac), f_frac(src));
	*fac ^= src;
	*fra = *fac;
	if (!(frac & FP_NORM)) {
		frac <<= 1;
		ae--;
	}

	if (ae <= FP_BIAS) {
		*fac = 0;
		return fp_pack(fra, ae, frac, 1);
	}
	if (ae > FP_BIAS + (DBL ? FP_DBL_INT_BITS : FP_SNG_INT_BITS)) {
		*fra = 0;
		return fp_pack(fac, ae, frac, 0);
	}
	n = ae - FP_BIAS;
	mask = FP_GUARD_MASK >> n;
	ff = frac & mask;
	if (ff == 0) {
		*fra = 0;
	} else {
		ff <<= n;
		fe = FP_BIAS;
		fp_norm(&ff, &fe);
		fp_pack(fra, fe, ff, 1);
	}
	return fp_pack(fac, ae, frac & ~mask, 0);
}

#pragma endregion
#pragma region OPERANDS

static int fp_getea(int mode, int reg, int len)
{
	fp_reg = -1;
	fp_imm = 0;
	if (mode == PDP11_MODE_DIRECT) {
		if (reg >= FP_NUM_AC) {
			fp_raise(FEC_OP);
			return 0;
		}
		fp_reg = reg;
		return 1;
	}
	if (mode == PDP11_MODE_AUTOINC && reg == PDP11_PC_REG) {
		fp_imm = 1;
		ea = PC;
		PC += PDP11_WORD_SIZE;
		return 1;
	}
	getops(mode, reg, len);
	return 1;
}

static int fp_read(int len, uint64_t *out)
{
	uint64_t x;

	if (fp_reg >= 0) {
		x = ac[fp_reg];
		*out = len == FP_DOUBLE_BYTES ? x : x & FP_HI32;
		return 1;
	}
	x = (uint64_t)rdw(ea) << 48;
	if (!fp_imm) {
		x |= (uint64_t)rdw(ea + 2) << 32;
		if (len == FP_DOUBLE_BYTES)
			x |= (uint64_t)rdw(ea + 4) << 16 | rdw(ea + 6);
	}
	if ((x & FP_SIGN) && f_exp(x) == 0 && fp_raise(FEC_UNDFV))
		return 0;
	*out = x;
	return 1;
}

static void fp_write(int len, uint64_t x)
{
	if (fp_reg >= 0) {
		ac[fp_reg] = len == FP_DOUBLE_BYTES ? x :
		    (ac[fp_reg] & FP_LO32) | (x & FP_HI32);
		return;
	}
	wrw(ea, (uint16_t)(x >> 48));
	if (fp_imm) return;
    wrw(ea + 2, (uint16_t)(x >> 32));
    if (len == FP_DOUBLE_BYTES) {
        wrw(ea + 4, (uint16_t)(x >> 16));
        wrw(ea + 6, (uint16_t)x);
    }
}

static inline uint64_t acget(int a)
{
	return DBL ? ac[a] : ac[a] & FP_HI32;
}

static inline void acput(int a, uint64_t x)
{
	ac[a] = DBL ? x : (ac[a] & FP_LO32) | (x & FP_HI32);
}

static uint32_t int_read(int dm, int dr, int len)
{
	uint32_t x;

	if (dm == PDP11_MODE_DIRECT) return (uint32_t)R[dr] << 16;
	if (dm == PDP11_MODE_AUTOINC && dr == PDP11_PC_REG) {
		ea = PC;
		PC += PDP11_WORD_SIZE;
		return (uint32_t)rdw(ea) << 16;
	}
	getops(dm, dr, len);
	x = (uint32_t)rdw(ea) << 16;
	if (len == INT_LONG_BYTES) x |= rdw(ea + 2);
	return x;
}

static void int_write(int dm, int dr, int len, uint32_t x)
{
	if (dm == PDP11_MODE_DIRECT) {
		R[dr] = x >> 16;
		return;
	}
	if (dm == PDP11_MODE_AUTOINC && dr == PDP11_PC_REG) {
		ea = PC;
		PC += PDP11_WORD_SIZE;
		wrw(ea, x >> 16);
		return;
	}
	getops(dm, dr, len);
	wrw(ea, x >> 16);
	if (len == INT_LONG_BYTES) wrw(ea + 2, x);
}

#pragma endregion

enum {
	FPK_LDFPS, FPK_STFPS, FPK_STST, FPK_CLRF, FPK_TSTF, FPK_ABSF, FPK_NEGF,
	FPK_LDF, FPK_STF, FPK_ADDF, FPK_SUBF, FPK_MULF, FPK_DIVF, FPK_MODF,
	FPK_CMPF, FPK_LDCDF, FPK_STCFD, FPK_LDEXP, FPK_STEXP, FPK_LDCIF,
	FPK_STCFI, FPK_CTRL, FPK_ILL
};

FORCE_INLINE void fstep_do(uint16_t ir, int kind)
{
	int a = (ir >> FP_IR_AC_SHIFT) & FP_IR_AC_MASK;
	int dm = (ir >> FP_IR_DM_SHIFT) & FP_IR_DM_MASK;
	int dr = ir & FP_IR_DR_MASK;
	int lenf = DBL ? FP_DOUBLE_BYTES : FP_SINGLE_BYTES;
	int lenc = DBL ? FP_SINGLE_BYTES : FP_DOUBLE_BYTES;
	uint64_t f, s, r;
	int v;

	switch (kind) {
	case FPK_LDFPS: {
		uint16_t w;

		getop(dm, dr, 0);
		w = load(0) & FPS_RW;
		fps = w & ~FPS_CC;
		fpN = (w >> FPS_CC_N_SHIFT) & 1;
		fpZ = (w >> FPS_CC_Z_SHIFT) & 1;
		fpV = (w >> FPS_CC_V_SHIFT) & 1;
		fpC = (w >> FPS_CC_C_SHIFT) & 1;
		return;
	}
	case FPK_STFPS:
		getop(dm, dr, 0);
		store(get_fps(), 0);
		return;
	case FPK_STST:
		if (dm == PDP11_MODE_DIRECT) {
			R[dr] = fec;
			return;
		}
		if (dm == PDP11_MODE_AUTOINC && dr == PDP11_PC_REG) {
			ea = PC;
			PC += PDP11_WORD_SIZE;
			wrw(ea, fec);
			return;
		}
		getops(dm, dr, INT_LONG_BYTES);
		wrw(ea, fec);
		wrw(ea + PDP11_WORD_SIZE, fea);
		return;
	case FPK_CLRF:
		if (!fp_getea(dm, dr, lenf)) return;
		fp_write(lenf, 0);
		fp_setcc(0, 0);
		return;
	case FPK_TSTF:
		if (!fp_getea(dm, dr, lenf) || !fp_read(lenf, &s)) return;
		fp_setcc(s, 0);
		return;
	case FPK_ABSF:
		if (!fp_getea(dm, dr, lenf) || !fp_read(lenf, &s)) return;
		if (f_exp(s) == 0) s = 0;
		else s &= ~FP_SIGN;
		fp_write(lenf, s);
		fp_setcc(s, 0);
		return;
	case FPK_NEGF:
		if (!fp_getea(dm, dr, lenf) || !fp_read(lenf, &s)) return;
		if (f_exp(s) == 0) s = 0;
		else s ^= FP_SIGN;
		fp_write(lenf, s);
		fp_setcc(s, 0);
		return;
	case FPK_LDF:
		if (!fp_getea(dm, dr, lenf) || !fp_read(lenf, &s)) return;
		acput(a, s);
		fp_setcc(s, 0);
		return;
	case FPK_STF:
		f = acget(a);
		if (!fp_getea(dm, dr, lenf)) return;
		fp_write(lenf, f);
		return;
	case FPK_ADDF:
		if (!fp_getea(dm, dr, lenf) || !fp_read(lenf, &s)) return;
		f = acget(a);
		v = fp_add(&f, s);
		acput(a, f);
		fp_setcc(f, v);
		return;
	case FPK_SUBF:
		if (!fp_getea(dm, dr, lenf) || !fp_read(lenf, &s)) return;
		f = acget(a);
		if (f_exp(s) != 0) s ^= FP_SIGN;
		v = fp_add(&f, s);
		acput(a, f);
		fp_setcc(f, v);
		return;
	case FPK_MULF:
		if (!fp_getea(dm, dr, lenf) || !fp_read(lenf, &s)) return;
		f = acget(a);
		v = fp_mul(&f, s);
		acput(a, f);
		fp_setcc(f, v);
		return;
	case FPK_DIVF:
		if (!fp_getea(dm, dr, lenf) || !fp_read(lenf, &s)) return;
		if (f_exp(s) == 0) {
			fp_raise(FEC_DZRO);
			return;
		}
		f = acget(a);
		v = fp_div(&f, s);
		acput(a, f);
		fp_setcc(f, v);
		return;
	case FPK_MODF:
		if (!fp_getea(dm, dr, lenf) || !fp_read(lenf, &s)) return;
		f = acget(a);
		v = fp_mod(&f, s, &r);
		acput(a | 1, f);
		acput(a, r);
		fp_setcc(r, v);
		return;
	case FPK_CMPF:
		if (!fp_getea(dm, dr, lenf) || !fp_read(lenf, &s)) return;
		f = f_clean(acget(a));
		s = f_clean(s);
		fpV = fpC = 0;
		if (s == f) {
			fpN = 0;
			fpZ = 1;
			if (s == 0) acput(a, 0);
		} else {
			fpN = (s & FP_SIGN) != 0;
			fpZ = 0;
			if (!((s ^ f) & FP_SIGN) && f != 0 && s < f)
				fpN ^= 1;
		}
		return;
	case FPK_LDCDF:
		if (!fp_getea(dm, dr, lenc) || !fp_read(lenc, &s)) return;
		s = f_clean(s);
		v = 0;
		if ((fps & (FPS_FD | FPS_FT)) == 0) v = fp_round_sng(&s);
		acput(a, s);
		fp_setcc(s, v);
		return;
	case FPK_STCFD:
		f = f_clean(acget(a));
		v = 0;
		if ((fps & (FPS_FD | FPS_FT)) == FPS_FD) v = fp_round_sng(&f);
		if (!fp_getea(dm, dr, lenc)) return;
		fp_write(lenc, f);
		fp_setcc(f, v);
		return;
	case FPK_LDEXP: {
		uint16_t e;

		getop(dm, dr, 0);
		e = load(0);
		f = (acget(a) & ~((uint64_t)FP_EXP_FIELD << FP_EXP_POS)) |
		    ((uint64_t)((e + FP_BIAS) & FP_EXP_FIELD) << FP_EXP_POS);
		v = 0;
		if (e > 0177 && e <= 0177600) {
			if (e < 0100000) {
				if (!fp_raise(FEC_OVFLO)) f = 0;
				v = 1;
			} else if (!fp_raise(FEC_UNFLO)) {
				f = 0;
			}
		}
		acput(a, f);
		fp_setcc(f, v);
		return;
	}
	case FPK_STEXP: {
		uint16_t e = (f_exp(ac[a]) - FP_BIAS) & 0177777;

		fpN = e >> 15;
		fpZ = e == 0;
		fpV = fpC = 0;
		fN = fpN; fZ = fpZ; fV = fC = 0;
		getop(dm, dr, 0);
		store(e, 0);
		return;
	}
	case FPK_LDCIF: {
		int len = LNG ? INT_LONG_BYTES : INT_SHORT_BYTES;
		uint32_t x = int_read(dm, dr, len);
		int sign, e, i;

		f = 0;
		if (x) {
			sign = x >> 31;
			if (sign) x = 0u - x;
			for (i = 0; !(x & 0x80000000u); i++) x <<= 1;
			e = (LNG ? FP_BIAS + 32 : FP_BIAS + 16) - i;
			f = ((uint64_t)sign << 63) | ((uint64_t)e << FP_EXP_POS) |
			    (((uint64_t)x << 24) & FP_FRAC_MASK);
			if ((fps & (FPS_FD | FPS_FT)) == 0) fp_round_sng(&f);
		}
		acput(a, f);
		fp_setcc(f, 0);
		return;
	}
	case FPK_STCFI: {
		int len = LNG ? INT_LONG_BYTES : INT_SHORT_BYTES;
		int sign = (ac[a] & FP_SIGN) != 0, e = f_exp(ac[a]);
		int top = LNG ? FP_BIAS + 32 : FP_BIAS + 16;
		uint32_t x = 0, limit;
		int c = 0;

		f = f_frac(acget(a));
		if (e > top) {
			c = 1;
		} else if (e > FP_BIAS) {
			x = (uint32_t)(f >> (FP_CVT_JUSTIFY + top - e));
			if (!LNG) x &= ~0177777u;
			if (LNG) limit = sign ? 0x80000001u : 0x80000000u;
			else limit = sign ? 0x80010000u : 0x80000000u;
			if (x >= limit) {
				x = 0;
				c = 1;
			} else if (sign) {
				x = 0u - x;
			}
		}
		fpN = x >> 31;
		fpZ = x == 0;
		fpV = 0;
		fpC = c;
		fN = fpN; fZ = fpZ; fV = 0; fC = c;
		if (c) fp_raise(FEC_ICVT);
		int_write(dm, dr, len, x);
		return;
	}
	case FPK_CTRL:
		switch (ir) {
		case OP_CFCC: fN = fpN; fZ = fpZ; fV = fpV; fC = fpC; return;
		case OP_SETF: fps &= ~FPS_FD; return;
		case OP_SETI: fps &= ~FPS_FL; return;
		case OP_SETD: fps |= FPS_FD; return;
		case OP_SETL: fps |= FPS_FL; return;
		}
		fp_raise(FEC_OP);
		return;
	case FPK_ILL:
		fp_raise(FEC_OP);
		return;
	}
}

#if USE_COMPUTED_GOTO

static void fstep_exec(uint16_t ir)
{
	static void *dispatch_tbl[64];

	if (UNLIKELY(!dispatch_tbl[0])) {
		int i;

		for (i = 0; i < 64; i++) {
			uint16_t op = (uint16_t)(((unsigned)OP_CFCC & ~0x0fffu) |
			                         ((unsigned)i << 6));

			switch (op & FP_OP_MASK_GROUP1) {
			case OP_LDFPS: dispatch_tbl[i] = &&L_LDFPS; continue;
			case OP_STFPS: dispatch_tbl[i] = &&L_STFPS; continue;
			case OP_STST:  dispatch_tbl[i] = &&L_STST;  continue;
			case OP_CLRF:  dispatch_tbl[i] = &&L_CLRF;  continue;
			case OP_TSTF:  dispatch_tbl[i] = &&L_TSTF;  continue;
			case OP_ABSF:
			case OP_NEGF:
				dispatch_tbl[i] = (op & FP_IR_NEG_BIT) ? &&L_NEGF : &&L_ABSF;
				continue;
			}

			switch (op & FP_OP_MASK_GROUP2) {
			case OP_LDF:   dispatch_tbl[i] = &&L_LDF;   continue;
			case OP_STF:   dispatch_tbl[i] = &&L_STF;   continue;
			case OP_ADDF:  dispatch_tbl[i] = &&L_ADDF;  continue;
			case OP_SUBF:  dispatch_tbl[i] = &&L_SUBF;  continue;
			case OP_MULF:  dispatch_tbl[i] = &&L_MULF;  continue;
			case OP_DIVF:  dispatch_tbl[i] = &&L_DIVF;  continue;
			case OP_MODF:  dispatch_tbl[i] = &&L_MODF;  continue;
			case OP_CMPF:  dispatch_tbl[i] = &&L_CMPF;  continue;
			case OP_LDCDF: dispatch_tbl[i] = &&L_LDCDF; continue;
			case OP_STCFD: dispatch_tbl[i] = &&L_STCFD; continue;
			case OP_LDEXP: dispatch_tbl[i] = &&L_LDEXP; continue;
			case OP_STEXP: dispatch_tbl[i] = &&L_STEXP; continue;
			case OP_LDCIF: dispatch_tbl[i] = &&L_LDCIF; continue;
			case OP_STCFI: dispatch_tbl[i] = &&L_STCFI; continue;
			}

			if (op == (uint16_t)((unsigned)OP_CFCC & ~0x3fu) ||
			    op == (uint16_t)((unsigned)OP_SETF & ~0x3fu) ||
			    op == (uint16_t)((unsigned)OP_SETI & ~0x3fu) ||
			    op == (uint16_t)((unsigned)OP_SETD & ~0x3fu) ||
			    op == (uint16_t)((unsigned)OP_SETL & ~0x3fu))
				dispatch_tbl[i] = &&L_CTRL;
			else
				dispatch_tbl[i] = &&L_ILL;
		}
	}

	goto *dispatch_tbl[(ir >> 6) & 077];

L_LDFPS: fstep_do(ir, FPK_LDFPS); return;
L_STFPS: fstep_do(ir, FPK_STFPS); return;
L_STST:  fstep_do(ir, FPK_STST);  return;
L_CLRF:  fstep_do(ir, FPK_CLRF);  return;
L_TSTF:  fstep_do(ir, FPK_TSTF);  return;
L_ABSF:  fstep_do(ir, FPK_ABSF);  return;
L_NEGF:  fstep_do(ir, FPK_NEGF);  return;
L_LDF:   fstep_do(ir, FPK_LDF);   return;
L_STF:   fstep_do(ir, FPK_STF);   return;
L_ADDF:  fstep_do(ir, FPK_ADDF);  return;
L_SUBF:  fstep_do(ir, FPK_SUBF);  return;
L_MULF:  fstep_do(ir, FPK_MULF);  return;
L_DIVF:  fstep_do(ir, FPK_DIVF);  return;
L_MODF:  fstep_do(ir, FPK_MODF);  return;
L_CMPF:  fstep_do(ir, FPK_CMPF);  return;
L_LDCDF: fstep_do(ir, FPK_LDCDF); return;
L_STCFD: fstep_do(ir, FPK_STCFD); return;
L_LDEXP: fstep_do(ir, FPK_LDEXP); return;
L_STEXP: fstep_do(ir, FPK_STEXP); return;
L_LDCIF: fstep_do(ir, FPK_LDCIF); return;
L_STCFI: fstep_do(ir, FPK_STCFI); return;
L_CTRL:  fstep_do(ir, FPK_CTRL);  return;
L_ILL:   fstep_do(ir, FPK_ILL);   return;
}

#else

static void fstep_exec(uint16_t ir)
{
	switch (ir & FP_OP_MASK_GROUP1) {
	case OP_LDFPS: fstep_do(ir, FPK_LDFPS); return;
	case OP_STFPS: fstep_do(ir, FPK_STFPS); return;
	case OP_STST:  fstep_do(ir, FPK_STST);  return;
	case OP_CLRF:  fstep_do(ir, FPK_CLRF);  return;
	case OP_TSTF:  fstep_do(ir, FPK_TSTF);  return;
	case OP_ABSF: case OP_NEGF:
		fstep_do(ir, (ir & FP_IR_NEG_BIT) ? FPK_NEGF : FPK_ABSF);
		return;
	}

	switch (ir & FP_OP_MASK_GROUP2) {
	case OP_LDF:   fstep_do(ir, FPK_LDF);   return;
	case OP_STF:   fstep_do(ir, FPK_STF);   return;
	case OP_ADDF:  fstep_do(ir, FPK_ADDF);  return;
	case OP_SUBF:  fstep_do(ir, FPK_SUBF);  return;
	case OP_MULF:  fstep_do(ir, FPK_MULF);  return;
	case OP_DIVF:  fstep_do(ir, FPK_DIVF);  return;
	case OP_MODF:  fstep_do(ir, FPK_MODF);  return;
	case OP_CMPF:  fstep_do(ir, FPK_CMPF);  return;
	case OP_LDCDF: fstep_do(ir, FPK_LDCDF); return;
	case OP_STCFD: fstep_do(ir, FPK_STCFD); return;
	case OP_LDEXP: fstep_do(ir, FPK_LDEXP); return;
	case OP_STEXP: fstep_do(ir, FPK_STEXP); return;
	case OP_LDCIF: fstep_do(ir, FPK_LDCIF); return;
	case OP_STCFI: fstep_do(ir, FPK_STCFI); return;
	}

	fstep_do(ir, FPK_CTRL);
}

#endif

static void fstep_traced(uint16_t ir)
{
	char text[96] = "";
	uint16_t at = PC - PDP11_WORD_SIZE;

	disasm(at, text, sizeof text);

	fstep_exec(ir);

	tr_line("[fpu] %06o: %-22o %-28s "
		"ac0=%-5g ac1=%-5g ac2=%-5g ac3=%-5g "
		"fps=%06o %s/%s cc=%c%c%c%c%s",
		at, ir, text, fp_ac_double(0), fp_ac_double(1),
		fp_ac_double(2), fp_ac_double(3), get_fps(),
		DBL ? "double" : "float", LNG ? "long" : "int",
		fpN ? 'N' : '-', fpZ ? 'Z' : '-', fpV ? 'V' : '-',
		fpC ? 'C' : '-', fp_trap ? " TRAP" : "");
}

void fstep(uint16_t ir)
{
	fp_trap = 0;
	if (UNLIKELY(trace & TR_FPU))
		fstep_traced(ir);
	else
		fstep_exec(ir);
	if (UNLIKELY(fp_trap)) {
		fp_trap = 0;
		trap_sig(V4_SIGFPT);
	}
}