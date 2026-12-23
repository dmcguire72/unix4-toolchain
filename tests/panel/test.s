.globl _addr, _ult, _delay, _nap
.globl _getswit, _buserr, _xsleep
.globl _xfork, _xwait, _xkill, _xread, _xwrite
.globl _setbrk, _putspot, _callat
.globl _emthit, _catch_emt, _clear_emt, _kill_parent

rti = 2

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

_getswit:
	sys	38.
	rts	pc

_buserr:
	sys	48.; 10.; 1f
	tst	*$1
1:	add	$4,sp
	rts	pc

_xsleep:
	mov	2(sp),r0
	sys	35.
	rts	pc

_xfork:
	sys	2.
	br	1f
	bec	2f
	mov	$-1,r0
2:	rts	pc
1:	mov	r0,_ppid
	clr	r0
	rts	pc

_onemt:
	mov	$1,_emthit
	rti

_catch_emt:
	clr	_emthit
	sys	48.; 7.; _onemt
	rts	pc

_clear_emt:
	sys	48.; 7.; 0
	rts	pc

_kill_parent:
	mov	_ppid,r0
	sys	37.; 7.
	rts	pc

.data
_emthit: 0
_ppid:	0
.text

_xwait:
	sys	7.
	bec	1f
	mov	$-1,r0
1:	rts	pc

_xkill:
	mov	2(sp),r0
	mov	4(sp),0f
	sys	0; 9f
	bec	1f
	mov	$-1,r0
	rts	pc
1:	clr	r0
	rts	pc
.data
9:	sys	37.; 0: 0
.text

_xread:
	mov	2(sp),r0
	mov	4(sp),0f
	mov	6(sp),0f+2
	sys	0; 9f
	bec	1f
	mov	$-1,r0
1:	rts	pc
.data
9:	sys	3.; 0: 0; 0
.text

_xwrite:
	mov	2(sp),r0
	mov	4(sp),0f
	mov	6(sp),0f+2
	sys	0; 9f
	bec	1f
	mov	$-1,r0
1:	rts	pc
.data
9:	sys	4.; 0: 0; 0
.text

_setbrk:
	mov	2(sp),0f
	sys	0; 9f
	bec	1f
	mov	$-1,r0
	rts	pc
1:	clr	r0
	rts	pc
.data
9:	sys	17.; 0: 0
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