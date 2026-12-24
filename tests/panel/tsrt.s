.globl _addr, _ult, _delay, _nap
.globl _buserr, _tfork, _ppid
.globl _putspot, _callat

_addr:
	mov	2(sp),r0
	rts	pc

_ult:
	cmp	2(sp),4(sp)
	blo	1f
	clr	r0
	rts	pc
1:	mov	$1,r0
	rts	pc

_delay:
	mov	$5,r0
1:	mov	$35000.,r1
	sob	r1,.
	dec	r0
	bne	1b
	rts	pc

_nap:
	mov	$5000.,r0
	sob	r0,.
	rts	pc

_buserr:
	sys	48.; 10.; 1f
	tst	*$1
1:	add	$4,sp
	rts	pc

_tfork:
	sys	2.
	br	1f
	bec	2f
	mov	$-1,r0
2:	rts	pc
1:	mov	r0,_ppid
	clr	r0
	rts	pc

.data
_ppid:	0
.text

spot:
	mov	$5,r0
1:	mov	$35000.,r1
	sob	r1,.
	sob	r0,1b
	rts	pc
spotend:

_putspot:
	mov	$spot,r0
	mov	2(sp),r1
1:	mov	(r0)+,(r1)+
	cmp	r0,$spotend
	blo	1b
	rts	pc

_callat:
	jmp	*2(sp)