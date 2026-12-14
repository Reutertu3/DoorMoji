// Fade of 8 RGB565 pixels at a time with the SIMD instructions (PIE) of the ESP32-S3; seq.c (dm_fade8) calls it.
// void dm_fade8_s3(uint16_t *o, const uint16_t *f, const uint16_t *g, int n8, unsigned a)
// o, f and g are 16-byte aligned; n8 groups of 8 pixels; a is 0 to 32. For each channel:
// c = cf + (((cg - cf) * a) >> 5), the shift arithmetic. board.c checks the result against the same formula in C.
// The channels come out of the 16-bit lanes with 32-bit shifts: the bits that cross into the other lane are masked.

    .text
    .align  4
    .global dm_fade8_s3
    .type   dm_fade8_s3,@function
dm_fade8_s3:
    entry   a1, 32
    movi    a8, 31
    slli    a9, a8, 16
    or      a8, a8, a9               // 0x001F001F: blue, and red after its shift
    ee.movi.32.q q5, a8, 0
    ee.movi.32.q q5, a8, 1
    ee.movi.32.q q5, a8, 2
    ee.movi.32.q q5, a8, 3
    movi    a8, 63
    slli    a9, a8, 16
    or      a8, a8, a9               // 0x003F003F: green after its shift
    ee.movi.32.q q6, a8, 0
    ee.movi.32.q q6, a8, 1
    ee.movi.32.q q6, a8, 2
    ee.movi.32.q q6, a8, 3
    slli    a9, a6, 16
    or      a8, a6, a9               // alpha in each lane
    ee.movi.32.q q7, a8, 0
    ee.movi.32.q q7, a8, 1
    ee.movi.32.q q7, a8, 2
    ee.movi.32.q q7, a8, 3
    loopnez a5, .Lend
        ee.vld.128.ip   q0, a3, 16   // old picture
        ee.vld.128.ip   q1, a4, 16   // new picture
        ssai    5
        // blue -> q2
        ee.andq         q2, q0, q5
        ee.andq         q3, q1, q5
        ee.vsubs.s16    q3, q3, q2
        ee.vmul.s16     q3, q3, q7
        ee.vadds.s16    q2, q2, q3
        // green
        ee.vsr.32       q3, q0
        ee.andq         q3, q3, q6
        ee.vsr.32       q4, q1
        ee.andq         q4, q4, q6
        ee.vsubs.s16    q4, q4, q3
        ee.vmul.s16     q4, q4, q7
        ee.vadds.s16    q3, q3, q4
        ee.vsl.32       q3, q3
        ee.orq          q2, q2, q3
        // red
        ssai    11
        ee.vsr.32       q3, q0
        ee.andq         q3, q3, q5
        ee.vsr.32       q4, q1
        ee.andq         q4, q4, q5
        ee.vsubs.s16    q4, q4, q3
        ssai    5
        ee.vmul.s16     q4, q4, q7
        ee.vadds.s16    q3, q3, q4
        ssai    11
        ee.vsl.32       q3, q3
        ee.orq          q2, q2, q3
        ee.vst.128.ip   q2, a2, 16
.Lend:
    retw.n
    .size dm_fade8_s3, . - dm_fade8_s3
