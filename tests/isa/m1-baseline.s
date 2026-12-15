# SPDX-License-Identifier: GPL-3.0-or-later
# The instructions of an Apple M1 that the Cortex-A77/A55 lacks, which isa_compat does in
# software (tests/isa/run.sh).
eor3 v0.16b, v1.16b, v2.16b, v3.16b
bcax v0.16b, v1.16b, v2.16b, v3.16b
rax1 v0.2d, v1.2d, v2.2d
xar v0.2d, v1.2d, v2.2d, #13
frint32z s0, s1
frint32x d0, d1
frint64z s0, s4
frint64x d0, d4
frint32z v0.4s, v1.4s
frint32x v0.2s, v4.2s
frint64x v0.2d, v1.2d
frint64z v0.2d, v4.2d
frint32x s0, s5
fmlal v0.4s, v1.4h, v2.4h
fmlal2 v0.4s, v1.4h, v2.4h
fmlsl v0.2s, v1.2h, v2.2h
fmlsl2 v0.4s, v1.4h, v2.4h
fmlal v0.4s, v1.4h, v2.h[5]
fmlal2 v0.2s, v1.2h, v2.h[7]
fmlsl v0.4s, v1.4h, v2.h[3]
fmlsl2 v0.4s, v1.4h, v2.h[1]
fmlal v3.4s, v1.4h, v15.h[6]
fcmla v0.4s, v1.4s, v2.4s, #0
fcmla v0.4s, v1.4s, v2.4s, #90
fcmla v0.4s, v1.4s, v2.4s, #180
fcmla v0.4s, v1.4s, v2.4s, #270
fcmla v0.8h, v1.8h, v2.8h, #90
fcmla v0.4h, v1.4h, v2.4h, #180
fcmla v0.2d, v1.2d, v2.2d, #270
fcmla v0.2s, v1.2s, v2.2s, #0
fcadd v0.4s, v1.4s, v2.4s, #90
fcadd v0.4s, v1.4s, v2.4s, #270
fcadd v0.8h, v1.8h, v2.8h, #90
fcadd v0.2d, v1.2d, v2.2d, #270
fcadd v0.4h, v1.4h, v2.4h, #270
fcmla v0.4s, v1.4s, v2.s[1], #90
fcmla v0.8h, v1.8h, v2.h[3], #270
fcmla v0.4h, v1.4h, v2.h[1], #0
fcmla v0.4s, v1.4s, v2.s[0], #180
cfinv
rmif x1, #5, #10
rmif x2, #63, #15
setf8 w1
setf16 w1
setf8 w3
axflag
xaflag
ldapur x0, [x5, #-8]
ldapurb w0, [x5, #3]
ldapursb x0, [x5, #5]
ldapursb w0, [x5, #5]
ldapurh w0, [x5, #-2]
ldapursh x0, [x5, #6]
ldapursw x0, [x5, #12]
ldapur w0, [x5, #1]
stlur x2, [x5, #16]
stlurb w2, [x5, #-1]
stlurh w2, [x5, #22]
stlur w2, [x5, #25]
sb
msr dit, #1
mrs x0, dit
