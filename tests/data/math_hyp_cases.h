/*
 * Hard cases of lightc's math functions, written by "build/math-sweep -c"
 * with the names below: do not edit, regenerate. A suite of tests/
 * includes it through tests/math_cases.h. Each line is CASE_<kind>(name,
 * inputs..., result), the bits of each value. The result is the host
 * libm's, glibc 2.41 here; or lightc's rule where C leaves it open; or,
 * for a function that tools/math-sweep.c has a reference for, the
 * correctly rounded result by the reference, the host's long double
 * function. A NaN is written as the default quiet NaN, which stands for
 * any quiet NaN, but under the rule NAN_BITS. tools/math-sweep.c lists
 * the inputs and the rules.
 *
 * Names: tanhf erff log1pf expm1f powf
 */

/* tanhf: float(float), NAN_QUIET */
CASE_F_F(tanhf, 0x00000000, 0x00000000) /* 0: 0 */
CASE_F_F(tanhf, 0x80000000, 0x80000000) /* -0: -0 */
CASE_F_F(tanhf, 0x7f800000, 0x3f800000) /* inf: 1 */
CASE_F_F(tanhf, 0xff800000, 0xbf800000) /* -inf: -1 */
CASE_F_F(tanhf, 0x7fc00000, 0x7fc00000) /* nan: nan */
CASE_F_F(tanhf, 0xffc00000, 0x7fc00000) /* -nan: nan */
CASE_F_F(tanhf, 0x7fc00001, 0x7fc00000) /* nan: nan */
CASE_F_F(tanhf, 0xffc00001, 0x7fc00000) /* -nan: nan */
CASE_F_F(tanhf, 0x7fffffff, 0x7fc00000) /* nan: nan */
CASE_F_F(tanhf, 0xffffffff, 0x7fc00000) /* -nan: nan */
CASE_F_F(tanhf, 0x7f800001, 0x7fc00000) /* nan: nan */
CASE_F_F(tanhf, 0xff800001, 0x7fc00000) /* -nan: nan */
CASE_F_F(tanhf, 0x7fbfffff, 0x7fc00000) /* nan: nan */
CASE_F_F(tanhf, 0xffbfffff, 0x7fc00000) /* -nan: nan */
CASE_F_F(tanhf, 0x00000001, 0x00000001) /* 1.40129846e-45: 1.40129846e-45 */
CASE_F_F(tanhf, 0x80000001, 0x80000001) /* -1.40129846e-45: -1.40129846e-45 */
CASE_F_F(tanhf, 0x00000002, 0x00000002) /* 2.80259693e-45: 2.80259693e-45 */
CASE_F_F(tanhf, 0x80000002, 0x80000002) /* -2.80259693e-45: -2.80259693e-45 */
CASE_F_F(tanhf, 0x00000003, 0x00000003) /* 4.20389539e-45: 4.20389539e-45 */
CASE_F_F(tanhf, 0x80000003, 0x80000003) /* -4.20389539e-45: -4.20389539e-45 */
CASE_F_F(tanhf, 0x003fffff, 0x003fffff) /* 5.87747035e-39: 5.87747035e-39 */
CASE_F_F(tanhf, 0x803fffff, 0x803fffff) /* -5.87747035e-39: -5.87747035e-39 */
CASE_F_F(tanhf, 0x00400000, 0x00400000) /* 5.87747175e-39: 5.87747175e-39 */
CASE_F_F(tanhf, 0x80400000, 0x80400000) /* -5.87747175e-39: -5.87747175e-39 */
CASE_F_F(tanhf, 0x007fffff, 0x007fffff) /* 1.17549421e-38: 1.17549421e-38 */
CASE_F_F(tanhf, 0x807fffff, 0x807fffff) /* -1.17549421e-38: -1.17549421e-38 */
CASE_F_F(tanhf, 0x00800000, 0x00800000) /* 1.17549435e-38: 1.17549435e-38 */
CASE_F_F(tanhf, 0x80800000, 0x80800000) /* -1.17549435e-38: -1.17549435e-38 */
CASE_F_F(tanhf, 0x00800001, 0x00800001) /* 1.17549449e-38: 1.17549449e-38 */
CASE_F_F(tanhf, 0x80800001, 0x80800001) /* -1.17549449e-38: -1.17549449e-38 */
CASE_F_F(tanhf, 0x00ffffff, 0x00ffffff) /* 2.35098856e-38: 2.35098856e-38 */
CASE_F_F(tanhf, 0x80ffffff, 0x80ffffff) /* -2.35098856e-38: -2.35098856e-38 */
CASE_F_F(tanhf, 0x01000000, 0x01000000) /* 2.3509887e-38: 2.3509887e-38 */
CASE_F_F(tanhf, 0x81000000, 0x81000000) /* -2.3509887e-38: -2.3509887e-38 */
CASE_F_F(tanhf, 0x3e800000, 0x3e7acbf5) /* 0.25: 0.244918659 */
CASE_F_F(tanhf, 0xbe800000, 0xbe7acbf5) /* -0.25: -0.244918659 */
CASE_F_F(tanhf, 0x3effffff, 0x3eec9a9e) /* 0.49999997: 0.462117136 */
CASE_F_F(tanhf, 0xbeffffff, 0xbeec9a9e) /* -0.49999997: -0.462117136 */
CASE_F_F(tanhf, 0x3f000000, 0x3eec9a9f) /* 0.5: 0.462117165 */
CASE_F_F(tanhf, 0xbf000000, 0xbeec9a9f) /* -0.5: -0.462117165 */
CASE_F_F(tanhf, 0x3f000001, 0x3eec9aa0) /* 0.50000006: 0.462117195 */
CASE_F_F(tanhf, 0xbf000001, 0xbeec9aa0) /* -0.50000006: -0.462117195 */
CASE_F_F(tanhf, 0x3f3fffff, 0x3f22991f) /* 0.74999994: 0.635148942 */
CASE_F_F(tanhf, 0xbf3fffff, 0xbf22991f) /* -0.74999994: -0.635148942 */
CASE_F_F(tanhf, 0x3f400000, 0x3f22991f) /* 0.75: 0.635148942 */
CASE_F_F(tanhf, 0xbf400000, 0xbf22991f) /* -0.75: -0.635148942 */
CASE_F_F(tanhf, 0x3f7fffff, 0x3f42f7d5) /* 0.99999994: 0.761594117 */
CASE_F_F(tanhf, 0xbf7fffff, 0xbf42f7d5) /* -0.99999994: -0.761594117 */
CASE_F_F(tanhf, 0x3f800000, 0x3f42f7d6) /* 1: 0.761594176 */
CASE_F_F(tanhf, 0xbf800000, 0xbf42f7d6) /* -1: -0.761594176 */
CASE_F_F(tanhf, 0x3f800001, 0x3f42f7d6) /* 1.00000012: 0.761594176 */
CASE_F_F(tanhf, 0xbf800001, 0xbf42f7d6) /* -1.00000012: -0.761594176 */
CASE_F_F(tanhf, 0x3fbfffff, 0x3f67b7cb) /* 1.49999988: 0.905148208 */
CASE_F_F(tanhf, 0xbfbfffff, 0xbf67b7cb) /* -1.49999988: -0.905148208 */
CASE_F_F(tanhf, 0x3fc00000, 0x3f67b7cc) /* 1.5: 0.905148268 */
CASE_F_F(tanhf, 0xbfc00000, 0xbf67b7cc) /* -1.5: -0.905148268 */
CASE_F_F(tanhf, 0x3fc00001, 0x3f67b7cc) /* 1.50000012: 0.905148268 */
CASE_F_F(tanhf, 0xbfc00001, 0xbf67b7cc) /* -1.50000012: -0.905148268 */
CASE_F_F(tanhf, 0x40000000, 0x3f76ca83) /* 2: 0.964027584 */
CASE_F_F(tanhf, 0xc0000000, 0xbf76ca83) /* -2: -0.964027584 */
CASE_F_F(tanhf, 0x401fffff, 0x3f7c92c1) /* 2.49999976: 0.986614287 */
CASE_F_F(tanhf, 0xc01fffff, 0xbf7c92c1) /* -2.49999976: -0.986614287 */
CASE_F_F(tanhf, 0x40200000, 0x3f7c92c1) /* 2.5: 0.986614287 */
CASE_F_F(tanhf, 0xc0200000, 0xbf7c92c1) /* -2.5: -0.986614287 */
CASE_F_F(tanhf, 0x40200001, 0x3f7c92c1) /* 2.50000024: 0.986614287 */
CASE_F_F(tanhf, 0xc0200001, 0xbf7c92c1) /* -2.50000024: -0.986614287 */
CASE_F_F(tanhf, 0x40600000, 0x3f7f8896) /* 3.5: 0.998177886 */
CASE_F_F(tanhf, 0xc0600000, 0xbf7f8896) /* -3.5: -0.998177886 */
CASE_F_F(tanhf, 0x40900000, 0x3f7fefd4) /* 4.5: 0.999753237 */
CASE_F_F(tanhf, 0xc0900000, 0xbf7fefd4) /* -4.5: -0.999753237 */
CASE_F_F(tanhf, 0x41280000, 0x3f800000) /* 10.5: 1 */
CASE_F_F(tanhf, 0xc1280000, 0xbf800000) /* -10.5: -1 */
CASE_F_F(tanhf, 0x41380000, 0x3f800000) /* 11.5: 1 */
CASE_F_F(tanhf, 0xc1380000, 0xbf800000) /* -11.5: -1 */
CASE_F_F(tanhf, 0x4a7fffff, 0x3f800000) /* 4194303.75: 1 */
CASE_F_F(tanhf, 0xca7fffff, 0xbf800000) /* -4194303.75: -1 */
CASE_F_F(tanhf, 0x4a800000, 0x3f800000) /* 4194304: 1 */
CASE_F_F(tanhf, 0xca800000, 0xbf800000) /* -4194304: -1 */
CASE_F_F(tanhf, 0x4a800001, 0x3f800000) /* 4194304.5: 1 */
CASE_F_F(tanhf, 0xca800001, 0xbf800000) /* -4194304.5: -1 */
CASE_F_F(tanhf, 0x4a800003, 0x3f800000) /* 4194305.5: 1 */
CASE_F_F(tanhf, 0xca800003, 0xbf800000) /* -4194305.5: -1 */
CASE_F_F(tanhf, 0x4afffffd, 0x3f800000) /* 8388606.5: 1 */
CASE_F_F(tanhf, 0xcafffffd, 0xbf800000) /* -8388606.5: -1 */
CASE_F_F(tanhf, 0x4afffffe, 0x3f800000) /* 8388607: 1 */
CASE_F_F(tanhf, 0xcafffffe, 0xbf800000) /* -8388607: -1 */
CASE_F_F(tanhf, 0x4affffff, 0x3f800000) /* 8388607.5: 1 */
CASE_F_F(tanhf, 0xcaffffff, 0xbf800000) /* -8388607.5: -1 */
CASE_F_F(tanhf, 0x4b000000, 0x3f800000) /* 8388608: 1 */
CASE_F_F(tanhf, 0xcb000000, 0xbf800000) /* -8388608: -1 */
CASE_F_F(tanhf, 0x4b000001, 0x3f800000) /* 8388609: 1 */
CASE_F_F(tanhf, 0xcb000001, 0xbf800000) /* -8388609: -1 */
CASE_F_F(tanhf, 0x4b7fffff, 0x3f800000) /* 16777215: 1 */
CASE_F_F(tanhf, 0xcb7fffff, 0xbf800000) /* -16777215: -1 */
CASE_F_F(tanhf, 0x4b800000, 0x3f800000) /* 16777216: 1 */
CASE_F_F(tanhf, 0xcb800000, 0xbf800000) /* -16777216: -1 */
CASE_F_F(tanhf, 0x4b800001, 0x3f800000) /* 16777218: 1 */
CASE_F_F(tanhf, 0xcb800001, 0xbf800000) /* -16777218: -1 */
CASE_F_F(tanhf, 0x4effffff, 0x3f800000) /* 2.14748352e+09: 1 */
CASE_F_F(tanhf, 0xceffffff, 0xbf800000) /* -2.14748352e+09: -1 */
CASE_F_F(tanhf, 0x4f000000, 0x3f800000) /* 2.14748365e+09: 1 */
CASE_F_F(tanhf, 0xcf000000, 0xbf800000) /* -2.14748365e+09: -1 */
CASE_F_F(tanhf, 0x5effffff, 0x3f800000) /* 9.22337149e+18: 1 */
CASE_F_F(tanhf, 0xdeffffff, 0xbf800000) /* -9.22337149e+18: -1 */
CASE_F_F(tanhf, 0x5f000000, 0x3f800000) /* 9.22337204e+18: 1 */
CASE_F_F(tanhf, 0xdf000000, 0xbf800000) /* -9.22337204e+18: -1 */
CASE_F_F(tanhf, 0x5f000001, 0x3f800000) /* 9.22337314e+18: 1 */
CASE_F_F(tanhf, 0xdf000001, 0xbf800000) /* -9.22337314e+18: -1 */
CASE_F_F(tanhf, 0x7f000000, 0x3f800000) /* 1.70141183e+38: 1 */
CASE_F_F(tanhf, 0xff000000, 0xbf800000) /* -1.70141183e+38: -1 */
CASE_F_F(tanhf, 0x7f7fffff, 0x3f800000) /* 3.40282347e+38: 1 */
CASE_F_F(tanhf, 0xff7fffff, 0xbf800000) /* -3.40282347e+38: -1 */
CASE_F_F(tanhf, 0x407fffff, 0x3f7fd40c) /* 3.99999976: 0.999329329 */
CASE_F_F(tanhf, 0xc07fffff, 0xbf7fd40c) /* -3.99999976: -0.999329329 */
CASE_F_F(tanhf, 0x40800000, 0x3f7fd40c) /* 4: 0.999329329 */
CASE_F_F(tanhf, 0xc0800000, 0xbf7fd40c) /* -4: -0.999329329 */
CASE_F_F(tanhf, 0x40800001, 0x3f7fd40c) /* 4.00000048: 0.999329329 */
CASE_F_F(tanhf, 0xc0800001, 0xbf7fd40c) /* -4.00000048: -0.999329329 */
CASE_F_F(tanhf, 0x41100000, 0x3f7fffff) /* 9: 0.99999994 */
CASE_F_F(tanhf, 0xc1100000, 0xbf7fffff) /* -9: -0.99999994 */
CASE_F_F(tanhf, 0x3e800001, 0x3e7acbf7) /* 0.25000003: 0.244918689 */
CASE_F_F(tanhf, 0xbe800001, 0xbe7acbf7) /* -0.25000003: -0.244918689 */
CASE_F_F(tanhf, 0x397fffff, 0x397fffff) /* 0.00024414061: 0.00024414061 */
CASE_F_F(tanhf, 0x39800000, 0x39800000) /* 0.000244140625: 0.000244140625 */
CASE_F_F(tanhf, 0x3b317217, 0x3b3171fb) /* 0.00270760595: 0.00270759943 */
CASE_F_F(tanhf, 0x3b317218, 0x3b3171fc) /* 0.00270760618: 0.00270759966 */
CASE_F_F(tanhf, 0x41102cb3, 0x3f7fffff) /* 9.0109129: 0.99999994 */
CASE_F_F(tanhf, 0x41102cb4, 0x3f800000) /* 9.01091385: 1 */
CASE_F_F(tanhf, 0x411fffff, 0x3f800000) /* 9.99999905: 1 */
CASE_F_F(tanhf, 0x41200000, 0x3f800000) /* 10: 1 */
CASE_F_F(tanhf, 0x3ac37de2, 0x3ac37dd9) /* 0.00149148353: 0.00149148249 */
CASE_F_F(tanhf, 0xbac37de2, 0xbac37dd9) /* -0.00149148353: -0.00149148249 */
CASE_F_F(tanhf, 0x3eee0566, 0x3ede3cbe) /* 0.464884937: 0.434057176 */
CASE_F_F(tanhf, 0xbeee0566, 0xbede3cbe) /* -0.464884937: -0.434057176 */
CASE_F_F(tanhf, 0x3cd41b91, 0x3cd40f70) /* 0.0258920509: 0.0258862674 */
CASE_F_F(tanhf, 0xbcd41b91, 0xbcd40f70) /* -0.0258920509: -0.0258862674 */
CASE_F_F(tanhf, 0x40acb4d0, 0x3f7ffd50) /* 5.39707184: 0.999958992 */
CASE_F_F(tanhf, 0xc0acb4d0, 0xbf7ffd50) /* -5.39707184: -0.999958992 */
CASE_F_F(tanhf, 0x40c5e8ca, 0x3f7fff71) /* 6.18466663: 0.999991477 */
CASE_F_F(tanhf, 0xc0c5e8ca, 0xbf7fff71) /* -6.18466663: -0.999991477 */
CASE_F_F(tanhf, 0x3d7c3055, 0x3d7bdee1) /* 0.0615695305: 0.0614918508 */
CASE_F_F(tanhf, 0xbd7c3055, 0xbd7bdee1) /* -0.0615695305: -0.0614918508 */
CASE_F_F(tanhf, 0x3c96ae2e, 0x3c96a9d5) /* 0.0183936022: 0.0183915291 */
CASE_F_F(tanhf, 0xbc96ae2e, 0xbc96a9d5) /* -0.0183936022: -0.0183915291 */
CASE_F_F(tanhf, 0x40a6ef82, 0x3f7ffc25) /* 5.21673679: 0.99994117 */
CASE_F_F(tanhf, 0xc0a6ef82, 0xbf7ffc25) /* -5.21673679: -0.99994117 */
CASE_F_F(tanhf, 0x3f20b67f, 0x3f0e786b) /* 0.627784669: 0.556524932 */
CASE_F_F(tanhf, 0xbf20b67f, 0xbf0e786b) /* -0.627784669: -0.556524932 */
CASE_F_F(tanhf, 0x3ff8bc7e, 0x3f75b4df) /* 1.94325233: 0.959791124 */
CASE_F_F(tanhf, 0xbff8bc7e, 0xbf75b4df) /* -1.94325233: -0.959791124 */
CASE_F_F(tanhf, 0x4013cd84, 0x3f7affb3) /* 2.30941868: 0.98046416 */
CASE_F_F(tanhf, 0xc013cd84, 0xbf7affb3) /* -2.30941868: -0.98046416 */
CASE_F_F(tanhf, 0x3bc8b605, 0x3bc8b561) /* 0.00612521404: 0.00612513768 */
CASE_F_F(tanhf, 0xbbc8b605, 0xbbc8b561) /* -0.00612521404: -0.00612513768 */

/* erff: float(float), NAN_QUIET */
CASE_F_F(erff, 0x00000000, 0x00000000) /* 0: 0 */
CASE_F_F(erff, 0x80000000, 0x80000000) /* -0: -0 */
CASE_F_F(erff, 0x7f800000, 0x3f800000) /* inf: 1 */
CASE_F_F(erff, 0xff800000, 0xbf800000) /* -inf: -1 */
CASE_F_F(erff, 0x7fc00000, 0x7fc00000) /* nan: nan */
CASE_F_F(erff, 0xffc00000, 0x7fc00000) /* -nan: nan */
CASE_F_F(erff, 0x7fc00001, 0x7fc00000) /* nan: nan */
CASE_F_F(erff, 0xffc00001, 0x7fc00000) /* -nan: nan */
CASE_F_F(erff, 0x7fffffff, 0x7fc00000) /* nan: nan */
CASE_F_F(erff, 0xffffffff, 0x7fc00000) /* -nan: nan */
CASE_F_F(erff, 0x7f800001, 0x7fc00000) /* nan: nan */
CASE_F_F(erff, 0xff800001, 0x7fc00000) /* -nan: nan */
CASE_F_F(erff, 0x7fbfffff, 0x7fc00000) /* nan: nan */
CASE_F_F(erff, 0xffbfffff, 0x7fc00000) /* -nan: nan */
CASE_F_F(erff, 0x00000001, 0x00000001) /* 1.40129846e-45: 1.40129846e-45 */
CASE_F_F(erff, 0x80000001, 0x80000001) /* -1.40129846e-45: -1.40129846e-45 */
CASE_F_F(erff, 0x00000002, 0x00000002) /* 2.80259693e-45: 2.80259693e-45 */
CASE_F_F(erff, 0x80000002, 0x80000002) /* -2.80259693e-45: -2.80259693e-45 */
CASE_F_F(erff, 0x00000003, 0x00000003) /* 4.20389539e-45: 4.20389539e-45 */
CASE_F_F(erff, 0x80000003, 0x80000003) /* -4.20389539e-45: -4.20389539e-45 */
CASE_F_F(erff, 0x003fffff, 0x0048375c) /* 5.87747035e-39: 6.63201493e-39 */
CASE_F_F(erff, 0x803fffff, 0x8048375c) /* -5.87747035e-39: -6.63201493e-39 */
CASE_F_F(erff, 0x00400000, 0x0048375d) /* 5.87747175e-39: 6.63201633e-39 */
CASE_F_F(erff, 0x80400000, 0x8048375d) /* -5.87747175e-39: -6.63201633e-39 */
CASE_F_F(erff, 0x007fffff, 0x00906eb9) /* 1.17549421e-38: 1.32640313e-38 */
CASE_F_F(erff, 0x807fffff, 0x80906eb9) /* -1.17549421e-38: -1.32640313e-38 */
CASE_F_F(erff, 0x00800000, 0x00906ebb) /* 1.17549435e-38: 1.32640341e-38 */
CASE_F_F(erff, 0x80800000, 0x80906ebb) /* -1.17549435e-38: -1.32640341e-38 */
CASE_F_F(erff, 0x00800001, 0x00906ebc) /* 1.17549449e-38: 1.32640355e-38 */
CASE_F_F(erff, 0x80800001, 0x80906ebc) /* -1.17549449e-38: -1.32640355e-38 */
CASE_F_F(erff, 0x00ffffff, 0x01106eba) /* 2.35098856e-38: 2.65280653e-38 */
CASE_F_F(erff, 0x80ffffff, 0x81106eba) /* -2.35098856e-38: -2.65280653e-38 */
CASE_F_F(erff, 0x01000000, 0x01106ebb) /* 2.3509887e-38: 2.65280681e-38 */
CASE_F_F(erff, 0x81000000, 0x81106ebb) /* -2.3509887e-38: -2.65280681e-38 */
CASE_F_F(erff, 0x3e800000, 0x3e8d7aa7) /* 0.25: 0.276326388 */
CASE_F_F(erff, 0xbe800000, 0xbe8d7aa7) /* -0.25: -0.276326388 */
CASE_F_F(erff, 0x3effffff, 0x3f053f7a) /* 0.49999997: 0.520499825 */
CASE_F_F(erff, 0xbeffffff, 0xbf053f7a) /* -0.49999997: -0.520499825 */
CASE_F_F(erff, 0x3f000000, 0x3f053f7b) /* 0.5: 0.520499885 */
CASE_F_F(erff, 0xbf000000, 0xbf053f7b) /* -0.5: -0.520499885 */
CASE_F_F(erff, 0x3f000001, 0x3f053f7c) /* 0.50000006: 0.520499945 */
CASE_F_F(erff, 0xbf000001, 0xbf053f7c) /* -0.50000006: -0.520499945 */
CASE_F_F(erff, 0x3f3fffff, 0x3f360e4b) /* 0.74999994: 0.711155593 */
CASE_F_F(erff, 0xbf3fffff, 0xbf360e4b) /* -0.74999994: -0.711155593 */
CASE_F_F(erff, 0x3f400000, 0x3f360e4c) /* 0.75: 0.711155653 */
CASE_F_F(erff, 0xbf400000, 0xbf360e4c) /* -0.75: -0.711155653 */
CASE_F_F(erff, 0x3f7fffff, 0x3f57bb3d) /* 0.99999994: 0.842700779 */
CASE_F_F(erff, 0xbf7fffff, 0xbf57bb3d) /* -0.99999994: -0.842700779 */
CASE_F_F(erff, 0x3f800000, 0x3f57bb3d) /* 1: 0.842700779 */
CASE_F_F(erff, 0xbf800000, 0xbf57bb3d) /* -1: -0.842700779 */
CASE_F_F(erff, 0x3f800001, 0x3f57bb3e) /* 1.00000012: 0.842700839 */
CASE_F_F(erff, 0xbf800001, 0xbf57bb3e) /* -1.00000012: -0.842700839 */
CASE_F_F(erff, 0x3fbfffff, 0x3f7752aa) /* 1.49999988: 0.966105103 */
CASE_F_F(erff, 0xbfbfffff, 0xbf7752aa) /* -1.49999988: -0.966105103 */
CASE_F_F(erff, 0x3fc00000, 0x3f7752ab) /* 1.5: 0.966105163 */
CASE_F_F(erff, 0xbfc00000, 0xbf7752ab) /* -1.5: -0.966105163 */
CASE_F_F(erff, 0x3fc00001, 0x3f7752ab) /* 1.50000012: 0.966105163 */
CASE_F_F(erff, 0xbfc00001, 0xbf7752ab) /* -1.50000012: -0.966105163 */
CASE_F_F(erff, 0x40000000, 0x3f7ecd71) /* 2: 0.995322287 */
CASE_F_F(erff, 0xc0000000, 0xbf7ecd71) /* -2: -0.995322287 */
CASE_F_F(erff, 0x401fffff, 0x3f7fe554) /* 2.49999976: 0.999593019 */
CASE_F_F(erff, 0xc01fffff, 0xbf7fe554) /* -2.49999976: -0.999593019 */
CASE_F_F(erff, 0x40200000, 0x3f7fe554) /* 2.5: 0.999593019 */
CASE_F_F(erff, 0xc0200000, 0xbf7fe554) /* -2.5: -0.999593019 */
CASE_F_F(erff, 0x40200001, 0x3f7fe554) /* 2.50000024: 0.999593019 */
CASE_F_F(erff, 0xc0200001, 0xbf7fe554) /* -2.50000024: -0.999593019 */
CASE_F_F(erff, 0x40600000, 0x3f7ffff4) /* 3.5: 0.999999285 */
CASE_F_F(erff, 0xc0600000, 0xbf7ffff4) /* -3.5: -0.999999285 */
CASE_F_F(erff, 0x40900000, 0x3f800000) /* 4.5: 1 */
CASE_F_F(erff, 0xc0900000, 0xbf800000) /* -4.5: -1 */
CASE_F_F(erff, 0x41280000, 0x3f800000) /* 10.5: 1 */
CASE_F_F(erff, 0xc1280000, 0xbf800000) /* -10.5: -1 */
CASE_F_F(erff, 0x41380000, 0x3f800000) /* 11.5: 1 */
CASE_F_F(erff, 0xc1380000, 0xbf800000) /* -11.5: -1 */
CASE_F_F(erff, 0x4a7fffff, 0x3f800000) /* 4194303.75: 1 */
CASE_F_F(erff, 0xca7fffff, 0xbf800000) /* -4194303.75: -1 */
CASE_F_F(erff, 0x4a800000, 0x3f800000) /* 4194304: 1 */
CASE_F_F(erff, 0xca800000, 0xbf800000) /* -4194304: -1 */
CASE_F_F(erff, 0x4a800001, 0x3f800000) /* 4194304.5: 1 */
CASE_F_F(erff, 0xca800001, 0xbf800000) /* -4194304.5: -1 */
CASE_F_F(erff, 0x4a800003, 0x3f800000) /* 4194305.5: 1 */
CASE_F_F(erff, 0xca800003, 0xbf800000) /* -4194305.5: -1 */
CASE_F_F(erff, 0x4afffffd, 0x3f800000) /* 8388606.5: 1 */
CASE_F_F(erff, 0xcafffffd, 0xbf800000) /* -8388606.5: -1 */
CASE_F_F(erff, 0x4afffffe, 0x3f800000) /* 8388607: 1 */
CASE_F_F(erff, 0xcafffffe, 0xbf800000) /* -8388607: -1 */
CASE_F_F(erff, 0x4affffff, 0x3f800000) /* 8388607.5: 1 */
CASE_F_F(erff, 0xcaffffff, 0xbf800000) /* -8388607.5: -1 */
CASE_F_F(erff, 0x4b000000, 0x3f800000) /* 8388608: 1 */
CASE_F_F(erff, 0xcb000000, 0xbf800000) /* -8388608: -1 */
CASE_F_F(erff, 0x4b000001, 0x3f800000) /* 8388609: 1 */
CASE_F_F(erff, 0xcb000001, 0xbf800000) /* -8388609: -1 */
CASE_F_F(erff, 0x4b7fffff, 0x3f800000) /* 16777215: 1 */
CASE_F_F(erff, 0xcb7fffff, 0xbf800000) /* -16777215: -1 */
CASE_F_F(erff, 0x4b800000, 0x3f800000) /* 16777216: 1 */
CASE_F_F(erff, 0xcb800000, 0xbf800000) /* -16777216: -1 */
CASE_F_F(erff, 0x4b800001, 0x3f800000) /* 16777218: 1 */
CASE_F_F(erff, 0xcb800001, 0xbf800000) /* -16777218: -1 */
CASE_F_F(erff, 0x4effffff, 0x3f800000) /* 2.14748352e+09: 1 */
CASE_F_F(erff, 0xceffffff, 0xbf800000) /* -2.14748352e+09: -1 */
CASE_F_F(erff, 0x4f000000, 0x3f800000) /* 2.14748365e+09: 1 */
CASE_F_F(erff, 0xcf000000, 0xbf800000) /* -2.14748365e+09: -1 */
CASE_F_F(erff, 0x5effffff, 0x3f800000) /* 9.22337149e+18: 1 */
CASE_F_F(erff, 0xdeffffff, 0xbf800000) /* -9.22337149e+18: -1 */
CASE_F_F(erff, 0x5f000000, 0x3f800000) /* 9.22337204e+18: 1 */
CASE_F_F(erff, 0xdf000000, 0xbf800000) /* -9.22337204e+18: -1 */
CASE_F_F(erff, 0x5f000001, 0x3f800000) /* 9.22337314e+18: 1 */
CASE_F_F(erff, 0xdf000001, 0xbf800000) /* -9.22337314e+18: -1 */
CASE_F_F(erff, 0x7f000000, 0x3f800000) /* 1.70141183e+38: 1 */
CASE_F_F(erff, 0xff000000, 0xbf800000) /* -1.70141183e+38: -1 */
CASE_F_F(erff, 0x7f7fffff, 0x3f800000) /* 3.40282347e+38: 1 */
CASE_F_F(erff, 0xff7fffff, 0xbf800000) /* -3.40282347e+38: -1 */
CASE_F_F(erff, 0x407fffff, 0x3f800000) /* 3.99999976: 1 */
CASE_F_F(erff, 0xc07fffff, 0xbf800000) /* -3.99999976: -1 */
CASE_F_F(erff, 0x40800000, 0x3f800000) /* 4: 1 */
CASE_F_F(erff, 0xc0800000, 0xbf800000) /* -4: -1 */
CASE_F_F(erff, 0x40800001, 0x3f800000) /* 4.00000048: 1 */
CASE_F_F(erff, 0xc0800001, 0xbf800000) /* -4.00000048: -1 */
CASE_F_F(erff, 0x41100000, 0x3f800000) /* 9: 1 */
CASE_F_F(erff, 0xc1100000, 0xbf800000) /* -9: -1 */
CASE_F_F(erff, 0x3e800001, 0x3e8d7aa8) /* 0.25000003: 0.276326418 */
CASE_F_F(erff, 0xbe800001, 0xbe8d7aa8) /* -0.25000003: -0.276326418 */
CASE_F_F(erff, 0x007fffff, 0x00906eb9) /* 1.17549421e-38: 1.32640313e-38 */
CASE_F_F(erff, 0x00800000, 0x00906ebb) /* 1.17549435e-38: 1.32640341e-38 */
CASE_F_F(erff, 0x3dffffff, 0x3e0faf0d) /* 0.124999993: 0.140316203 */
CASE_F_F(erff, 0x3e000000, 0x3e0faf0d) /* 0.125: 0.140316203 */
CASE_F_F(erff, 0x3e7fffff, 0x3e8d7aa7) /* 0.249999985: 0.276326388 */
CASE_F_F(erff, 0x3e800000, 0x3e8d7aa7) /* 0.25: 0.276326388 */
CASE_F_F(erff, 0x3f7fffff, 0x3f57bb3d) /* 0.99999994: 0.842700779 */
CASE_F_F(erff, 0x3f800000, 0x3f57bb3d) /* 1: 0.842700779 */
CASE_F_F(erff, 0x3fbfffff, 0x3f7752aa) /* 1.49999988: 0.966105103 */
CASE_F_F(erff, 0x3fc00000, 0x3f7752ab) /* 1.5: 0.966105163 */
CASE_F_F(erff, 0x407ad444, 0x3f7fffff) /* 3.91920567: 0.99999994 */
CASE_F_F(erff, 0x407ad445, 0x3f800000) /* 3.9192059: 1 */
CASE_F_F(erff, 0x407bffff, 0x3f800000) /* 3.93749976: 1 */
CASE_F_F(erff, 0x407c0000, 0x3f800000) /* 3.9375: 1 */
CASE_F_F(erff, 0x3940ead6, 0x3959af14) /* 0.000183980301: 0.000207599544 */
CASE_F_F(erff, 0xb940ead6, 0xb959af14) /* -0.000183980301: -0.000207599544 */
CASE_F_F(erff, 0x39c0057d, 0x39d8ac49) /* 0.000366251828: 0.000413270929 */
CASE_F_F(erff, 0xb9c0057d, 0xb9d8ac49) /* -0.000366251828: -0.000413270929 */
CASE_F_F(erff, 0x358e9d2d, 0x35a0ec32) /* 1.06255686e-06: 1.19896708e-06 */
CASE_F_F(erff, 0xb58e9d2d, 0xb5a0ec32) /* -1.06255686e-06: -1.19896708e-06 */
CASE_F_F(erff, 0x36aea466, 0x36c51007) /* 5.20474259e-06: 5.87292334e-06 */
CASE_F_F(erff, 0xb6aea466, 0xb6c51007) /* -5.20474259e-06: -5.87292334e-06 */
CASE_F_F(erff, 0x00aa320c, 0x00c00b88) /* 1.56299878e-38: 1.76365519e-38 */
CASE_F_F(erff, 0x80aa320c, 0x80c00b88) /* -1.56299878e-38: -1.76365519e-38 */
CASE_F_F(erff, 0x3b25a39d, 0x3b3ae741) /* 0.00252745231: 0.00285191857 */
CASE_F_F(erff, 0xbb25a39d, 0xbb3ae741) /* -0.00252745231: -0.00285191857 */
CASE_F_F(erff, 0x3f043a75, 0x3f08eed3) /* 0.516516984: 0.534894168 */
CASE_F_F(erff, 0xbf043a75, 0xbf08eed3) /* -0.516516984: -0.534894168 */
CASE_F_F(erff, 0x37ee85c4, 0x3806926a) /* 2.84341004e-05: 3.20844483e-05 */
CASE_F_F(erff, 0xb7ee85c4, 0xb806926a) /* -2.84341004e-05: -3.20844483e-05 */
CASE_F_F(erff, 0x3425c046, 0x343b07b1) /* 1.54367712e-07: 1.74185303e-07 */
CASE_F_F(erff, 0xb425c046, 0xb43b07b1) /* -1.54367712e-07: -1.74185303e-07 */
CASE_F_F(erff, 0x3aa60e18, 0x3abb5f7a) /* 0.00126689952: 0.0014295422 */
CASE_F_F(erff, 0xbaa60e18, 0xbabb5f7a) /* -0.00126689952: -0.0014295422 */
CASE_F_F(erff, 0x3c7c9e9f, 0x3c8e8399) /* 0.0154186776: 0.017396735 */
CASE_F_F(erff, 0xbc7c9e9f, 0xbc8e8399) /* -0.0154186776: -0.017396735 */
CASE_F_F(erff, 0x35023216, 0x3512e8fa) /* 4.85016585e-07: 5.47282639e-07 */
CASE_F_F(erff, 0xb5023216, 0xb512e8fa) /* -4.85016585e-07: -5.47282639e-07 */

/* log1pf: float(float), NAN_QUIET */
CASE_F_F(log1pf, 0x00000000, 0x00000000) /* 0: 0 */
CASE_F_F(log1pf, 0x80000000, 0x80000000) /* -0: -0 */
CASE_F_F(log1pf, 0x7f800000, 0x7f800000) /* inf: inf */
CASE_F_F(log1pf, 0xff800000, 0x7fc00000) /* -inf: nan */
CASE_F_F(log1pf, 0x7fc00000, 0x7fc00000) /* nan: nan */
CASE_F_F(log1pf, 0xffc00000, 0x7fc00000) /* -nan: nan */
CASE_F_F(log1pf, 0x7fc00001, 0x7fc00000) /* nan: nan */
CASE_F_F(log1pf, 0xffc00001, 0x7fc00000) /* -nan: nan */
CASE_F_F(log1pf, 0x7fffffff, 0x7fc00000) /* nan: nan */
CASE_F_F(log1pf, 0xffffffff, 0x7fc00000) /* -nan: nan */
CASE_F_F(log1pf, 0x7f800001, 0x7fc00000) /* nan: nan */
CASE_F_F(log1pf, 0xff800001, 0x7fc00000) /* -nan: nan */
CASE_F_F(log1pf, 0x7fbfffff, 0x7fc00000) /* nan: nan */
CASE_F_F(log1pf, 0xffbfffff, 0x7fc00000) /* -nan: nan */
CASE_F_F(log1pf, 0x00000001, 0x00000001) /* 1.40129846e-45: 1.40129846e-45 */
CASE_F_F(log1pf, 0x80000001, 0x80000001) /* -1.40129846e-45: -1.40129846e-45 */
CASE_F_F(log1pf, 0x00000002, 0x00000002) /* 2.80259693e-45: 2.80259693e-45 */
CASE_F_F(log1pf, 0x80000002, 0x80000002) /* -2.80259693e-45: -2.80259693e-45 */
CASE_F_F(log1pf, 0x00000003, 0x00000003) /* 4.20389539e-45: 4.20389539e-45 */
CASE_F_F(log1pf, 0x80000003, 0x80000003) /* -4.20389539e-45: -4.20389539e-45 */
CASE_F_F(log1pf, 0x003fffff, 0x003fffff) /* 5.87747035e-39: 5.87747035e-39 */
CASE_F_F(log1pf, 0x803fffff, 0x803fffff) /* -5.87747035e-39: -5.87747035e-39 */
CASE_F_F(log1pf, 0x00400000, 0x00400000) /* 5.87747175e-39: 5.87747175e-39 */
CASE_F_F(log1pf, 0x80400000, 0x80400000) /* -5.87747175e-39: -5.87747175e-39 */
CASE_F_F(log1pf, 0x007fffff, 0x007fffff) /* 1.17549421e-38: 1.17549421e-38 */
CASE_F_F(log1pf, 0x807fffff, 0x807fffff) /* -1.17549421e-38: -1.17549421e-38 */
CASE_F_F(log1pf, 0x00800000, 0x00800000) /* 1.17549435e-38: 1.17549435e-38 */
CASE_F_F(log1pf, 0x80800000, 0x80800000) /* -1.17549435e-38: -1.17549435e-38 */
CASE_F_F(log1pf, 0x00800001, 0x00800001) /* 1.17549449e-38: 1.17549449e-38 */
CASE_F_F(log1pf, 0x80800001, 0x80800001) /* -1.17549449e-38: -1.17549449e-38 */
CASE_F_F(log1pf, 0x00ffffff, 0x00ffffff) /* 2.35098856e-38: 2.35098856e-38 */
CASE_F_F(log1pf, 0x80ffffff, 0x80ffffff) /* -2.35098856e-38: -2.35098856e-38 */
CASE_F_F(log1pf, 0x01000000, 0x01000000) /* 2.3509887e-38: 2.3509887e-38 */
CASE_F_F(log1pf, 0x81000000, 0x81000000) /* -2.3509887e-38: -2.3509887e-38 */
CASE_F_F(log1pf, 0x3e800000, 0x3e647fbe) /* 0.25: 0.223143548 */
CASE_F_F(log1pf, 0xbe800000, 0xbe934b11) /* -0.25: -0.287682086 */
CASE_F_F(log1pf, 0x3effffff, 0x3ecf991f) /* 0.49999997: 0.405465096 */
CASE_F_F(log1pf, 0xbeffffff, 0xbf317217) /* -0.49999997: -0.693147123 */
CASE_F_F(log1pf, 0x3f000000, 0x3ecf991f) /* 0.5: 0.405465096 */
CASE_F_F(log1pf, 0xbf000000, 0xbf317218) /* -0.5: -0.693147182 */
CASE_F_F(log1pf, 0x3f000001, 0x3ecf9921) /* 0.50000006: 0.405465156 */
CASE_F_F(log1pf, 0xbf000001, 0xbf31721a) /* -0.50000006: -0.693147302 */
CASE_F_F(log1pf, 0x3f3fffff, 0x3f0f42fa) /* 0.74999994: 0.559615731 */
CASE_F_F(log1pf, 0xbf3fffff, 0xbfb17216) /* -0.74999994: -1.38629413 */
CASE_F_F(log1pf, 0x3f400000, 0x3f0f42fb) /* 0.75: 0.559615791 */
CASE_F_F(log1pf, 0xbf400000, 0xbfb17218) /* -0.75: -1.38629436 */
CASE_F_F(log1pf, 0x3f7fffff, 0x3f317217) /* 0.99999994: 0.693147123 */
CASE_F_F(log1pf, 0xbf7fffff, 0xc1851592) /* -0.99999994: -16.6355324 */
CASE_F_F(log1pf, 0x3f800000, 0x3f317218) /* 1: 0.693147182 */
CASE_F_F(log1pf, 0xbf800000, 0xff800000) /* -1: -inf */
CASE_F_F(log1pf, 0x3f800001, 0x3f317219) /* 1.00000012: 0.693147242 */
CASE_F_F(log1pf, 0xbf800001, 0x7fc00000) /* -1.00000012: nan */
CASE_F_F(log1pf, 0x3fbfffff, 0x3f6a9207) /* 1.49999988: 0.9162907 */
CASE_F_F(log1pf, 0xbfbfffff, 0x7fc00000) /* -1.49999988: nan */
CASE_F_F(log1pf, 0x3fc00000, 0x3f6a9208) /* 1.5: 0.91629076 */
CASE_F_F(log1pf, 0xbfc00000, 0x7fc00000) /* -1.5: nan */
CASE_F_F(log1pf, 0x3fc00001, 0x3f6a9208) /* 1.50000012: 0.91629076 */
CASE_F_F(log1pf, 0xbfc00001, 0x7fc00000) /* -1.50000012: nan */
CASE_F_F(log1pf, 0x40000000, 0x3f8c9f54) /* 2: 1.09861231 */
CASE_F_F(log1pf, 0xc0000000, 0x7fc00000) /* -2: nan */
CASE_F_F(log1pf, 0x401fffff, 0x3fa05a89) /* 2.49999976: 1.25276291 */
CASE_F_F(log1pf, 0xc01fffff, 0x7fc00000) /* -2.49999976: nan */
CASE_F_F(log1pf, 0x40200000, 0x3fa05a89) /* 2.5: 1.25276291 */
CASE_F_F(log1pf, 0xc0200000, 0x7fc00000) /* -2.5: nan */
CASE_F_F(log1pf, 0x40200001, 0x3fa05a8a) /* 2.50000024: 1.25276303 */
CASE_F_F(log1pf, 0xc0200001, 0x7fc00000) /* -2.50000024: nan */
CASE_F_F(log1pf, 0x40600000, 0x3fc0859c) /* 3.5: 1.50407743 */
CASE_F_F(log1pf, 0xc0600000, 0x7fc00000) /* -3.5: nan */
CASE_F_F(log1pf, 0x40900000, 0x3fda352f) /* 4.5: 1.70474803 */
CASE_F_F(log1pf, 0xc0900000, 0x7fc00000) /* -4.5: nan */
CASE_F_F(log1pf, 0x41280000, 0x401c4f6a) /* 10.5: 2.44234705 */
CASE_F_F(log1pf, 0xc1280000, 0x7fc00000) /* -10.5: nan */
CASE_F_F(log1pf, 0x41380000, 0x4021a58a) /* 11.5: 2.5257287 */
CASE_F_F(log1pf, 0xc1380000, 0x7fc00000) /* -11.5: nan */
CASE_F_F(log1pf, 0x4a7fffff, 0x4173fce1) /* 4194303.75: 15.249238 */
CASE_F_F(log1pf, 0xca7fffff, 0x7fc00000) /* -4194303.75: nan */
CASE_F_F(log1pf, 0x4a800000, 0x4173fce1) /* 4194304: 15.249238 */
CASE_F_F(log1pf, 0xca800000, 0x7fc00000) /* -4194304: nan */
CASE_F_F(log1pf, 0x4a800001, 0x4173fce1) /* 4194304.5: 15.249238 */
CASE_F_F(log1pf, 0xca800001, 0x7fc00000) /* -4194304.5: nan */
CASE_F_F(log1pf, 0x4a800003, 0x4173fce2) /* 4194305.5: 15.249239 */
CASE_F_F(log1pf, 0xca800003, 0x7fc00000) /* -4194305.5: nan */
CASE_F_F(log1pf, 0x4afffffd, 0x417f1402) /* 8388606.5: 15.9423847 */
CASE_F_F(log1pf, 0xcafffffd, 0x7fc00000) /* -8388606.5: nan */
CASE_F_F(log1pf, 0x4afffffe, 0x417f1402) /* 8388607: 15.9423847 */
CASE_F_F(log1pf, 0xcafffffe, 0x7fc00000) /* -8388607: nan */
CASE_F_F(log1pf, 0x4affffff, 0x417f1403) /* 8388607.5: 15.9423857 */
CASE_F_F(log1pf, 0xcaffffff, 0x7fc00000) /* -8388607.5: nan */
CASE_F_F(log1pf, 0x4b000000, 0x417f1403) /* 8388608: 15.9423857 */
CASE_F_F(log1pf, 0xcb000000, 0x7fc00000) /* -8388608: nan */
CASE_F_F(log1pf, 0x4b000001, 0x417f1403) /* 8388609: 15.9423857 */
CASE_F_F(log1pf, 0xcb000001, 0x7fc00000) /* -8388609: nan */
CASE_F_F(log1pf, 0x4b7fffff, 0x41851592) /* 16777215: 16.6355324 */
CASE_F_F(log1pf, 0xcb7fffff, 0x7fc00000) /* -16777215: nan */
CASE_F_F(log1pf, 0x4b800000, 0x41851592) /* 16777216: 16.6355324 */
CASE_F_F(log1pf, 0xcb800000, 0x7fc00000) /* -16777216: nan */
CASE_F_F(log1pf, 0x4b800001, 0x41851592) /* 16777218: 16.6355324 */
CASE_F_F(log1pf, 0xcb800001, 0x7fc00000) /* -16777218: nan */
CASE_F_F(log1pf, 0x4effffff, 0x41abe687) /* 2.14748352e+09: 21.4875622 */
CASE_F_F(log1pf, 0xceffffff, 0x7fc00000) /* -2.14748352e+09: nan */
CASE_F_F(log1pf, 0x4f000000, 0x41abe687) /* 2.14748365e+09: 21.4875622 */
CASE_F_F(log1pf, 0xcf000000, 0x7fc00000) /* -2.14748365e+09: nan */
CASE_F_F(log1pf, 0x5effffff, 0x422eac50) /* 9.22337149e+18: 43.6682739 */
CASE_F_F(log1pf, 0xdeffffff, 0x7fc00000) /* -9.22337149e+18: nan */
CASE_F_F(log1pf, 0x5f000000, 0x422eac50) /* 9.22337204e+18: 43.6682739 */
CASE_F_F(log1pf, 0xdf000000, 0x7fc00000) /* -9.22337204e+18: nan */
CASE_F_F(log1pf, 0x5f000001, 0x422eac50) /* 9.22337314e+18: 43.6682739 */
CASE_F_F(log1pf, 0xdf000001, 0x7fc00000) /* -9.22337314e+18: nan */
CASE_F_F(log1pf, 0x7f000000, 0x42b00f34) /* 1.70141183e+38: 88.0296936 */
CASE_F_F(log1pf, 0xff000000, 0x7fc00000) /* -1.70141183e+38: nan */
CASE_F_F(log1pf, 0x7f7fffff, 0x42b17218) /* 3.40282347e+38: 88.7228394 */
CASE_F_F(log1pf, 0xff7fffff, 0x7fc00000) /* -3.40282347e+38: nan */
CASE_F_F(log1pf, 0x407fffff, 0x3fce020f) /* 3.99999976: 1.60943782 */
CASE_F_F(log1pf, 0xc07fffff, 0x7fc00000) /* -3.99999976: nan */
CASE_F_F(log1pf, 0x40800000, 0x3fce0210) /* 4: 1.60943794 */
CASE_F_F(log1pf, 0xc0800000, 0x7fc00000) /* -4: nan */
CASE_F_F(log1pf, 0x40800001, 0x3fce0211) /* 4.00000048: 1.60943806 */
CASE_F_F(log1pf, 0xc0800001, 0x7fc00000) /* -4.00000048: nan */
CASE_F_F(log1pf, 0x41100000, 0x40135d8e) /* 9: 2.30258512 */
CASE_F_F(log1pf, 0xc1100000, 0x7fc00000) /* -9: nan */
CASE_F_F(log1pf, 0x3e800001, 0x3e647fc0) /* 0.25000003: 0.223143578 */
CASE_F_F(log1pf, 0xbe800001, 0xbe934b12) /* -0.25000003: -0.287682116 */
CASE_F_F(log1pf, 0xbf7fffff, 0xc1851592) /* -0.99999994: -16.6355324 */
CASE_F_F(log1pf, 0xbf7ffffe, 0xc17f1402) /* -0.999999881: -15.9423847 */
CASE_F_F(log1pf, 0x32ffffff, 0x32ffffff) /* 2.98023206e-08: 2.98023206e-08 */
CASE_F_F(log1pf, 0x33000000, 0x33000000) /* 2.98023224e-08: 2.98023224e-08 */
CASE_F_F(log1pf, 0xb2ffffff, 0xb2ffffff) /* -2.98023206e-08: -2.98023206e-08 */
CASE_F_F(log1pf, 0xb3000000, 0xb3000000) /* -2.98023224e-08: -2.98023224e-08 */
CASE_F_F(log1pf, 0xbb800000, 0xbb80402b) /* -0.00390625: -0.00391389942 */
CASE_F_F(log1pf, 0xbb7fffff, 0xbb80402a) /* -0.00390624977: -0.00391389895 */
CASE_F_F(log1pf, 0x3c000000, 0x3bff0153) /* 0.0078125: 0.00778214028 */
CASE_F_F(log1pf, 0x3bffffff, 0x3bff0152) /* 0.00781249953: 0.00778213982 */
CASE_F_F(log1pf, 0xbe960000, 0xbeb18018) /* -0.29296875: -0.346680403 */
CASE_F_F(log1pf, 0xbe95ffff, 0xbeb18017) /* -0.29296872: -0.346680373 */
CASE_F_F(log1pf, 0x4e350000, 0x41a394f6) /* 759169024: 20.4477348 */
CASE_F_F(log1pf, 0x4e34ffff, 0x41a394f6) /* 759168960: 20.4477348 */
CASE_F_F(log1pf, 0x7f7fffff, 0x42b17218) /* 3.40282347e+38: 88.7228394 */
CASE_F_F(log1pf, 0x65d890d3, 0x4254d1f9) /* 1.27837837e+23: 53.2050514 */
CASE_F_F(log1pf, 0x3efd81ad, 0x3ecdeee1) /* 0.495129973: 0.402213126 */
CASE_F_F(log1pf, 0x3710001b, 0x370ffff3) /* 8.5830934e-06: 8.58305702e-06 */
CASE_F_F(log1pf, 0xb70fffe5, 0xb710000d) /* -8.58304429e-06: -8.58308067e-06 */
CASE_F_F(log1pf, 0x55185f82, 0x41efd648) /* 1.04709981e+13: 29.9796295 */
CASE_F_F(log1pf, 0x41078feb, 0x400fe5e7) /* 8.47263622: 2.24840713 */
CASE_F_F(log1pf, 0x66a8c860, 0x42595e46) /* 3.98526918e+23: 54.3420639 */
CASE_F_F(log1pf, 0xbb0ec8c4, 0xbb0ef0a5) /* -0.00217871461: -0.00218109158 */
CASE_F_F(log1pf, 0x6f31a8ec, 0x42845a89) /* 5.49830608e+28: 66.1768265 */
CASE_F_F(log1pf, 0x3770004b, 0x376fffdb) /* 1.4305183e-05: 1.43050811e-05 */
CASE_F_F(log1pf, 0xb76fffb5, 0xb7700025) /* -1.43050465e-05: -1.43051484e-05 */
CASE_F_F(log1pf, 0x4665a5a6, 0x41198725) /* 14697.4121: 9.59549427 */
CASE_F_F(log1pf, 0x5ee8984e, 0x422e4a21) /* 8.38011589e+18: 43.5723915 */
CASE_F_F(log1pf, 0x79e7ec37, 0x42a1ffb7) /* 1.50526448e+35: 80.9994431 */
CASE_F_F(log1pf, 0x3ebe9143, 0x3ea20160) /* 0.372202009: 0.31641674 */
CASE_F_F(log1pf, 0x3ddbfec3, 0x3dd0f671) /* 0.107419513: 0.10203255 */
CASE_F_F(log1pf, 0x464d572b, 0x4117bcf1) /* 13141.792: 9.48362827 */
CASE_F_F(log1pf, 0x36dedace, 0x36deda9d) /* 6.64158779e-06: 6.64156551e-06 */
CASE_F_F(log1pf, 0x66abbd63, 0x4259700e) /* 4.05509118e+23: 54.3594284 */
CASE_F_F(log1pf, 0x5d800341, 0x42265b10) /* 1.15303599e+18: 41.5889282 */
CASE_F_F(log1pf, 0x62b467ba, 0x42437434) /* 1.66394411e+21: 48.8634796 */
CASE_F_F(log1pf, 0x5f64c24a, 0x4230fee2) /* 1.64838189e+19: 44.248909 */

/* expm1f: float(float), NAN_QUIET */
CASE_F_F(expm1f, 0x00000000, 0x00000000) /* 0: 0 */
CASE_F_F(expm1f, 0x80000000, 0x80000000) /* -0: -0 */
CASE_F_F(expm1f, 0x7f800000, 0x7f800000) /* inf: inf */
CASE_F_F(expm1f, 0xff800000, 0xbf800000) /* -inf: -1 */
CASE_F_F(expm1f, 0x7fc00000, 0x7fc00000) /* nan: nan */
CASE_F_F(expm1f, 0xffc00000, 0x7fc00000) /* -nan: nan */
CASE_F_F(expm1f, 0x7fc00001, 0x7fc00000) /* nan: nan */
CASE_F_F(expm1f, 0xffc00001, 0x7fc00000) /* -nan: nan */
CASE_F_F(expm1f, 0x7fffffff, 0x7fc00000) /* nan: nan */
CASE_F_F(expm1f, 0xffffffff, 0x7fc00000) /* -nan: nan */
CASE_F_F(expm1f, 0x7f800001, 0x7fc00000) /* nan: nan */
CASE_F_F(expm1f, 0xff800001, 0x7fc00000) /* -nan: nan */
CASE_F_F(expm1f, 0x7fbfffff, 0x7fc00000) /* nan: nan */
CASE_F_F(expm1f, 0xffbfffff, 0x7fc00000) /* -nan: nan */
CASE_F_F(expm1f, 0x00000001, 0x00000001) /* 1.40129846e-45: 1.40129846e-45 */
CASE_F_F(expm1f, 0x80000001, 0x80000001) /* -1.40129846e-45: -1.40129846e-45 */
CASE_F_F(expm1f, 0x00000002, 0x00000002) /* 2.80259693e-45: 2.80259693e-45 */
CASE_F_F(expm1f, 0x80000002, 0x80000002) /* -2.80259693e-45: -2.80259693e-45 */
CASE_F_F(expm1f, 0x00000003, 0x00000003) /* 4.20389539e-45: 4.20389539e-45 */
CASE_F_F(expm1f, 0x80000003, 0x80000003) /* -4.20389539e-45: -4.20389539e-45 */
CASE_F_F(expm1f, 0x003fffff, 0x003fffff) /* 5.87747035e-39: 5.87747035e-39 */
CASE_F_F(expm1f, 0x803fffff, 0x803fffff) /* -5.87747035e-39: -5.87747035e-39 */
CASE_F_F(expm1f, 0x00400000, 0x00400000) /* 5.87747175e-39: 5.87747175e-39 */
CASE_F_F(expm1f, 0x80400000, 0x80400000) /* -5.87747175e-39: -5.87747175e-39 */
CASE_F_F(expm1f, 0x007fffff, 0x007fffff) /* 1.17549421e-38: 1.17549421e-38 */
CASE_F_F(expm1f, 0x807fffff, 0x807fffff) /* -1.17549421e-38: -1.17549421e-38 */
CASE_F_F(expm1f, 0x00800000, 0x00800000) /* 1.17549435e-38: 1.17549435e-38 */
CASE_F_F(expm1f, 0x80800000, 0x80800000) /* -1.17549435e-38: -1.17549435e-38 */
CASE_F_F(expm1f, 0x00800001, 0x00800001) /* 1.17549449e-38: 1.17549449e-38 */
CASE_F_F(expm1f, 0x80800001, 0x80800001) /* -1.17549449e-38: -1.17549449e-38 */
CASE_F_F(expm1f, 0x00ffffff, 0x00ffffff) /* 2.35098856e-38: 2.35098856e-38 */
CASE_F_F(expm1f, 0x80ffffff, 0x80ffffff) /* -2.35098856e-38: -2.35098856e-38 */
CASE_F_F(expm1f, 0x01000000, 0x01000000) /* 2.3509887e-38: 2.3509887e-38 */
CASE_F_F(expm1f, 0x81000000, 0x81000000) /* -2.3509887e-38: -2.3509887e-38 */
CASE_F_F(expm1f, 0x3e800000, 0x3e916bc8) /* 0.25: 0.284025431 */
CASE_F_F(expm1f, 0xbe800000, 0xbe62820c) /* -0.25: -0.221199214 */
CASE_F_F(expm1f, 0x3effffff, 0x3f261298) /* 0.49999997: 0.648721218 */
CASE_F_F(expm1f, 0xbeffffff, 0xbec974d0) /* -0.49999997: -0.393469334 */
CASE_F_F(expm1f, 0x3f000000, 0x3f261299) /* 0.5: 0.648721278 */
CASE_F_F(expm1f, 0xbf000000, 0xbec974d0) /* -0.5: -0.393469334 */
CASE_F_F(expm1f, 0x3f000001, 0x3f26129b) /* 0.50000006: 0.648721397 */
CASE_F_F(expm1f, 0xbf000001, 0xbec974d1) /* -0.50000006: -0.393469363 */
CASE_F_F(expm1f, 0x3f3fffff, 0x3f8ef9da) /* 0.74999994: 1.11699986 */
CASE_F_F(expm1f, 0xbf3fffff, 0xbf0712fc) /* -0.74999994: -0.527633429 */
CASE_F_F(expm1f, 0x3f400000, 0x3f8ef9db) /* 0.75: 1.11699998 */
CASE_F_F(expm1f, 0xbf400000, 0xbf0712fc) /* -0.75: -0.527633429 */
CASE_F_F(expm1f, 0x3f7fffff, 0x3fdbf0a7) /* 0.99999994: 1.71828163 */
CASE_F_F(expm1f, 0xbf7fffff, 0xbf21d2a7) /* -0.99999994: -0.63212055 */
CASE_F_F(expm1f, 0x3f800000, 0x3fdbf0a9) /* 1: 1.71828187 */
CASE_F_F(expm1f, 0xbf800000, 0xbf21d2a7) /* -1: -0.63212055 */
CASE_F_F(expm1f, 0x3f800001, 0x3fdbf0ab) /* 1.00000012: 1.7182821 */
CASE_F_F(expm1f, 0xbf800001, 0xbf21d2a8) /* -1.00000012: -0.632120609 */
CASE_F_F(expm1f, 0x3fbfffff, 0x405ed3fc) /* 1.49999988: 3.4816885 */
CASE_F_F(expm1f, 0xbfbfffff, 0xbf46e0f1) /* -1.49999988: -0.776869833 */
CASE_F_F(expm1f, 0x3fc00000, 0x405ed3fe) /* 1.5: 3.48168898 */
CASE_F_F(expm1f, 0xbfc00000, 0xbf46e0f1) /* -1.5: -0.776869833 */
CASE_F_F(expm1f, 0x3fc00001, 0x405ed401) /* 1.50000012: 3.48168969 */
CASE_F_F(expm1f, 0xbfc00001, 0xbf46e0f2) /* -1.50000012: -0.776869893 */
CASE_F_F(expm1f, 0x40000000, 0x40cc7326) /* 2: 6.38905621 */
CASE_F_F(expm1f, 0xc0000000, 0xbf5d5aab) /* -2: -0.864664733 */
CASE_F_F(expm1f, 0x401fffff, 0x4132eb7c) /* 2.49999976: 11.1824913 */
CASE_F_F(expm1f, 0xc01fffff, 0xbf6afc7a) /* -2.49999976: -0.917914987 */
CASE_F_F(expm1f, 0x40200000, 0x4132eb7f) /* 2.5: 11.1824942 */
CASE_F_F(expm1f, 0xc0200000, 0xbf6afc7a) /* -2.5: -0.917914987 */
CASE_F_F(expm1f, 0x40200001, 0x4132eb82) /* 2.50000024: 11.182497 */
CASE_F_F(expm1f, 0xc0200001, 0xbf6afc7b) /* -2.50000024: -0.917915046 */
CASE_F_F(expm1f, 0x40600000, 0x42007639) /* 3.5: 32.1154518 */
CASE_F_F(expm1f, 0xc0600000, 0xbf7844fc) /* -3.5: -0.969802618 */
CASE_F_F(expm1f, 0x40900000, 0x42b208c5) /* 4.5: 89.017128 */
CASE_F_F(expm1f, 0xc0900000, 0xbf7d27f6) /* -4.5: -0.988891006 */
CASE_F_F(expm1f, 0x41280000, 0x470dda81) /* 10.5: 36314.5039 */
CASE_F_F(expm1f, 0xc1280000, 0xbf7ffe32) /* -10.5: -0.999972463 */
CASE_F_F(expm1f, 0x41380000, 0x47c0cd63) /* 11.5: 98714.7734 */
CASE_F_F(expm1f, 0xc1380000, 0xbf7fff56) /* -11.5: -0.999989867 */
CASE_F_F(expm1f, 0x4a7fffff, 0x7f800000) /* 4194303.75: inf */
CASE_F_F(expm1f, 0xca7fffff, 0xbf800000) /* -4194303.75: -1 */
CASE_F_F(expm1f, 0x4a800000, 0x7f800000) /* 4194304: inf */
CASE_F_F(expm1f, 0xca800000, 0xbf800000) /* -4194304: -1 */
CASE_F_F(expm1f, 0x4a800001, 0x7f800000) /* 4194304.5: inf */
CASE_F_F(expm1f, 0xca800001, 0xbf800000) /* -4194304.5: -1 */
CASE_F_F(expm1f, 0x4a800003, 0x7f800000) /* 4194305.5: inf */
CASE_F_F(expm1f, 0xca800003, 0xbf800000) /* -4194305.5: -1 */
CASE_F_F(expm1f, 0x4afffffd, 0x7f800000) /* 8388606.5: inf */
CASE_F_F(expm1f, 0xcafffffd, 0xbf800000) /* -8388606.5: -1 */
CASE_F_F(expm1f, 0x4afffffe, 0x7f800000) /* 8388607: inf */
CASE_F_F(expm1f, 0xcafffffe, 0xbf800000) /* -8388607: -1 */
CASE_F_F(expm1f, 0x4affffff, 0x7f800000) /* 8388607.5: inf */
CASE_F_F(expm1f, 0xcaffffff, 0xbf800000) /* -8388607.5: -1 */
CASE_F_F(expm1f, 0x4b000000, 0x7f800000) /* 8388608: inf */
CASE_F_F(expm1f, 0xcb000000, 0xbf800000) /* -8388608: -1 */
CASE_F_F(expm1f, 0x4b000001, 0x7f800000) /* 8388609: inf */
CASE_F_F(expm1f, 0xcb000001, 0xbf800000) /* -8388609: -1 */
CASE_F_F(expm1f, 0x4b7fffff, 0x7f800000) /* 16777215: inf */
CASE_F_F(expm1f, 0xcb7fffff, 0xbf800000) /* -16777215: -1 */
CASE_F_F(expm1f, 0x4b800000, 0x7f800000) /* 16777216: inf */
CASE_F_F(expm1f, 0xcb800000, 0xbf800000) /* -16777216: -1 */
CASE_F_F(expm1f, 0x4b800001, 0x7f800000) /* 16777218: inf */
CASE_F_F(expm1f, 0xcb800001, 0xbf800000) /* -16777218: -1 */
CASE_F_F(expm1f, 0x4effffff, 0x7f800000) /* 2.14748352e+09: inf */
CASE_F_F(expm1f, 0xceffffff, 0xbf800000) /* -2.14748352e+09: -1 */
CASE_F_F(expm1f, 0x4f000000, 0x7f800000) /* 2.14748365e+09: inf */
CASE_F_F(expm1f, 0xcf000000, 0xbf800000) /* -2.14748365e+09: -1 */
CASE_F_F(expm1f, 0x5effffff, 0x7f800000) /* 9.22337149e+18: inf */
CASE_F_F(expm1f, 0xdeffffff, 0xbf800000) /* -9.22337149e+18: -1 */
CASE_F_F(expm1f, 0x5f000000, 0x7f800000) /* 9.22337204e+18: inf */
CASE_F_F(expm1f, 0xdf000000, 0xbf800000) /* -9.22337204e+18: -1 */
CASE_F_F(expm1f, 0x5f000001, 0x7f800000) /* 9.22337314e+18: inf */
CASE_F_F(expm1f, 0xdf000001, 0xbf800000) /* -9.22337314e+18: -1 */
CASE_F_F(expm1f, 0x7f000000, 0x7f800000) /* 1.70141183e+38: inf */
CASE_F_F(expm1f, 0xff000000, 0xbf800000) /* -1.70141183e+38: -1 */
CASE_F_F(expm1f, 0x7f7fffff, 0x7f800000) /* 3.40282347e+38: inf */
CASE_F_F(expm1f, 0xff7fffff, 0xbf800000) /* -3.40282347e+38: -1 */
CASE_F_F(expm1f, 0x407fffff, 0x4256647e) /* 3.99999976: 53.5981369 */
CASE_F_F(expm1f, 0xc07fffff, 0xbf7b4faa) /* -3.99999976: -0.981684327 */
CASE_F_F(expm1f, 0x40800000, 0x42566481) /* 4: 53.5981483 */
CASE_F_F(expm1f, 0xc0800000, 0xbf7b4fab) /* -4: -0.981684387 */
CASE_F_F(expm1f, 0x40800001, 0x42566488) /* 4.00000048: 53.598175 */
CASE_F_F(expm1f, 0xc0800001, 0xbf7b4fab) /* -4.00000048: -0.981684387 */
CASE_F_F(expm1f, 0x41100000, 0x45fd30ac) /* 9: 8102.08398 */
CASE_F_F(expm1f, 0xc1100000, 0xbf7ff7ea) /* -9: -0.999876618 */
CASE_F_F(expm1f, 0x3e800001, 0x3e916bc9) /* 0.25000003: 0.28402546 */
CASE_F_F(expm1f, 0xbe800001, 0xbe62820e) /* -0.25000003: -0.221199244 */
CASE_F_F(expm1f, 0x32ffffff, 0x32ffffff) /* 2.98023206e-08: 2.98023206e-08 */
CASE_F_F(expm1f, 0x33000000, 0x33000000) /* 2.98023224e-08: 2.98023224e-08 */
CASE_F_F(expm1f, 0xb2ffffff, 0xb2ffffff) /* -2.98023206e-08: -2.98023206e-08 */
CASE_F_F(expm1f, 0xb3000000, 0xb3000000) /* -2.98023224e-08: -2.98023224e-08 */
CASE_F_F(expm1f, 0x3bb17217, 0x3bb1ed4f) /* 0.0054152119: 0.00542990072 */
CASE_F_F(expm1f, 0x3bb17218, 0x3bb1ed50) /* 0.00541521236: 0.00542990118 */
CASE_F_F(expm1f, 0xbbb17217, 0xbbb0f751) /* -0.0054152119: -0.00540057616 */
CASE_F_F(expm1f, 0xbbb17218, 0xbbb0f752) /* -0.00541521236: -0.00540057663 */
CASE_F_F(expm1f, 0xc18aa122, 0xbf7fffff) /* -17.3286781: -0.99999994 */
CASE_F_F(expm1f, 0xc18aa123, 0xbf800000) /* -17.32868: -1 */
CASE_F_F(expm1f, 0xc18fffff, 0xbf800000) /* -17.9999981: -1 */
CASE_F_F(expm1f, 0xc1900000, 0xbf800000) /* -18: -1 */
CASE_F_F(expm1f, 0x42b17217, 0x7f7fff84) /* 88.7228317: 3.40279852e+38 */
CASE_F_F(expm1f, 0x42b17218, 0x7f800000) /* 88.7228394: inf */
CASE_F_F(expm1f, 0x42b1ffff, 0x7f800000) /* 88.9999924: inf */
CASE_F_F(expm1f, 0x42b20000, 0x7f800000) /* 89: inf */
CASE_F_F(expm1f, 0x4212ecf0, 0x59fe9dff) /* 36.7313843: 8.95854533e+15 */
CASE_F_F(expm1f, 0x4212ecf1, 0x59fe9e3f) /* 36.7313881: 8.95857969e+15 */
CASE_F_F(expm1f, 0x3dc252dd, 0x3dcbd76b) /* 0.0948846117: 0.0995319709 */
CASE_F_F(expm1f, 0x3a254e7a, 0x3a255bd3) /* 0.000630594441: 0.000630793336 */
CASE_F_F(expm1f, 0x34ca62c1, 0x34ca62c3) /* 3.76972849e-07: 3.76972906e-07 */
CASE_F_F(expm1f, 0xb675cbfc, 0xb675cbdf) /* -3.66265795e-06: -3.66265135e-06 */
CASE_F_F(expm1f, 0x33b504f3, 0x33b504f3) /* 8.42936956e-08: 8.42936956e-08 */
CASE_F_F(expm1f, 0xbb7b3b6c, 0xbb7ac04e) /* -0.00383349787: -0.00382615952 */
CASE_F_F(expm1f, 0x36322b1b, 0x36322b2a) /* 2.65491576e-06: 2.65491917e-06 */
CASE_F_F(expm1f, 0xb3800000, 0xb3800000) /* -5.96046448e-08: -5.96046448e-08 */
CASE_F_F(expm1f, 0x40315b33, 0x416fa47d) /* 2.77119136: 14.9776583 */
CASE_F_F(expm1f, 0x4001b249, 0x40d2cd14) /* 2.02650666: 6.58753395 */
CASE_F_F(expm1f, 0x37b61385, 0x37b61407) /* 2.17051802e-05: 2.17054167e-05 */
CASE_F_F(expm1f, 0x4288942b, 0x70b7a4c5) /* 68.2893906: 4.54679608e+29 */
CASE_F_F(expm1f, 0x3b643f1b, 0x3b64a4fa) /* 0.00348276529: 0.00348883728 */
CASE_F_F(expm1f, 0x350f1bbc, 0x350f1bbe) /* 5.33120101e-07: 5.33120215e-07 */
CASE_F_F(expm1f, 0x3b234e53, 0x3b238274) /* 0.0024918511: 0.00249495823 */
CASE_F_F(expm1f, 0x35c542de, 0x35c542e8) /* 1.46971047e-06: 1.46971161e-06 */
CASE_F_F(expm1f, 0xc169ee19, 0xbf7ffff8) /* -14.6206293: -0.999999523 */
CASE_F_F(expm1f, 0x3fe67199, 0x40a1a7a6) /* 1.80034173: 5.0517149 */
CASE_F_F(expm1f, 0x3cbc3c2a, 0x3cbe6a0f) /* 0.0229779072: 0.0232439321 */
CASE_F_F(expm1f, 0x34000000, 0x34000001) /* 1.1920929e-07: 1.19209304e-07 */
CASE_F_F(expm1f, 0x3b2401fd, 0x3b243692) /* 0.00250255992: 0.00250569405 */
CASE_F_F(expm1f, 0xbdb4065d, 0xbdac56e0) /* -0.087902762: -0.0841500759 */
CASE_F_F(expm1f, 0xbcde0d30, 0xbcdb11ae) /* -0.0271058977: -0.0267418288 */
CASE_F_F(expm1f, 0x3e35bec5, 0x3e46df32) /* 0.177485541: 0.194210798 */

/* powf: float(float, float), sampled, NAN_QUIET */
CASE_F_FF(powf, 0x00000000, 0x00000000, 0x3f800000) /* 0, 0: 1 */
CASE_F_FF(powf, 0x00000000, 0x80000000, 0x3f800000) /* 0, -0: 1 */
CASE_F_FF(powf, 0x00000000, 0x00000001, 0x00000000) /* 0, 1.40129846e-45: 0 */
CASE_F_FF(powf, 0x00000000, 0x80000001, 0x7f800000) /* 0, -1.40129846e-45: inf */
CASE_F_FF(powf, 0x00000000, 0x00800000, 0x00000000) /* 0, 1.17549435e-38: 0 */
CASE_F_FF(powf, 0x00000000, 0x3e800000, 0x00000000) /* 0, 0.25: 0 */
CASE_F_FF(powf, 0x00000000, 0x3f000000, 0x00000000) /* 0, 0.5: 0 */
CASE_F_FF(powf, 0x00000000, 0xbf000000, 0x7f800000) /* 0, -0.5: inf */
CASE_F_FF(powf, 0x00000000, 0x3f800000, 0x00000000) /* 0, 1: 0 */
CASE_F_FF(powf, 0x00000000, 0xbf800000, 0x7f800000) /* 0, -1: inf */
CASE_F_FF(powf, 0x00000000, 0x3f800001, 0x00000000) /* 0, 1.00000012: 0 */
CASE_F_FF(powf, 0x00000000, 0x3f7fffff, 0x00000000) /* 0, 0.99999994: 0 */
CASE_F_FF(powf, 0x00000000, 0xbf800001, 0x7f800000) /* 0, -1.00000012: inf */
CASE_F_FF(powf, 0x00000000, 0x3fc00000, 0x00000000) /* 0, 1.5: 0 */
CASE_F_FF(powf, 0x00000000, 0xbfc00000, 0x7f800000) /* 0, -1.5: inf */
CASE_F_FF(powf, 0x00000000, 0x40000000, 0x00000000) /* 0, 2: 0 */
CASE_F_FF(powf, 0x00000000, 0xc0000000, 0x7f800000) /* 0, -2: inf */
CASE_F_FF(powf, 0x00000000, 0x40400000, 0x00000000) /* 0, 3: 0 */
CASE_F_FF(powf, 0x00000000, 0xc0400000, 0x7f800000) /* 0, -3: inf */
CASE_F_FF(powf, 0x00000000, 0x4b000001, 0x00000000) /* 0, 8388609: 0 */
CASE_F_FF(powf, 0x00000000, 0xcb000001, 0x7f800000) /* 0, -8388609: inf */
CASE_F_FF(powf, 0x00000000, 0x4b800000, 0x00000000) /* 0, 16777216: 0 */
CASE_F_FF(powf, 0x00000000, 0x4b800001, 0x00000000) /* 0, 16777218: 0 */
CASE_F_FF(powf, 0x00000000, 0xcb800001, 0x7f800000) /* 0, -16777218: inf */
CASE_F_FF(powf, 0x00000000, 0x7f7fffff, 0x00000000) /* 0, 3.40282347e+38: 0 */
CASE_F_FF(powf, 0x00000000, 0xff7fffff, 0x7f800000) /* 0, -3.40282347e+38: inf */
CASE_F_FF(powf, 0x00000000, 0x7f800000, 0x00000000) /* 0, inf: 0 */
CASE_F_FF(powf, 0x00000000, 0xff800000, 0x7f800000) /* 0, -inf: inf */
CASE_F_FF(powf, 0x00000000, 0x7fc00000, 0x7fc00000) /* 0, nan: nan */
CASE_F_FF(powf, 0x00000000, 0xffc00000, 0x7fc00000) /* 0, -nan: nan */
CASE_F_FF(powf, 0x00000000, 0x7fa00000, 0x7fc00000) /* 0, nan: nan */
CASE_F_FF(powf, 0x80000000, 0x00000000, 0x3f800000) /* -0, 0: 1 */
CASE_F_FF(powf, 0x80000000, 0x80000000, 0x3f800000) /* -0, -0: 1 */
CASE_F_FF(powf, 0x80000000, 0x00000001, 0x00000000) /* -0, 1.40129846e-45: 0 */
CASE_F_FF(powf, 0x80000000, 0x80000001, 0x7f800000) /* -0, -1.40129846e-45: inf */
CASE_F_FF(powf, 0x80000000, 0x00800000, 0x00000000) /* -0, 1.17549435e-38: 0 */
CASE_F_FF(powf, 0x80000000, 0x3e800000, 0x00000000) /* -0, 0.25: 0 */
CASE_F_FF(powf, 0x80000000, 0x3f000000, 0x00000000) /* -0, 0.5: 0 */
CASE_F_FF(powf, 0x80000000, 0xbf000000, 0x7f800000) /* -0, -0.5: inf */
CASE_F_FF(powf, 0x80000000, 0x3f800000, 0x80000000) /* -0, 1: -0 */
CASE_F_FF(powf, 0x80000000, 0xbf800000, 0xff800000) /* -0, -1: -inf */
CASE_F_FF(powf, 0x80000000, 0x3f800001, 0x00000000) /* -0, 1.00000012: 0 */
CASE_F_FF(powf, 0x80000000, 0x3f7fffff, 0x00000000) /* -0, 0.99999994: 0 */
CASE_F_FF(powf, 0x80000000, 0xbf800001, 0x7f800000) /* -0, -1.00000012: inf */
CASE_F_FF(powf, 0x80000000, 0x3fc00000, 0x00000000) /* -0, 1.5: 0 */
CASE_F_FF(powf, 0x80000000, 0xbfc00000, 0x7f800000) /* -0, -1.5: inf */
CASE_F_FF(powf, 0x80000000, 0x40000000, 0x00000000) /* -0, 2: 0 */
CASE_F_FF(powf, 0x80000000, 0xc0000000, 0x7f800000) /* -0, -2: inf */
CASE_F_FF(powf, 0x80000000, 0x40400000, 0x80000000) /* -0, 3: -0 */
CASE_F_FF(powf, 0x80000000, 0xc0400000, 0xff800000) /* -0, -3: -inf */
CASE_F_FF(powf, 0x80000000, 0x4b000001, 0x80000000) /* -0, 8388609: -0 */
CASE_F_FF(powf, 0x80000000, 0xcb000001, 0xff800000) /* -0, -8388609: -inf */
CASE_F_FF(powf, 0x80000000, 0x4b800000, 0x00000000) /* -0, 16777216: 0 */
CASE_F_FF(powf, 0x80000000, 0x4b800001, 0x00000000) /* -0, 16777218: 0 */
CASE_F_FF(powf, 0x80000000, 0xcb800001, 0x7f800000) /* -0, -16777218: inf */
CASE_F_FF(powf, 0x80000000, 0x7f7fffff, 0x00000000) /* -0, 3.40282347e+38: 0 */
CASE_F_FF(powf, 0x80000000, 0xff7fffff, 0x7f800000) /* -0, -3.40282347e+38: inf */
CASE_F_FF(powf, 0x80000000, 0x7f800000, 0x00000000) /* -0, inf: 0 */
CASE_F_FF(powf, 0x80000000, 0xff800000, 0x7f800000) /* -0, -inf: inf */
CASE_F_FF(powf, 0x80000000, 0x7fc00000, 0x7fc00000) /* -0, nan: nan */
CASE_F_FF(powf, 0x80000000, 0xffc00000, 0x7fc00000) /* -0, -nan: nan */
CASE_F_FF(powf, 0x80000000, 0x7fa00000, 0x7fc00000) /* -0, nan: nan */
CASE_F_FF(powf, 0x00000001, 0x00000000, 0x3f800000) /* 1.40129846e-45, 0: 1 */
CASE_F_FF(powf, 0x00000001, 0x80000000, 0x3f800000) /* 1.40129846e-45, -0: 1 */
CASE_F_FF(powf, 0x00000001, 0x00000001, 0x3f800000) /* 1.40129846e-45, 1.40129846e-45: 1 */
CASE_F_FF(powf, 0x00000001, 0x80000001, 0x3f800000) /* 1.40129846e-45, -1.40129846e-45: 1 */
CASE_F_FF(powf, 0x00000001, 0x00800000, 0x3f800000) /* 1.40129846e-45, 1.17549435e-38: 1 */
CASE_F_FF(powf, 0x00000001, 0x3e800000, 0x2cd744fd) /* 1.40129846e-45, 0.25: 6.11832677e-12 */
CASE_F_FF(powf, 0x00000001, 0x3f000000, 0x1a3504f3) /* 1.40129846e-45, 0.5: 3.74339207e-23 */
CASE_F_FF(powf, 0x00000001, 0xbf000000, 0x64b504f3) /* 1.40129846e-45, -0.5: 2.67137384e+22 */
CASE_F_FF(powf, 0x00000001, 0x3f800000, 0x00000001) /* 1.40129846e-45, 1: 1.40129846e-45 */
CASE_F_FF(powf, 0x00000001, 0xbf800000, 0x7f800000) /* 1.40129846e-45, -1: inf */
CASE_F_FF(powf, 0x00000001, 0x3f800001, 0x00000001) /* 1.40129846e-45, 1.00000012: 1.40129846e-45 */
CASE_F_FF(powf, 0x00000001, 0x3f7fffff, 0x00000001) /* 1.40129846e-45, 0.99999994: 1.40129846e-45 */
CASE_F_FF(powf, 0x00000001, 0xbf800001, 0x7f800000) /* 1.40129846e-45, -1.00000012: inf */
CASE_F_FF(powf, 0x00000001, 0x3fc00000, 0x00000000) /* 1.40129846e-45, 1.5: 0 */
CASE_F_FF(powf, 0x00000001, 0xbfc00000, 0x7f800000) /* 1.40129846e-45, -1.5: inf */
CASE_F_FF(powf, 0x00000001, 0x40000000, 0x00000000) /* 1.40129846e-45, 2: 0 */
CASE_F_FF(powf, 0x00000001, 0xc0000000, 0x7f800000) /* 1.40129846e-45, -2: inf */
CASE_F_FF(powf, 0x00000001, 0x40400000, 0x00000000) /* 1.40129846e-45, 3: 0 */
CASE_F_FF(powf, 0x00000001, 0xc0400000, 0x7f800000) /* 1.40129846e-45, -3: inf */
CASE_F_FF(powf, 0x00000001, 0x4b000001, 0x00000000) /* 1.40129846e-45, 8388609: 0 */
CASE_F_FF(powf, 0x00000001, 0xcb000001, 0x7f800000) /* 1.40129846e-45, -8388609: inf */
CASE_F_FF(powf, 0x00000001, 0x4b800000, 0x00000000) /* 1.40129846e-45, 16777216: 0 */
CASE_F_FF(powf, 0x00000001, 0x4b800001, 0x00000000) /* 1.40129846e-45, 16777218: 0 */
CASE_F_FF(powf, 0x00000001, 0xcb800001, 0x7f800000) /* 1.40129846e-45, -16777218: inf */
CASE_F_FF(powf, 0x00000001, 0x7f7fffff, 0x00000000) /* 1.40129846e-45, 3.40282347e+38: 0 */
CASE_F_FF(powf, 0x00000001, 0xff7fffff, 0x7f800000) /* 1.40129846e-45, -3.40282347e+38: inf */
CASE_F_FF(powf, 0x00000001, 0x7f800000, 0x00000000) /* 1.40129846e-45, inf: 0 */
CASE_F_FF(powf, 0x00000001, 0xff800000, 0x7f800000) /* 1.40129846e-45, -inf: inf */
CASE_F_FF(powf, 0x00000001, 0x7fc00000, 0x7fc00000) /* 1.40129846e-45, nan: nan */
CASE_F_FF(powf, 0x00000001, 0xffc00000, 0x7fc00000) /* 1.40129846e-45, -nan: nan */
CASE_F_FF(powf, 0x00000001, 0x7fa00000, 0x7fc00000) /* 1.40129846e-45, nan: nan */
CASE_F_FF(powf, 0x80000001, 0x00000000, 0x3f800000) /* -1.40129846e-45, 0: 1 */
CASE_F_FF(powf, 0x80000001, 0x80000000, 0x3f800000) /* -1.40129846e-45, -0: 1 */
CASE_F_FF(powf, 0x80000001, 0x00000001, 0x7fc00000) /* -1.40129846e-45, 1.40129846e-45: nan */
CASE_F_FF(powf, 0x80000001, 0x80000001, 0x7fc00000) /* -1.40129846e-45, -1.40129846e-45: nan */
CASE_F_FF(powf, 0x80000001, 0x00800000, 0x7fc00000) /* -1.40129846e-45, 1.17549435e-38: nan */
CASE_F_FF(powf, 0x80000001, 0x3e800000, 0x7fc00000) /* -1.40129846e-45, 0.25: nan */
CASE_F_FF(powf, 0x80000001, 0x3f000000, 0x7fc00000) /* -1.40129846e-45, 0.5: nan */
CASE_F_FF(powf, 0x80000001, 0xbf000000, 0x7fc00000) /* -1.40129846e-45, -0.5: nan */
CASE_F_FF(powf, 0x80000001, 0x3f800000, 0x80000001) /* -1.40129846e-45, 1: -1.40129846e-45 */
CASE_F_FF(powf, 0x80000001, 0xbf800000, 0xff800000) /* -1.40129846e-45, -1: -inf */
CASE_F_FF(powf, 0x80000001, 0x3f800001, 0x7fc00000) /* -1.40129846e-45, 1.00000012: nan */
CASE_F_FF(powf, 0x80000001, 0x3f7fffff, 0x7fc00000) /* -1.40129846e-45, 0.99999994: nan */
CASE_F_FF(powf, 0x80000001, 0xbf800001, 0x7fc00000) /* -1.40129846e-45, -1.00000012: nan */
CASE_F_FF(powf, 0x80000001, 0x3fc00000, 0x7fc00000) /* -1.40129846e-45, 1.5: nan */
CASE_F_FF(powf, 0x80000001, 0xbfc00000, 0x7fc00000) /* -1.40129846e-45, -1.5: nan */
CASE_F_FF(powf, 0x80000001, 0x40000000, 0x00000000) /* -1.40129846e-45, 2: 0 */
CASE_F_FF(powf, 0x80000001, 0xc0000000, 0x7f800000) /* -1.40129846e-45, -2: inf */
CASE_F_FF(powf, 0x80000001, 0x40400000, 0x80000000) /* -1.40129846e-45, 3: -0 */
CASE_F_FF(powf, 0x80000001, 0xc0400000, 0xff800000) /* -1.40129846e-45, -3: -inf */
CASE_F_FF(powf, 0x80000001, 0x4b000001, 0x80000000) /* -1.40129846e-45, 8388609: -0 */
CASE_F_FF(powf, 0x80000001, 0xcb000001, 0xff800000) /* -1.40129846e-45, -8388609: -inf */
CASE_F_FF(powf, 0x80000001, 0x4b800000, 0x00000000) /* -1.40129846e-45, 16777216: 0 */
CASE_F_FF(powf, 0x80000001, 0x4b800001, 0x00000000) /* -1.40129846e-45, 16777218: 0 */
CASE_F_FF(powf, 0x80000001, 0xcb800001, 0x7f800000) /* -1.40129846e-45, -16777218: inf */
CASE_F_FF(powf, 0x80000001, 0x7f7fffff, 0x00000000) /* -1.40129846e-45, 3.40282347e+38: 0 */
CASE_F_FF(powf, 0x80000001, 0xff7fffff, 0x7f800000) /* -1.40129846e-45, -3.40282347e+38: inf */
CASE_F_FF(powf, 0x80000001, 0x7f800000, 0x00000000) /* -1.40129846e-45, inf: 0 */
CASE_F_FF(powf, 0x80000001, 0xff800000, 0x7f800000) /* -1.40129846e-45, -inf: inf */
CASE_F_FF(powf, 0x80000001, 0x7fc00000, 0x7fc00000) /* -1.40129846e-45, nan: nan */
CASE_F_FF(powf, 0x80000001, 0xffc00000, 0x7fc00000) /* -1.40129846e-45, -nan: nan */
CASE_F_FF(powf, 0x80000001, 0x7fa00000, 0x7fc00000) /* -1.40129846e-45, nan: nan */
CASE_F_FF(powf, 0x00800000, 0x00000000, 0x3f800000) /* 1.17549435e-38, 0: 1 */
CASE_F_FF(powf, 0x00800000, 0x80000000, 0x3f800000) /* 1.17549435e-38, -0: 1 */
CASE_F_FF(powf, 0x00800000, 0x00000001, 0x3f800000) /* 1.17549435e-38, 1.40129846e-45: 1 */
CASE_F_FF(powf, 0x00800000, 0x80000001, 0x3f800000) /* 1.17549435e-38, -1.40129846e-45: 1 */
CASE_F_FF(powf, 0x00800000, 0x00800000, 0x3f800000) /* 1.17549435e-38, 1.17549435e-38: 1 */
CASE_F_FF(powf, 0x00800000, 0x3e800000, 0x2fb504f3) /* 1.17549435e-38, 0.25: 3.29272248e-10 */
CASE_F_FF(powf, 0x00800000, 0x3f000000, 0x20000000) /* 1.17549435e-38, 0.5: 1.08420217e-19 */
CASE_F_FF(powf, 0x00800000, 0xbf000000, 0x5f000000) /* 1.17549435e-38, -0.5: 9.22337204e+18 */
CASE_F_FF(powf, 0x00800000, 0x3f800000, 0x00800000) /* 1.17549435e-38, 1: 1.17549435e-38 */
CASE_F_FF(powf, 0x00800000, 0xbf800000, 0x7e800000) /* 1.17549435e-38, -1: 8.50705917e+37 */
CASE_F_FF(powf, 0x00800000, 0x3f800001, 0x007fffa9) /* 1.17549435e-38, 1.00000012: 1.17548216e-38 */
CASE_F_FF(powf, 0x00800000, 0x3f7fffff, 0x0080002c) /* 1.17549435e-38, 0.99999994: 1.17550052e-38 */
CASE_F_FF(powf, 0x00800000, 0xbf800001, 0x7e800057) /* 1.17549435e-38, -1.00000012: 8.5071474e+37 */
CASE_F_FF(powf, 0x00800000, 0x3fc00000, 0x00000000) /* 1.17549435e-38, 1.5: 0 */
CASE_F_FF(powf, 0x00800000, 0xbfc00000, 0x7f800000) /* 1.17549435e-38, -1.5: inf */
CASE_F_FF(powf, 0x00800000, 0x40000000, 0x00000000) /* 1.17549435e-38, 2: 0 */
CASE_F_FF(powf, 0x00800000, 0xc0000000, 0x7f800000) /* 1.17549435e-38, -2: inf */
CASE_F_FF(powf, 0x00800000, 0x40400000, 0x00000000) /* 1.17549435e-38, 3: 0 */
CASE_F_FF(powf, 0x00800000, 0xc0400000, 0x7f800000) /* 1.17549435e-38, -3: inf */
CASE_F_FF(powf, 0x00800000, 0x4b000001, 0x00000000) /* 1.17549435e-38, 8388609: 0 */
CASE_F_FF(powf, 0x00800000, 0xcb000001, 0x7f800000) /* 1.17549435e-38, -8388609: inf */
CASE_F_FF(powf, 0x00800000, 0x4b800000, 0x00000000) /* 1.17549435e-38, 16777216: 0 */
CASE_F_FF(powf, 0x00800000, 0x4b800001, 0x00000000) /* 1.17549435e-38, 16777218: 0 */
CASE_F_FF(powf, 0x00800000, 0xcb800001, 0x7f800000) /* 1.17549435e-38, -16777218: inf */
CASE_F_FF(powf, 0x00800000, 0x7f7fffff, 0x00000000) /* 1.17549435e-38, 3.40282347e+38: 0 */
CASE_F_FF(powf, 0x00800000, 0xff7fffff, 0x7f800000) /* 1.17549435e-38, -3.40282347e+38: inf */
CASE_F_FF(powf, 0x00800000, 0x7f800000, 0x00000000) /* 1.17549435e-38, inf: 0 */
CASE_F_FF(powf, 0x00800000, 0xff800000, 0x7f800000) /* 1.17549435e-38, -inf: inf */
CASE_F_FF(powf, 0x00800000, 0x7fc00000, 0x7fc00000) /* 1.17549435e-38, nan: nan */
CASE_F_FF(powf, 0x00800000, 0xffc00000, 0x7fc00000) /* 1.17549435e-38, -nan: nan */
CASE_F_FF(powf, 0x00800000, 0x7fa00000, 0x7fc00000) /* 1.17549435e-38, nan: nan */
CASE_F_FF(powf, 0x3e800000, 0x00000000, 0x3f800000) /* 0.25, 0: 1 */
CASE_F_FF(powf, 0x3e800000, 0x80000000, 0x3f800000) /* 0.25, -0: 1 */
CASE_F_FF(powf, 0x3e800000, 0x00000001, 0x3f800000) /* 0.25, 1.40129846e-45: 1 */
CASE_F_FF(powf, 0x3e800000, 0x80000001, 0x3f800000) /* 0.25, -1.40129846e-45: 1 */
CASE_F_FF(powf, 0x3e800000, 0x00800000, 0x3f800000) /* 0.25, 1.17549435e-38: 1 */
CASE_F_FF(powf, 0x3e800000, 0x3e800000, 0x3f3504f3) /* 0.25, 0.25: 0.707106769 */
CASE_F_FF(powf, 0x3e800000, 0x3f000000, 0x3f000000) /* 0.25, 0.5: 0.5 */
CASE_F_FF(powf, 0x3e800000, 0xbf000000, 0x40000000) /* 0.25, -0.5: 2 */
CASE_F_FF(powf, 0x3e800000, 0x3f800000, 0x3e800000) /* 0.25, 1: 0.25 */
CASE_F_FF(powf, 0x3e800000, 0xbf800000, 0x40800000) /* 0.25, -1: 4 */
CASE_F_FF(powf, 0x3e800000, 0x3f800001, 0x3e7ffffd) /* 0.25, 1.00000012: 0.249999955 */
CASE_F_FF(powf, 0x3e800000, 0x3f7fffff, 0x3e800001) /* 0.25, 0.99999994: 0.25000003 */
CASE_F_FF(powf, 0x3e800000, 0xbf800001, 0x40800001) /* 0.25, -1.00000012: 4.00000048 */
CASE_F_FF(powf, 0x3e800000, 0x3fc00000, 0x3e000000) /* 0.25, 1.5: 0.125 */
CASE_F_FF(powf, 0x3e800000, 0xbfc00000, 0x41000000) /* 0.25, -1.5: 8 */
CASE_F_FF(powf, 0x3e800000, 0x40000000, 0x3d800000) /* 0.25, 2: 0.0625 */
CASE_F_FF(powf, 0x3e800000, 0xc0000000, 0x41800000) /* 0.25, -2: 16 */
CASE_F_FF(powf, 0x3e800000, 0x40400000, 0x3c800000) /* 0.25, 3: 0.015625 */
CASE_F_FF(powf, 0x3e800000, 0xc0400000, 0x42800000) /* 0.25, -3: 64 */
CASE_F_FF(powf, 0x3e800000, 0x4b000001, 0x00000000) /* 0.25, 8388609: 0 */
CASE_F_FF(powf, 0x3e800000, 0xcb000001, 0x7f800000) /* 0.25, -8388609: inf */
CASE_F_FF(powf, 0x3e800000, 0x4b800000, 0x00000000) /* 0.25, 16777216: 0 */
CASE_F_FF(powf, 0x3e800000, 0x4b800001, 0x00000000) /* 0.25, 16777218: 0 */
CASE_F_FF(powf, 0x3e800000, 0xcb800001, 0x7f800000) /* 0.25, -16777218: inf */
CASE_F_FF(powf, 0x3e800000, 0x7f7fffff, 0x00000000) /* 0.25, 3.40282347e+38: 0 */
CASE_F_FF(powf, 0x3e800000, 0xff7fffff, 0x7f800000) /* 0.25, -3.40282347e+38: inf */
CASE_F_FF(powf, 0x3e800000, 0x7f800000, 0x00000000) /* 0.25, inf: 0 */
CASE_F_FF(powf, 0x3e800000, 0xff800000, 0x7f800000) /* 0.25, -inf: inf */
CASE_F_FF(powf, 0x3e800000, 0x7fc00000, 0x7fc00000) /* 0.25, nan: nan */
CASE_F_FF(powf, 0x3e800000, 0xffc00000, 0x7fc00000) /* 0.25, -nan: nan */
CASE_F_FF(powf, 0x3e800000, 0x7fa00000, 0x7fc00000) /* 0.25, nan: nan */
CASE_F_FF(powf, 0x3f000000, 0x00000000, 0x3f800000) /* 0.5, 0: 1 */
CASE_F_FF(powf, 0x3f000000, 0x80000000, 0x3f800000) /* 0.5, -0: 1 */
CASE_F_FF(powf, 0x3f000000, 0x00000001, 0x3f800000) /* 0.5, 1.40129846e-45: 1 */
CASE_F_FF(powf, 0x3f000000, 0x80000001, 0x3f800000) /* 0.5, -1.40129846e-45: 1 */
CASE_F_FF(powf, 0x3f000000, 0x00800000, 0x3f800000) /* 0.5, 1.17549435e-38: 1 */
CASE_F_FF(powf, 0x3f000000, 0x3e800000, 0x3f5744fd) /* 0.5, 0.25: 0.840896428 */
CASE_F_FF(powf, 0x3f000000, 0x3f000000, 0x3f3504f3) /* 0.5, 0.5: 0.707106769 */
CASE_F_FF(powf, 0x3f000000, 0xbf000000, 0x3fb504f3) /* 0.5, -0.5: 1.41421354 */
CASE_F_FF(powf, 0x3f000000, 0x3f800000, 0x3f000000) /* 0.5, 1: 0.5 */
CASE_F_FF(powf, 0x3f000000, 0xbf800000, 0x40000000) /* 0.5, -1: 2 */
CASE_F_FF(powf, 0x3f000000, 0x3f800001, 0x3effffff) /* 0.5, 1.00000012: 0.49999997 */
CASE_F_FF(powf, 0x3f000000, 0x3f7fffff, 0x3f000000) /* 0.5, 0.99999994: 0.5 */
CASE_F_FF(powf, 0x3f000000, 0xbf800001, 0x40000001) /* 0.5, -1.00000012: 2.00000024 */
CASE_F_FF(powf, 0x3f000000, 0x3fc00000, 0x3eb504f3) /* 0.5, 1.5: 0.353553385 */
CASE_F_FF(powf, 0x3f000000, 0xbfc00000, 0x403504f3) /* 0.5, -1.5: 2.82842708 */
CASE_F_FF(powf, 0x3f000000, 0x40000000, 0x3e800000) /* 0.5, 2: 0.25 */
CASE_F_FF(powf, 0x3f000000, 0xc0000000, 0x40800000) /* 0.5, -2: 4 */
CASE_F_FF(powf, 0x3f000000, 0x40400000, 0x3e000000) /* 0.5, 3: 0.125 */
CASE_F_FF(powf, 0x3f000000, 0xc0400000, 0x41000000) /* 0.5, -3: 8 */
CASE_F_FF(powf, 0x3f000000, 0x4b000001, 0x00000000) /* 0.5, 8388609: 0 */
CASE_F_FF(powf, 0x3f000000, 0xcb000001, 0x7f800000) /* 0.5, -8388609: inf */
CASE_F_FF(powf, 0x3f000000, 0x4b800000, 0x00000000) /* 0.5, 16777216: 0 */
CASE_F_FF(powf, 0x3f000000, 0x4b800001, 0x00000000) /* 0.5, 16777218: 0 */
CASE_F_FF(powf, 0x3f000000, 0xcb800001, 0x7f800000) /* 0.5, -16777218: inf */
CASE_F_FF(powf, 0x3f000000, 0x7f7fffff, 0x00000000) /* 0.5, 3.40282347e+38: 0 */
CASE_F_FF(powf, 0x3f000000, 0xff7fffff, 0x7f800000) /* 0.5, -3.40282347e+38: inf */
CASE_F_FF(powf, 0x3f000000, 0x7f800000, 0x00000000) /* 0.5, inf: 0 */
CASE_F_FF(powf, 0x3f000000, 0xff800000, 0x7f800000) /* 0.5, -inf: inf */
CASE_F_FF(powf, 0x3f000000, 0x7fc00000, 0x7fc00000) /* 0.5, nan: nan */
CASE_F_FF(powf, 0x3f000000, 0xffc00000, 0x7fc00000) /* 0.5, -nan: nan */
CASE_F_FF(powf, 0x3f000000, 0x7fa00000, 0x7fc00000) /* 0.5, nan: nan */
CASE_F_FF(powf, 0xbf000000, 0x00000000, 0x3f800000) /* -0.5, 0: 1 */
CASE_F_FF(powf, 0xbf000000, 0x80000000, 0x3f800000) /* -0.5, -0: 1 */
CASE_F_FF(powf, 0xbf000000, 0x00000001, 0x7fc00000) /* -0.5, 1.40129846e-45: nan */
CASE_F_FF(powf, 0xbf000000, 0x80000001, 0x7fc00000) /* -0.5, -1.40129846e-45: nan */
CASE_F_FF(powf, 0xbf000000, 0x00800000, 0x7fc00000) /* -0.5, 1.17549435e-38: nan */
CASE_F_FF(powf, 0xbf000000, 0x3e800000, 0x7fc00000) /* -0.5, 0.25: nan */
CASE_F_FF(powf, 0xbf000000, 0x3f000000, 0x7fc00000) /* -0.5, 0.5: nan */
CASE_F_FF(powf, 0xbf000000, 0xbf000000, 0x7fc00000) /* -0.5, -0.5: nan */
CASE_F_FF(powf, 0xbf000000, 0x3f800000, 0xbf000000) /* -0.5, 1: -0.5 */
CASE_F_FF(powf, 0xbf000000, 0xbf800000, 0xc0000000) /* -0.5, -1: -2 */
CASE_F_FF(powf, 0xbf000000, 0x3f800001, 0x7fc00000) /* -0.5, 1.00000012: nan */
CASE_F_FF(powf, 0xbf000000, 0x3f7fffff, 0x7fc00000) /* -0.5, 0.99999994: nan */
CASE_F_FF(powf, 0xbf000000, 0xbf800001, 0x7fc00000) /* -0.5, -1.00000012: nan */
CASE_F_FF(powf, 0xbf000000, 0x3fc00000, 0x7fc00000) /* -0.5, 1.5: nan */
CASE_F_FF(powf, 0xbf000000, 0xbfc00000, 0x7fc00000) /* -0.5, -1.5: nan */
CASE_F_FF(powf, 0xbf000000, 0x40000000, 0x3e800000) /* -0.5, 2: 0.25 */
CASE_F_FF(powf, 0xbf000000, 0xc0000000, 0x40800000) /* -0.5, -2: 4 */
CASE_F_FF(powf, 0xbf000000, 0x40400000, 0xbe000000) /* -0.5, 3: -0.125 */
CASE_F_FF(powf, 0xbf000000, 0xc0400000, 0xc1000000) /* -0.5, -3: -8 */
CASE_F_FF(powf, 0xbf000000, 0x4b000001, 0x80000000) /* -0.5, 8388609: -0 */
CASE_F_FF(powf, 0xbf000000, 0xcb000001, 0xff800000) /* -0.5, -8388609: -inf */
CASE_F_FF(powf, 0xbf000000, 0x4b800000, 0x00000000) /* -0.5, 16777216: 0 */
CASE_F_FF(powf, 0xbf000000, 0x4b800001, 0x00000000) /* -0.5, 16777218: 0 */
CASE_F_FF(powf, 0xbf000000, 0xcb800001, 0x7f800000) /* -0.5, -16777218: inf */
CASE_F_FF(powf, 0xbf000000, 0x7f7fffff, 0x00000000) /* -0.5, 3.40282347e+38: 0 */
CASE_F_FF(powf, 0xbf000000, 0xff7fffff, 0x7f800000) /* -0.5, -3.40282347e+38: inf */
CASE_F_FF(powf, 0xbf000000, 0x7f800000, 0x00000000) /* -0.5, inf: 0 */
CASE_F_FF(powf, 0xbf000000, 0xff800000, 0x7f800000) /* -0.5, -inf: inf */
CASE_F_FF(powf, 0xbf000000, 0x7fc00000, 0x7fc00000) /* -0.5, nan: nan */
CASE_F_FF(powf, 0xbf000000, 0xffc00000, 0x7fc00000) /* -0.5, -nan: nan */
CASE_F_FF(powf, 0xbf000000, 0x7fa00000, 0x7fc00000) /* -0.5, nan: nan */
CASE_F_FF(powf, 0x3f800000, 0x00000000, 0x3f800000) /* 1, 0: 1 */
CASE_F_FF(powf, 0x3f800000, 0x80000000, 0x3f800000) /* 1, -0: 1 */
CASE_F_FF(powf, 0x3f800000, 0x00000001, 0x3f800000) /* 1, 1.40129846e-45: 1 */
CASE_F_FF(powf, 0x3f800000, 0x80000001, 0x3f800000) /* 1, -1.40129846e-45: 1 */
CASE_F_FF(powf, 0x3f800000, 0x00800000, 0x3f800000) /* 1, 1.17549435e-38: 1 */
CASE_F_FF(powf, 0x3f800000, 0x3e800000, 0x3f800000) /* 1, 0.25: 1 */
CASE_F_FF(powf, 0x3f800000, 0x3f000000, 0x3f800000) /* 1, 0.5: 1 */
CASE_F_FF(powf, 0x3f800000, 0xbf000000, 0x3f800000) /* 1, -0.5: 1 */
CASE_F_FF(powf, 0x3f800000, 0x3f800000, 0x3f800000) /* 1, 1: 1 */
CASE_F_FF(powf, 0x3f800000, 0xbf800000, 0x3f800000) /* 1, -1: 1 */
CASE_F_FF(powf, 0x3f800000, 0x3f800001, 0x3f800000) /* 1, 1.00000012: 1 */
CASE_F_FF(powf, 0x3f800000, 0x3f7fffff, 0x3f800000) /* 1, 0.99999994: 1 */
CASE_F_FF(powf, 0x3f800000, 0xbf800001, 0x3f800000) /* 1, -1.00000012: 1 */
CASE_F_FF(powf, 0x3f800000, 0x3fc00000, 0x3f800000) /* 1, 1.5: 1 */
CASE_F_FF(powf, 0x3f800000, 0xbfc00000, 0x3f800000) /* 1, -1.5: 1 */
CASE_F_FF(powf, 0x3f800000, 0x40000000, 0x3f800000) /* 1, 2: 1 */
CASE_F_FF(powf, 0x3f800000, 0xc0000000, 0x3f800000) /* 1, -2: 1 */
CASE_F_FF(powf, 0x3f800000, 0x40400000, 0x3f800000) /* 1, 3: 1 */
CASE_F_FF(powf, 0x3f800000, 0xc0400000, 0x3f800000) /* 1, -3: 1 */
CASE_F_FF(powf, 0x3f800000, 0x4b000001, 0x3f800000) /* 1, 8388609: 1 */
CASE_F_FF(powf, 0x3f800000, 0xcb000001, 0x3f800000) /* 1, -8388609: 1 */
CASE_F_FF(powf, 0x3f800000, 0x4b800000, 0x3f800000) /* 1, 16777216: 1 */
CASE_F_FF(powf, 0x3f800000, 0x4b800001, 0x3f800000) /* 1, 16777218: 1 */
CASE_F_FF(powf, 0x3f800000, 0xcb800001, 0x3f800000) /* 1, -16777218: 1 */
CASE_F_FF(powf, 0x3f800000, 0x7f7fffff, 0x3f800000) /* 1, 3.40282347e+38: 1 */
CASE_F_FF(powf, 0x3f800000, 0xff7fffff, 0x3f800000) /* 1, -3.40282347e+38: 1 */
CASE_F_FF(powf, 0x3f800000, 0x7f800000, 0x3f800000) /* 1, inf: 1 */
CASE_F_FF(powf, 0x3f800000, 0xff800000, 0x3f800000) /* 1, -inf: 1 */
CASE_F_FF(powf, 0x3f800000, 0x7fc00000, 0x3f800000) /* 1, nan: 1 */
CASE_F_FF(powf, 0x3f800000, 0xffc00000, 0x3f800000) /* 1, -nan: 1 */
CASE_F_FF(powf, 0x3f800000, 0x7fa00000, 0x7fc00000) /* 1, nan: nan */
CASE_F_FF(powf, 0xbf800000, 0x00000000, 0x3f800000) /* -1, 0: 1 */
CASE_F_FF(powf, 0xbf800000, 0x80000000, 0x3f800000) /* -1, -0: 1 */
CASE_F_FF(powf, 0xbf800000, 0x00000001, 0x7fc00000) /* -1, 1.40129846e-45: nan */
CASE_F_FF(powf, 0xbf800000, 0x80000001, 0x7fc00000) /* -1, -1.40129846e-45: nan */
CASE_F_FF(powf, 0xbf800000, 0x00800000, 0x7fc00000) /* -1, 1.17549435e-38: nan */
CASE_F_FF(powf, 0xbf800000, 0x3e800000, 0x7fc00000) /* -1, 0.25: nan */
CASE_F_FF(powf, 0xbf800000, 0x3f000000, 0x7fc00000) /* -1, 0.5: nan */
CASE_F_FF(powf, 0xbf800000, 0xbf000000, 0x7fc00000) /* -1, -0.5: nan */
CASE_F_FF(powf, 0xbf800000, 0x3f800000, 0xbf800000) /* -1, 1: -1 */
CASE_F_FF(powf, 0xbf800000, 0xbf800000, 0xbf800000) /* -1, -1: -1 */
CASE_F_FF(powf, 0xbf800000, 0x3f800001, 0x7fc00000) /* -1, 1.00000012: nan */
CASE_F_FF(powf, 0xbf800000, 0x3f7fffff, 0x7fc00000) /* -1, 0.99999994: nan */
CASE_F_FF(powf, 0xbf800000, 0xbf800001, 0x7fc00000) /* -1, -1.00000012: nan */
CASE_F_FF(powf, 0xbf800000, 0x3fc00000, 0x7fc00000) /* -1, 1.5: nan */
CASE_F_FF(powf, 0xbf800000, 0xbfc00000, 0x7fc00000) /* -1, -1.5: nan */
CASE_F_FF(powf, 0xbf800000, 0x40000000, 0x3f800000) /* -1, 2: 1 */
CASE_F_FF(powf, 0xbf800000, 0xc0000000, 0x3f800000) /* -1, -2: 1 */
CASE_F_FF(powf, 0xbf800000, 0x40400000, 0xbf800000) /* -1, 3: -1 */
CASE_F_FF(powf, 0xbf800000, 0xc0400000, 0xbf800000) /* -1, -3: -1 */
CASE_F_FF(powf, 0xbf800000, 0x4b000001, 0xbf800000) /* -1, 8388609: -1 */
CASE_F_FF(powf, 0xbf800000, 0xcb000001, 0xbf800000) /* -1, -8388609: -1 */
CASE_F_FF(powf, 0xbf800000, 0x4b800000, 0x3f800000) /* -1, 16777216: 1 */
CASE_F_FF(powf, 0xbf800000, 0x4b800001, 0x3f800000) /* -1, 16777218: 1 */
CASE_F_FF(powf, 0xbf800000, 0xcb800001, 0x3f800000) /* -1, -16777218: 1 */
CASE_F_FF(powf, 0xbf800000, 0x7f7fffff, 0x3f800000) /* -1, 3.40282347e+38: 1 */
CASE_F_FF(powf, 0xbf800000, 0xff7fffff, 0x3f800000) /* -1, -3.40282347e+38: 1 */
CASE_F_FF(powf, 0xbf800000, 0x7f800000, 0x3f800000) /* -1, inf: 1 */
CASE_F_FF(powf, 0xbf800000, 0xff800000, 0x3f800000) /* -1, -inf: 1 */
CASE_F_FF(powf, 0xbf800000, 0x7fc00000, 0x7fc00000) /* -1, nan: nan */
CASE_F_FF(powf, 0xbf800000, 0xffc00000, 0x7fc00000) /* -1, -nan: nan */
CASE_F_FF(powf, 0xbf800000, 0x7fa00000, 0x7fc00000) /* -1, nan: nan */
CASE_F_FF(powf, 0x3f800001, 0x00000000, 0x3f800000) /* 1.00000012, 0: 1 */
CASE_F_FF(powf, 0x3f800001, 0x80000000, 0x3f800000) /* 1.00000012, -0: 1 */
CASE_F_FF(powf, 0x3f800001, 0x00000001, 0x3f800000) /* 1.00000012, 1.40129846e-45: 1 */
CASE_F_FF(powf, 0x3f800001, 0x80000001, 0x3f800000) /* 1.00000012, -1.40129846e-45: 1 */
CASE_F_FF(powf, 0x3f800001, 0x00800000, 0x3f800000) /* 1.00000012, 1.17549435e-38: 1 */
CASE_F_FF(powf, 0x3f800001, 0x3e800000, 0x3f800000) /* 1.00000012, 0.25: 1 */
CASE_F_FF(powf, 0x3f800001, 0x3f000000, 0x3f800000) /* 1.00000012, 0.5: 1 */
CASE_F_FF(powf, 0x3f800001, 0xbf000000, 0x3f7fffff) /* 1.00000012, -0.5: 0.99999994 */
CASE_F_FF(powf, 0x3f800001, 0x3f800000, 0x3f800001) /* 1.00000012, 1: 1.00000012 */
CASE_F_FF(powf, 0x3f800001, 0xbf800000, 0x3f7ffffe) /* 1.00000012, -1: 0.999999881 */
CASE_F_FF(powf, 0x3f800001, 0x3f800001, 0x3f800001) /* 1.00000012, 1.00000012: 1.00000012 */
CASE_F_FF(powf, 0x3f800001, 0x3f7fffff, 0x3f800001) /* 1.00000012, 0.99999994: 1.00000012 */
CASE_F_FF(powf, 0x3f800001, 0xbf800001, 0x3f7ffffe) /* 1.00000012, -1.00000012: 0.999999881 */
CASE_F_FF(powf, 0x3f800001, 0x3fc00000, 0x3f800002) /* 1.00000012, 1.5: 1.00000024 */
CASE_F_FF(powf, 0x3f800001, 0xbfc00000, 0x3f7ffffd) /* 1.00000012, -1.5: 0.999999821 */
CASE_F_FF(powf, 0x3f800001, 0x40000000, 0x3f800002) /* 1.00000012, 2: 1.00000024 */
CASE_F_FF(powf, 0x3f800001, 0xc0000000, 0x3f7ffffc) /* 1.00000012, -2: 0.999999762 */
CASE_F_FF(powf, 0x3f800001, 0x40400000, 0x3f800003) /* 1.00000012, 3: 1.00000036 */
CASE_F_FF(powf, 0x3f800001, 0xc0400000, 0x3f7ffffa) /* 1.00000012, -3: 0.999999642 */
CASE_F_FF(powf, 0x3f800001, 0x4b000001, 0x402df855) /* 1.00000012, 8388609: 2.71828198 */
CASE_F_FF(powf, 0x3f800001, 0xcb000001, 0x3ebc5ab1) /* 1.00000012, -8388609: 0.367879421 */
CASE_F_FF(powf, 0x3f800001, 0x4b800000, 0x40ec7324) /* 1.00000012, 16777216: 7.38905525 */
CASE_F_FF(powf, 0x3f800001, 0x4b800001, 0x40ec7328) /* 1.00000012, 16777218: 7.38905716 */
CASE_F_FF(powf, 0x3f800001, 0xcb800001, 0x3e0a9554) /* 1.00000012, -16777218: 0.135335267 */
CASE_F_FF(powf, 0x3f800001, 0x7f7fffff, 0x7f800000) /* 1.00000012, 3.40282347e+38: inf */
CASE_F_FF(powf, 0x3f800001, 0xff7fffff, 0x00000000) /* 1.00000012, -3.40282347e+38: 0 */
CASE_F_FF(powf, 0x3f800001, 0x7f800000, 0x7f800000) /* 1.00000012, inf: inf */
CASE_F_FF(powf, 0x3f800001, 0xff800000, 0x00000000) /* 1.00000012, -inf: 0 */
CASE_F_FF(powf, 0x3f800001, 0x7fc00000, 0x7fc00000) /* 1.00000012, nan: nan */
CASE_F_FF(powf, 0x3f800001, 0xffc00000, 0x7fc00000) /* 1.00000012, -nan: nan */
CASE_F_FF(powf, 0x3f800001, 0x7fa00000, 0x7fc00000) /* 1.00000012, nan: nan */
CASE_F_FF(powf, 0x3f7fffff, 0x00000000, 0x3f800000) /* 0.99999994, 0: 1 */
CASE_F_FF(powf, 0x3f7fffff, 0x80000000, 0x3f800000) /* 0.99999994, -0: 1 */
CASE_F_FF(powf, 0x3f7fffff, 0x00000001, 0x3f800000) /* 0.99999994, 1.40129846e-45: 1 */
CASE_F_FF(powf, 0x3f7fffff, 0x80000001, 0x3f800000) /* 0.99999994, -1.40129846e-45: 1 */
CASE_F_FF(powf, 0x3f7fffff, 0x00800000, 0x3f800000) /* 0.99999994, 1.17549435e-38: 1 */
CASE_F_FF(powf, 0x3f7fffff, 0x3e800000, 0x3f800000) /* 0.99999994, 0.25: 1 */
CASE_F_FF(powf, 0x3f7fffff, 0x3f000000, 0x3f7fffff) /* 0.99999994, 0.5: 0.99999994 */
CASE_F_FF(powf, 0x3f7fffff, 0xbf000000, 0x3f800000) /* 0.99999994, -0.5: 1 */
CASE_F_FF(powf, 0x3f7fffff, 0x3f800000, 0x3f7fffff) /* 0.99999994, 1: 0.99999994 */
CASE_F_FF(powf, 0x3f7fffff, 0xbf800000, 0x3f800001) /* 0.99999994, -1: 1.00000012 */
CASE_F_FF(powf, 0x3f7fffff, 0x3f800001, 0x3f7fffff) /* 0.99999994, 1.00000012: 0.99999994 */
CASE_F_FF(powf, 0x3f7fffff, 0x3f7fffff, 0x3f7fffff) /* 0.99999994, 0.99999994: 0.99999994 */
CASE_F_FF(powf, 0x3f7fffff, 0xbf800001, 0x3f800001) /* 0.99999994, -1.00000012: 1.00000012 */
CASE_F_FF(powf, 0x3f7fffff, 0x3fc00000, 0x3f7fffff) /* 0.99999994, 1.5: 0.99999994 */
CASE_F_FF(powf, 0x3f7fffff, 0xbfc00000, 0x3f800001) /* 0.99999994, -1.5: 1.00000012 */
CASE_F_FF(powf, 0x3f7fffff, 0x40000000, 0x3f7ffffe) /* 0.99999994, 2: 0.999999881 */
CASE_F_FF(powf, 0x3f7fffff, 0xc0000000, 0x3f800001) /* 0.99999994, -2: 1.00000012 */
CASE_F_FF(powf, 0x3f7fffff, 0x40400000, 0x3f7ffffd) /* 0.99999994, 3: 0.999999821 */
CASE_F_FF(powf, 0x3f7fffff, 0xc0400000, 0x3f800002) /* 0.99999994, -3: 1.00000024 */
CASE_F_FF(powf, 0x3f7fffff, 0x4b000001, 0x3f1b4597) /* 0.99999994, 8388609: 0.606530607 */
CASE_F_FF(powf, 0x3f7fffff, 0xcb000001, 0x3fd3094d) /* 0.99999994, -8388609: 1.64872134 */
CASE_F_FF(powf, 0x3f7fffff, 0x4b800000, 0x3ebc5ab1) /* 0.99999994, 16777216: 0.367879421 */
CASE_F_FF(powf, 0x3f7fffff, 0x4b800001, 0x3ebc5ab0) /* 0.99999994, 16777218: 0.367879391 */
CASE_F_FF(powf, 0x3f7fffff, 0xcb800001, 0x402df856) /* 0.99999994, -16777218: 2.71828222 */
CASE_F_FF(powf, 0x3f7fffff, 0x7f7fffff, 0x00000000) /* 0.99999994, 3.40282347e+38: 0 */
CASE_F_FF(powf, 0x3f7fffff, 0xff7fffff, 0x7f800000) /* 0.99999994, -3.40282347e+38: inf */
CASE_F_FF(powf, 0x3f7fffff, 0x7f800000, 0x00000000) /* 0.99999994, inf: 0 */
CASE_F_FF(powf, 0x3f7fffff, 0xff800000, 0x7f800000) /* 0.99999994, -inf: inf */
CASE_F_FF(powf, 0x3f7fffff, 0x7fc00000, 0x7fc00000) /* 0.99999994, nan: nan */
CASE_F_FF(powf, 0x3f7fffff, 0xffc00000, 0x7fc00000) /* 0.99999994, -nan: nan */
CASE_F_FF(powf, 0x3f7fffff, 0x7fa00000, 0x7fc00000) /* 0.99999994, nan: nan */
CASE_F_FF(powf, 0xbf800001, 0x00000000, 0x3f800000) /* -1.00000012, 0: 1 */
CASE_F_FF(powf, 0xbf800001, 0x80000000, 0x3f800000) /* -1.00000012, -0: 1 */
CASE_F_FF(powf, 0xbf800001, 0x00000001, 0x7fc00000) /* -1.00000012, 1.40129846e-45: nan */
CASE_F_FF(powf, 0xbf800001, 0x80000001, 0x7fc00000) /* -1.00000012, -1.40129846e-45: nan */
CASE_F_FF(powf, 0xbf800001, 0x00800000, 0x7fc00000) /* -1.00000012, 1.17549435e-38: nan */
CASE_F_FF(powf, 0xbf800001, 0x3e800000, 0x7fc00000) /* -1.00000012, 0.25: nan */
CASE_F_FF(powf, 0xbf800001, 0x3f000000, 0x7fc00000) /* -1.00000012, 0.5: nan */
CASE_F_FF(powf, 0xbf800001, 0xbf000000, 0x7fc00000) /* -1.00000012, -0.5: nan */
CASE_F_FF(powf, 0xbf800001, 0x3f800000, 0xbf800001) /* -1.00000012, 1: -1.00000012 */
CASE_F_FF(powf, 0xbf800001, 0xbf800000, 0xbf7ffffe) /* -1.00000012, -1: -0.999999881 */
CASE_F_FF(powf, 0xbf800001, 0x3f800001, 0x7fc00000) /* -1.00000012, 1.00000012: nan */
CASE_F_FF(powf, 0xbf800001, 0x3f7fffff, 0x7fc00000) /* -1.00000012, 0.99999994: nan */
CASE_F_FF(powf, 0xbf800001, 0xbf800001, 0x7fc00000) /* -1.00000012, -1.00000012: nan */
CASE_F_FF(powf, 0xbf800001, 0x3fc00000, 0x7fc00000) /* -1.00000012, 1.5: nan */
CASE_F_FF(powf, 0xbf800001, 0xbfc00000, 0x7fc00000) /* -1.00000012, -1.5: nan */
CASE_F_FF(powf, 0xbf800001, 0x40000000, 0x3f800002) /* -1.00000012, 2: 1.00000024 */
CASE_F_FF(powf, 0xbf800001, 0xc0000000, 0x3f7ffffc) /* -1.00000012, -2: 0.999999762 */
CASE_F_FF(powf, 0xbf800001, 0x40400000, 0xbf800003) /* -1.00000012, 3: -1.00000036 */
CASE_F_FF(powf, 0xbf800001, 0xc0400000, 0xbf7ffffa) /* -1.00000012, -3: -0.999999642 */
CASE_F_FF(powf, 0xbf800001, 0x4b000001, 0xc02df855) /* -1.00000012, 8388609: -2.71828198 */
CASE_F_FF(powf, 0xbf800001, 0xcb000001, 0xbebc5ab1) /* -1.00000012, -8388609: -0.367879421 */
CASE_F_FF(powf, 0xbf800001, 0x4b800000, 0x40ec7324) /* -1.00000012, 16777216: 7.38905525 */
CASE_F_FF(powf, 0xbf800001, 0x4b800001, 0x40ec7328) /* -1.00000012, 16777218: 7.38905716 */
CASE_F_FF(powf, 0xbf800001, 0xcb800001, 0x3e0a9554) /* -1.00000012, -16777218: 0.135335267 */
CASE_F_FF(powf, 0xbf800001, 0x7f7fffff, 0x7f800000) /* -1.00000012, 3.40282347e+38: inf */
CASE_F_FF(powf, 0xbf800001, 0xff7fffff, 0x00000000) /* -1.00000012, -3.40282347e+38: 0 */
CASE_F_FF(powf, 0xbf800001, 0x7f800000, 0x7f800000) /* -1.00000012, inf: inf */
CASE_F_FF(powf, 0xbf800001, 0xff800000, 0x00000000) /* -1.00000012, -inf: 0 */
CASE_F_FF(powf, 0xbf800001, 0x7fc00000, 0x7fc00000) /* -1.00000012, nan: nan */
CASE_F_FF(powf, 0xbf800001, 0xffc00000, 0x7fc00000) /* -1.00000012, -nan: nan */
CASE_F_FF(powf, 0xbf800001, 0x7fa00000, 0x7fc00000) /* -1.00000012, nan: nan */
CASE_F_FF(powf, 0x3fc00000, 0x00000000, 0x3f800000) /* 1.5, 0: 1 */
CASE_F_FF(powf, 0x3fc00000, 0x80000000, 0x3f800000) /* 1.5, -0: 1 */
CASE_F_FF(powf, 0x3fc00000, 0x00000001, 0x3f800000) /* 1.5, 1.40129846e-45: 1 */
CASE_F_FF(powf, 0x3fc00000, 0x80000001, 0x3f800000) /* 1.5, -1.40129846e-45: 1 */
CASE_F_FF(powf, 0x3fc00000, 0x00800000, 0x3f800000) /* 1.5, 1.17549435e-38: 1 */
CASE_F_FF(powf, 0x3fc00000, 0x3e800000, 0x3f8da7c1) /* 1.5, 0.25: 1.10668194 */
CASE_F_FF(powf, 0x3fc00000, 0x3f000000, 0x3f9cc471) /* 1.5, 0.5: 1.22474492 */
CASE_F_FF(powf, 0x3fc00000, 0xbf000000, 0x3f5105ec) /* 1.5, -0.5: 0.816496611 */
CASE_F_FF(powf, 0x3fc00000, 0x3f800000, 0x3fc00000) /* 1.5, 1: 1.5 */
CASE_F_FF(powf, 0x3fc00000, 0xbf800000, 0x3f2aaaab) /* 1.5, -1: 0.666666687 */
CASE_F_FF(powf, 0x3fc00000, 0x3f800001, 0x3fc00001) /* 1.5, 1.00000012: 1.50000012 */
CASE_F_FF(powf, 0x3fc00000, 0x3f7fffff, 0x3fc00000) /* 1.5, 0.99999994: 1.5 */
CASE_F_FF(powf, 0x3fc00000, 0xbf800001, 0x3f2aaaaa) /* 1.5, -1.00000012: 0.666666627 */
CASE_F_FF(powf, 0x3fc00000, 0x3fc00000, 0x3feb26a9) /* 1.5, 1.5: 1.83711731 */
CASE_F_FF(powf, 0x3fc00000, 0xbfc00000, 0x3f0b5948) /* 1.5, -1.5: 0.544331074 */
CASE_F_FF(powf, 0x3fc00000, 0x40000000, 0x40100000) /* 1.5, 2: 2.25 */
CASE_F_FF(powf, 0x3fc00000, 0xc0000000, 0x3ee38e39) /* 1.5, -2: 0.444444448 */
CASE_F_FF(powf, 0x3fc00000, 0x40400000, 0x40580000) /* 1.5, 3: 3.375 */
CASE_F_FF(powf, 0x3fc00000, 0xc0400000, 0x3e97b426) /* 1.5, -3: 0.296296299 */
CASE_F_FF(powf, 0x3fc00000, 0x4b000001, 0x7f800000) /* 1.5, 8388609: inf */
CASE_F_FF(powf, 0x3fc00000, 0xcb000001, 0x00000000) /* 1.5, -8388609: 0 */
CASE_F_FF(powf, 0x3fc00000, 0x4b800000, 0x7f800000) /* 1.5, 16777216: inf */
CASE_F_FF(powf, 0x3fc00000, 0x4b800001, 0x7f800000) /* 1.5, 16777218: inf */
CASE_F_FF(powf, 0x3fc00000, 0xcb800001, 0x00000000) /* 1.5, -16777218: 0 */
CASE_F_FF(powf, 0x3fc00000, 0x7f7fffff, 0x7f800000) /* 1.5, 3.40282347e+38: inf */
CASE_F_FF(powf, 0x3fc00000, 0xff7fffff, 0x00000000) /* 1.5, -3.40282347e+38: 0 */
CASE_F_FF(powf, 0x3fc00000, 0x7f800000, 0x7f800000) /* 1.5, inf: inf */
CASE_F_FF(powf, 0x3fc00000, 0xff800000, 0x00000000) /* 1.5, -inf: 0 */
CASE_F_FF(powf, 0x3fc00000, 0x7fc00000, 0x7fc00000) /* 1.5, nan: nan */
CASE_F_FF(powf, 0x3fc00000, 0xffc00000, 0x7fc00000) /* 1.5, -nan: nan */
CASE_F_FF(powf, 0x3fc00000, 0x7fa00000, 0x7fc00000) /* 1.5, nan: nan */
CASE_F_FF(powf, 0xbfc00000, 0x00000000, 0x3f800000) /* -1.5, 0: 1 */
CASE_F_FF(powf, 0xbfc00000, 0x80000000, 0x3f800000) /* -1.5, -0: 1 */
CASE_F_FF(powf, 0xbfc00000, 0x00000001, 0x7fc00000) /* -1.5, 1.40129846e-45: nan */
CASE_F_FF(powf, 0xbfc00000, 0x80000001, 0x7fc00000) /* -1.5, -1.40129846e-45: nan */
CASE_F_FF(powf, 0xbfc00000, 0x00800000, 0x7fc00000) /* -1.5, 1.17549435e-38: nan */
CASE_F_FF(powf, 0xbfc00000, 0x3e800000, 0x7fc00000) /* -1.5, 0.25: nan */
CASE_F_FF(powf, 0xbfc00000, 0x3f000000, 0x7fc00000) /* -1.5, 0.5: nan */
CASE_F_FF(powf, 0xbfc00000, 0xbf000000, 0x7fc00000) /* -1.5, -0.5: nan */
CASE_F_FF(powf, 0xbfc00000, 0x3f800000, 0xbfc00000) /* -1.5, 1: -1.5 */
CASE_F_FF(powf, 0xbfc00000, 0xbf800000, 0xbf2aaaab) /* -1.5, -1: -0.666666687 */
CASE_F_FF(powf, 0xbfc00000, 0x3f800001, 0x7fc00000) /* -1.5, 1.00000012: nan */
CASE_F_FF(powf, 0xbfc00000, 0x3f7fffff, 0x7fc00000) /* -1.5, 0.99999994: nan */
CASE_F_FF(powf, 0xbfc00000, 0xbf800001, 0x7fc00000) /* -1.5, -1.00000012: nan */
CASE_F_FF(powf, 0xbfc00000, 0x3fc00000, 0x7fc00000) /* -1.5, 1.5: nan */
CASE_F_FF(powf, 0xbfc00000, 0xbfc00000, 0x7fc00000) /* -1.5, -1.5: nan */
CASE_F_FF(powf, 0xbfc00000, 0x40000000, 0x40100000) /* -1.5, 2: 2.25 */
CASE_F_FF(powf, 0xbfc00000, 0xc0000000, 0x3ee38e39) /* -1.5, -2: 0.444444448 */
CASE_F_FF(powf, 0xbfc00000, 0x40400000, 0xc0580000) /* -1.5, 3: -3.375 */
CASE_F_FF(powf, 0xbfc00000, 0xc0400000, 0xbe97b426) /* -1.5, -3: -0.296296299 */
CASE_F_FF(powf, 0xbfc00000, 0x4b000001, 0xff800000) /* -1.5, 8388609: -inf */
CASE_F_FF(powf, 0xbfc00000, 0xcb000001, 0x80000000) /* -1.5, -8388609: -0 */
CASE_F_FF(powf, 0xbfc00000, 0x4b800000, 0x7f800000) /* -1.5, 16777216: inf */
CASE_F_FF(powf, 0xbfc00000, 0x4b800001, 0x7f800000) /* -1.5, 16777218: inf */
CASE_F_FF(powf, 0xbfc00000, 0xcb800001, 0x00000000) /* -1.5, -16777218: 0 */
CASE_F_FF(powf, 0xbfc00000, 0x7f7fffff, 0x7f800000) /* -1.5, 3.40282347e+38: inf */
CASE_F_FF(powf, 0xbfc00000, 0xff7fffff, 0x00000000) /* -1.5, -3.40282347e+38: 0 */
CASE_F_FF(powf, 0xbfc00000, 0x7f800000, 0x7f800000) /* -1.5, inf: inf */
CASE_F_FF(powf, 0xbfc00000, 0xff800000, 0x00000000) /* -1.5, -inf: 0 */
CASE_F_FF(powf, 0xbfc00000, 0x7fc00000, 0x7fc00000) /* -1.5, nan: nan */
CASE_F_FF(powf, 0xbfc00000, 0xffc00000, 0x7fc00000) /* -1.5, -nan: nan */
CASE_F_FF(powf, 0xbfc00000, 0x7fa00000, 0x7fc00000) /* -1.5, nan: nan */
CASE_F_FF(powf, 0x40000000, 0x00000000, 0x3f800000) /* 2, 0: 1 */
CASE_F_FF(powf, 0x40000000, 0x80000000, 0x3f800000) /* 2, -0: 1 */
CASE_F_FF(powf, 0x40000000, 0x00000001, 0x3f800000) /* 2, 1.40129846e-45: 1 */
CASE_F_FF(powf, 0x40000000, 0x80000001, 0x3f800000) /* 2, -1.40129846e-45: 1 */
CASE_F_FF(powf, 0x40000000, 0x00800000, 0x3f800000) /* 2, 1.17549435e-38: 1 */
CASE_F_FF(powf, 0x40000000, 0x3e800000, 0x3f9837f0) /* 2, 0.25: 1.18920708 */
CASE_F_FF(powf, 0x40000000, 0x3f000000, 0x3fb504f3) /* 2, 0.5: 1.41421354 */
CASE_F_FF(powf, 0x40000000, 0xbf000000, 0x3f3504f3) /* 2, -0.5: 0.707106769 */
CASE_F_FF(powf, 0x40000000, 0x3f800000, 0x40000000) /* 2, 1: 2 */
CASE_F_FF(powf, 0x40000000, 0xbf800000, 0x3f000000) /* 2, -1: 0.5 */
CASE_F_FF(powf, 0x40000000, 0x3f800001, 0x40000001) /* 2, 1.00000012: 2.00000024 */
CASE_F_FF(powf, 0x40000000, 0x3f7fffff, 0x3fffffff) /* 2, 0.99999994: 1.99999988 */
CASE_F_FF(powf, 0x40000000, 0xbf800001, 0x3effffff) /* 2, -1.00000012: 0.49999997 */
CASE_F_FF(powf, 0x40000000, 0x3fc00000, 0x403504f3) /* 2, 1.5: 2.82842708 */
CASE_F_FF(powf, 0x40000000, 0xbfc00000, 0x3eb504f3) /* 2, -1.5: 0.353553385 */
CASE_F_FF(powf, 0x40000000, 0x40000000, 0x40800000) /* 2, 2: 4 */
CASE_F_FF(powf, 0x40000000, 0xc0000000, 0x3e800000) /* 2, -2: 0.25 */
CASE_F_FF(powf, 0x40000000, 0x40400000, 0x41000000) /* 2, 3: 8 */
CASE_F_FF(powf, 0x40000000, 0xc0400000, 0x3e000000) /* 2, -3: 0.125 */
CASE_F_FF(powf, 0x40000000, 0x4b000001, 0x7f800000) /* 2, 8388609: inf */
CASE_F_FF(powf, 0x40000000, 0xcb000001, 0x00000000) /* 2, -8388609: 0 */
CASE_F_FF(powf, 0x40000000, 0x4b800000, 0x7f800000) /* 2, 16777216: inf */
CASE_F_FF(powf, 0x40000000, 0x4b800001, 0x7f800000) /* 2, 16777218: inf */
CASE_F_FF(powf, 0x40000000, 0xcb800001, 0x00000000) /* 2, -16777218: 0 */
CASE_F_FF(powf, 0x40000000, 0x7f7fffff, 0x7f800000) /* 2, 3.40282347e+38: inf */
CASE_F_FF(powf, 0x40000000, 0xff7fffff, 0x00000000) /* 2, -3.40282347e+38: 0 */
CASE_F_FF(powf, 0x40000000, 0x7f800000, 0x7f800000) /* 2, inf: inf */
CASE_F_FF(powf, 0x40000000, 0xff800000, 0x00000000) /* 2, -inf: 0 */
CASE_F_FF(powf, 0x40000000, 0x7fc00000, 0x7fc00000) /* 2, nan: nan */
CASE_F_FF(powf, 0x40000000, 0xffc00000, 0x7fc00000) /* 2, -nan: nan */
CASE_F_FF(powf, 0x40000000, 0x7fa00000, 0x7fc00000) /* 2, nan: nan */
CASE_F_FF(powf, 0xc0000000, 0x00000000, 0x3f800000) /* -2, 0: 1 */
CASE_F_FF(powf, 0xc0000000, 0x80000000, 0x3f800000) /* -2, -0: 1 */
CASE_F_FF(powf, 0xc0000000, 0x00000001, 0x7fc00000) /* -2, 1.40129846e-45: nan */
CASE_F_FF(powf, 0xc0000000, 0x80000001, 0x7fc00000) /* -2, -1.40129846e-45: nan */
CASE_F_FF(powf, 0xc0000000, 0x00800000, 0x7fc00000) /* -2, 1.17549435e-38: nan */
CASE_F_FF(powf, 0xc0000000, 0x3e800000, 0x7fc00000) /* -2, 0.25: nan */
CASE_F_FF(powf, 0xc0000000, 0x3f000000, 0x7fc00000) /* -2, 0.5: nan */
CASE_F_FF(powf, 0xc0000000, 0xbf000000, 0x7fc00000) /* -2, -0.5: nan */
CASE_F_FF(powf, 0xc0000000, 0x3f800000, 0xc0000000) /* -2, 1: -2 */
CASE_F_FF(powf, 0xc0000000, 0xbf800000, 0xbf000000) /* -2, -1: -0.5 */
CASE_F_FF(powf, 0xc0000000, 0x3f800001, 0x7fc00000) /* -2, 1.00000012: nan */
CASE_F_FF(powf, 0xc0000000, 0x3f7fffff, 0x7fc00000) /* -2, 0.99999994: nan */
CASE_F_FF(powf, 0xc0000000, 0xbf800001, 0x7fc00000) /* -2, -1.00000012: nan */
CASE_F_FF(powf, 0xc0000000, 0x3fc00000, 0x7fc00000) /* -2, 1.5: nan */
CASE_F_FF(powf, 0xc0000000, 0xbfc00000, 0x7fc00000) /* -2, -1.5: nan */
CASE_F_FF(powf, 0xc0000000, 0x40000000, 0x40800000) /* -2, 2: 4 */
CASE_F_FF(powf, 0xc0000000, 0xc0000000, 0x3e800000) /* -2, -2: 0.25 */
CASE_F_FF(powf, 0xc0000000, 0x40400000, 0xc1000000) /* -2, 3: -8 */
CASE_F_FF(powf, 0xc0000000, 0xc0400000, 0xbe000000) /* -2, -3: -0.125 */
CASE_F_FF(powf, 0xc0000000, 0x4b000001, 0xff800000) /* -2, 8388609: -inf */
CASE_F_FF(powf, 0xc0000000, 0xcb000001, 0x80000000) /* -2, -8388609: -0 */
CASE_F_FF(powf, 0xc0000000, 0x4b800000, 0x7f800000) /* -2, 16777216: inf */
CASE_F_FF(powf, 0xc0000000, 0x4b800001, 0x7f800000) /* -2, 16777218: inf */
CASE_F_FF(powf, 0xc0000000, 0xcb800001, 0x00000000) /* -2, -16777218: 0 */
CASE_F_FF(powf, 0xc0000000, 0x7f7fffff, 0x7f800000) /* -2, 3.40282347e+38: inf */
CASE_F_FF(powf, 0xc0000000, 0xff7fffff, 0x00000000) /* -2, -3.40282347e+38: 0 */
CASE_F_FF(powf, 0xc0000000, 0x7f800000, 0x7f800000) /* -2, inf: inf */
CASE_F_FF(powf, 0xc0000000, 0xff800000, 0x00000000) /* -2, -inf: 0 */
CASE_F_FF(powf, 0xc0000000, 0x7fc00000, 0x7fc00000) /* -2, nan: nan */
CASE_F_FF(powf, 0xc0000000, 0xffc00000, 0x7fc00000) /* -2, -nan: nan */
CASE_F_FF(powf, 0xc0000000, 0x7fa00000, 0x7fc00000) /* -2, nan: nan */
CASE_F_FF(powf, 0x40400000, 0x00000000, 0x3f800000) /* 3, 0: 1 */
CASE_F_FF(powf, 0x40400000, 0x80000000, 0x3f800000) /* 3, -0: 1 */
CASE_F_FF(powf, 0x40400000, 0x00000001, 0x3f800000) /* 3, 1.40129846e-45: 1 */
CASE_F_FF(powf, 0x40400000, 0x80000001, 0x3f800000) /* 3, -1.40129846e-45: 1 */
CASE_F_FF(powf, 0x40400000, 0x00800000, 0x3f800000) /* 3, 1.17549435e-38: 1 */
CASE_F_FF(powf, 0x40400000, 0x3e800000, 0x3fa8751d) /* 3, 0.25: 1.31607401 */
CASE_F_FF(powf, 0x40400000, 0x3f000000, 0x3fddb3d7) /* 3, 0.5: 1.73205078 */
CASE_F_FF(powf, 0x40400000, 0xbf000000, 0x3f13cd3a) /* 3, -0.5: 0.577350259 */
CASE_F_FF(powf, 0x40400000, 0x3f800000, 0x40400000) /* 3, 1: 3 */
CASE_F_FF(powf, 0x40400000, 0xbf800000, 0x3eaaaaab) /* 3, -1: 0.333333343 */
CASE_F_FF(powf, 0x40400000, 0x3f800001, 0x40400002) /* 3, 1.00000012: 3.00000048 */
CASE_F_FF(powf, 0x40400000, 0x3f7fffff, 0x403fffff) /* 3, 0.99999994: 2.99999976 */
CASE_F_FF(powf, 0x40400000, 0xbf800001, 0x3eaaaaa9) /* 3, -1.00000012: 0.333333284 */
CASE_F_FF(powf, 0x40400000, 0x3fc00000, 0x40a646e1) /* 3, 1.5: 5.19615221 */
CASE_F_FF(powf, 0x40400000, 0xbfc00000, 0x3e4511a3) /* 3, -1.5: 0.192450091 */
CASE_F_FF(powf, 0x40400000, 0x40000000, 0x41100000) /* 3, 2: 9 */
CASE_F_FF(powf, 0x40400000, 0xc0000000, 0x3de38e39) /* 3, -2: 0.111111112 */
CASE_F_FF(powf, 0x40400000, 0x40400000, 0x41d80000) /* 3, 3: 27 */
CASE_F_FF(powf, 0x40400000, 0xc0400000, 0x3d17b426) /* 3, -3: 0.0370370373 */
CASE_F_FF(powf, 0x40400000, 0x4b000001, 0x7f800000) /* 3, 8388609: inf */
CASE_F_FF(powf, 0x40400000, 0xcb000001, 0x00000000) /* 3, -8388609: 0 */
CASE_F_FF(powf, 0x40400000, 0x4b800000, 0x7f800000) /* 3, 16777216: inf */
CASE_F_FF(powf, 0x40400000, 0x4b800001, 0x7f800000) /* 3, 16777218: inf */
CASE_F_FF(powf, 0x40400000, 0xcb800001, 0x00000000) /* 3, -16777218: 0 */
CASE_F_FF(powf, 0x40400000, 0x7f7fffff, 0x7f800000) /* 3, 3.40282347e+38: inf */
CASE_F_FF(powf, 0x40400000, 0xff7fffff, 0x00000000) /* 3, -3.40282347e+38: 0 */
CASE_F_FF(powf, 0x40400000, 0x7f800000, 0x7f800000) /* 3, inf: inf */
CASE_F_FF(powf, 0x40400000, 0xff800000, 0x00000000) /* 3, -inf: 0 */
CASE_F_FF(powf, 0x40400000, 0x7fc00000, 0x7fc00000) /* 3, nan: nan */
CASE_F_FF(powf, 0x40400000, 0xffc00000, 0x7fc00000) /* 3, -nan: nan */
CASE_F_FF(powf, 0x40400000, 0x7fa00000, 0x7fc00000) /* 3, nan: nan */
CASE_F_FF(powf, 0xc0400000, 0x00000000, 0x3f800000) /* -3, 0: 1 */
CASE_F_FF(powf, 0xc0400000, 0x80000000, 0x3f800000) /* -3, -0: 1 */
CASE_F_FF(powf, 0xc0400000, 0x00000001, 0x7fc00000) /* -3, 1.40129846e-45: nan */
CASE_F_FF(powf, 0xc0400000, 0x80000001, 0x7fc00000) /* -3, -1.40129846e-45: nan */
CASE_F_FF(powf, 0xc0400000, 0x00800000, 0x7fc00000) /* -3, 1.17549435e-38: nan */
CASE_F_FF(powf, 0xc0400000, 0x3e800000, 0x7fc00000) /* -3, 0.25: nan */
CASE_F_FF(powf, 0xc0400000, 0x3f000000, 0x7fc00000) /* -3, 0.5: nan */
CASE_F_FF(powf, 0xc0400000, 0xbf000000, 0x7fc00000) /* -3, -0.5: nan */
CASE_F_FF(powf, 0xc0400000, 0x3f800000, 0xc0400000) /* -3, 1: -3 */
CASE_F_FF(powf, 0xc0400000, 0xbf800000, 0xbeaaaaab) /* -3, -1: -0.333333343 */
CASE_F_FF(powf, 0xc0400000, 0x3f800001, 0x7fc00000) /* -3, 1.00000012: nan */
CASE_F_FF(powf, 0xc0400000, 0x3f7fffff, 0x7fc00000) /* -3, 0.99999994: nan */
CASE_F_FF(powf, 0xc0400000, 0xbf800001, 0x7fc00000) /* -3, -1.00000012: nan */
CASE_F_FF(powf, 0xc0400000, 0x3fc00000, 0x7fc00000) /* -3, 1.5: nan */
CASE_F_FF(powf, 0xc0400000, 0xbfc00000, 0x7fc00000) /* -3, -1.5: nan */
CASE_F_FF(powf, 0xc0400000, 0x40000000, 0x41100000) /* -3, 2: 9 */
CASE_F_FF(powf, 0xc0400000, 0xc0000000, 0x3de38e39) /* -3, -2: 0.111111112 */
CASE_F_FF(powf, 0xc0400000, 0x40400000, 0xc1d80000) /* -3, 3: -27 */
CASE_F_FF(powf, 0xc0400000, 0xc0400000, 0xbd17b426) /* -3, -3: -0.0370370373 */
CASE_F_FF(powf, 0xc0400000, 0x4b000001, 0xff800000) /* -3, 8388609: -inf */
CASE_F_FF(powf, 0xc0400000, 0xcb000001, 0x80000000) /* -3, -8388609: -0 */
CASE_F_FF(powf, 0xc0400000, 0x4b800000, 0x7f800000) /* -3, 16777216: inf */
CASE_F_FF(powf, 0xc0400000, 0x4b800001, 0x7f800000) /* -3, 16777218: inf */
CASE_F_FF(powf, 0xc0400000, 0xcb800001, 0x00000000) /* -3, -16777218: 0 */
CASE_F_FF(powf, 0xc0400000, 0x7f7fffff, 0x7f800000) /* -3, 3.40282347e+38: inf */
CASE_F_FF(powf, 0xc0400000, 0xff7fffff, 0x00000000) /* -3, -3.40282347e+38: 0 */
CASE_F_FF(powf, 0xc0400000, 0x7f800000, 0x7f800000) /* -3, inf: inf */
CASE_F_FF(powf, 0xc0400000, 0xff800000, 0x00000000) /* -3, -inf: 0 */
CASE_F_FF(powf, 0xc0400000, 0x7fc00000, 0x7fc00000) /* -3, nan: nan */
CASE_F_FF(powf, 0xc0400000, 0xffc00000, 0x7fc00000) /* -3, -nan: nan */
CASE_F_FF(powf, 0xc0400000, 0x7fa00000, 0x7fc00000) /* -3, nan: nan */
CASE_F_FF(powf, 0x4b000001, 0x00000000, 0x3f800000) /* 8388609, 0: 1 */
CASE_F_FF(powf, 0x4b000001, 0x80000000, 0x3f800000) /* 8388609, -0: 1 */
CASE_F_FF(powf, 0x4b000001, 0x00000001, 0x3f800000) /* 8388609, 1.40129846e-45: 1 */
CASE_F_FF(powf, 0x4b000001, 0x80000001, 0x3f800000) /* 8388609, -1.40129846e-45: 1 */
CASE_F_FF(powf, 0x4b000001, 0x00800000, 0x3f800000) /* 8388609, 1.17549435e-38: 1 */
CASE_F_FF(powf, 0x4b000001, 0x3e800000, 0x425744fd) /* 8388609, 0.25: 53.8173714 */
CASE_F_FF(powf, 0x4b000001, 0x3f000000, 0x453504f4) /* 8388609, 0.5: 2896.30957 */
CASE_F_FF(powf, 0x4b000001, 0xbf000000, 0x39b504f2) /* 8388609, -0.5: 0.000345266948 */
CASE_F_FF(powf, 0x4b000001, 0x3f800000, 0x4b000001) /* 8388609, 1: 8388609 */
CASE_F_FF(powf, 0x4b000001, 0xbf800000, 0x33fffffe) /* 8388609, -1: 1.19209275e-07 */
CASE_F_FF(powf, 0x4b000001, 0x3f800001, 0x4b000011) /* 8388609, 1.00000012: 8388625 */
CASE_F_FF(powf, 0x4b000001, 0x3f7fffff, 0x4afffff2) /* 8388609, 0.99999994: 8388601 */
CASE_F_FF(powf, 0x4b000001, 0xbf800001, 0x33ffffde) /* 8388609, -1.00000012: 1.19209048e-07 */
CASE_F_FF(powf, 0x4b000001, 0x3fc00000, 0x50b504f5) /* 8388609, 1.5: 2.42960077e+10 */
CASE_F_FF(powf, 0x4b000001, 0xbfc00000, 0x2e3504f1) /* 8388609, -1.5: 4.11590241e-11 */
CASE_F_FF(powf, 0x4b000001, 0x40000000, 0x56800002) /* 8388609, 2: 7.0368761e+13 */
CASE_F_FF(powf, 0x4b000001, 0xc0000000, 0x287ffffc) /* 8388609, -2: 1.42108513e-14 */
CASE_F_FF(powf, 0x4b000001, 0x40400000, 0x62000003) /* 8388609, 3: 5.90296021e+20 */
CASE_F_FF(powf, 0x4b000001, 0xc0400000, 0x1cfffffa) /* 8388609, -3: 1.69406529e-21 */
CASE_F_FF(powf, 0x4b000001, 0x4b000001, 0x7f800000) /* 8388609, 8388609: inf */
CASE_F_FF(powf, 0x4b000001, 0xcb000001, 0x00000000) /* 8388609, -8388609: 0 */
CASE_F_FF(powf, 0x4b000001, 0x4b800000, 0x7f800000) /* 8388609, 16777216: inf */
CASE_F_FF(powf, 0x4b000001, 0x4b800001, 0x7f800000) /* 8388609, 16777218: inf */
CASE_F_FF(powf, 0x4b000001, 0xcb800001, 0x00000000) /* 8388609, -16777218: 0 */
CASE_F_FF(powf, 0x4b000001, 0x7f7fffff, 0x7f800000) /* 8388609, 3.40282347e+38: inf */
CASE_F_FF(powf, 0x4b000001, 0xff7fffff, 0x00000000) /* 8388609, -3.40282347e+38: 0 */
CASE_F_FF(powf, 0x4b000001, 0x7f800000, 0x7f800000) /* 8388609, inf: inf */
CASE_F_FF(powf, 0x4b000001, 0xff800000, 0x00000000) /* 8388609, -inf: 0 */
CASE_F_FF(powf, 0x4b000001, 0x7fc00000, 0x7fc00000) /* 8388609, nan: nan */
CASE_F_FF(powf, 0x4b000001, 0xffc00000, 0x7fc00000) /* 8388609, -nan: nan */
CASE_F_FF(powf, 0x4b000001, 0x7fa00000, 0x7fc00000) /* 8388609, nan: nan */
CASE_F_FF(powf, 0xcb000001, 0x00000000, 0x3f800000) /* -8388609, 0: 1 */
CASE_F_FF(powf, 0xcb000001, 0x80000000, 0x3f800000) /* -8388609, -0: 1 */
CASE_F_FF(powf, 0xcb000001, 0x00000001, 0x7fc00000) /* -8388609, 1.40129846e-45: nan */
CASE_F_FF(powf, 0xcb000001, 0x80000001, 0x7fc00000) /* -8388609, -1.40129846e-45: nan */
CASE_F_FF(powf, 0xcb000001, 0x00800000, 0x7fc00000) /* -8388609, 1.17549435e-38: nan */
CASE_F_FF(powf, 0xcb000001, 0x3e800000, 0x7fc00000) /* -8388609, 0.25: nan */
CASE_F_FF(powf, 0xcb000001, 0x3f000000, 0x7fc00000) /* -8388609, 0.5: nan */
CASE_F_FF(powf, 0xcb000001, 0xbf000000, 0x7fc00000) /* -8388609, -0.5: nan */
CASE_F_FF(powf, 0xcb000001, 0x3f800000, 0xcb000001) /* -8388609, 1: -8388609 */
CASE_F_FF(powf, 0xcb000001, 0xbf800000, 0xb3fffffe) /* -8388609, -1: -1.19209275e-07 */
CASE_F_FF(powf, 0xcb000001, 0x3f800001, 0x7fc00000) /* -8388609, 1.00000012: nan */
CASE_F_FF(powf, 0xcb000001, 0x3f7fffff, 0x7fc00000) /* -8388609, 0.99999994: nan */
CASE_F_FF(powf, 0xcb000001, 0xbf800001, 0x7fc00000) /* -8388609, -1.00000012: nan */
CASE_F_FF(powf, 0xcb000001, 0x3fc00000, 0x7fc00000) /* -8388609, 1.5: nan */
CASE_F_FF(powf, 0xcb000001, 0xbfc00000, 0x7fc00000) /* -8388609, -1.5: nan */
CASE_F_FF(powf, 0xcb000001, 0x40000000, 0x56800002) /* -8388609, 2: 7.0368761e+13 */
CASE_F_FF(powf, 0xcb000001, 0xc0000000, 0x287ffffc) /* -8388609, -2: 1.42108513e-14 */
CASE_F_FF(powf, 0xcb000001, 0x40400000, 0xe2000003) /* -8388609, 3: -5.90296021e+20 */
CASE_F_FF(powf, 0xcb000001, 0xc0400000, 0x9cfffffa) /* -8388609, -3: -1.69406529e-21 */
CASE_F_FF(powf, 0xcb000001, 0x4b000001, 0xff800000) /* -8388609, 8388609: -inf */
CASE_F_FF(powf, 0xcb000001, 0xcb000001, 0x80000000) /* -8388609, -8388609: -0 */
CASE_F_FF(powf, 0xcb000001, 0x4b800000, 0x7f800000) /* -8388609, 16777216: inf */
CASE_F_FF(powf, 0xcb000001, 0x4b800001, 0x7f800000) /* -8388609, 16777218: inf */
CASE_F_FF(powf, 0xcb000001, 0xcb800001, 0x00000000) /* -8388609, -16777218: 0 */
CASE_F_FF(powf, 0xcb000001, 0x7f7fffff, 0x7f800000) /* -8388609, 3.40282347e+38: inf */
CASE_F_FF(powf, 0xcb000001, 0xff7fffff, 0x00000000) /* -8388609, -3.40282347e+38: 0 */
CASE_F_FF(powf, 0xcb000001, 0x7f800000, 0x7f800000) /* -8388609, inf: inf */
CASE_F_FF(powf, 0xcb000001, 0xff800000, 0x00000000) /* -8388609, -inf: 0 */
CASE_F_FF(powf, 0xcb000001, 0x7fc00000, 0x7fc00000) /* -8388609, nan: nan */
CASE_F_FF(powf, 0xcb000001, 0xffc00000, 0x7fc00000) /* -8388609, -nan: nan */
CASE_F_FF(powf, 0xcb000001, 0x7fa00000, 0x7fc00000) /* -8388609, nan: nan */
CASE_F_FF(powf, 0x4b800000, 0x00000000, 0x3f800000) /* 16777216, 0: 1 */
CASE_F_FF(powf, 0x4b800000, 0x80000000, 0x3f800000) /* 16777216, -0: 1 */
CASE_F_FF(powf, 0x4b800000, 0x00000001, 0x3f800000) /* 16777216, 1.40129846e-45: 1 */
CASE_F_FF(powf, 0x4b800000, 0x80000001, 0x3f800000) /* 16777216, -1.40129846e-45: 1 */
CASE_F_FF(powf, 0x4b800000, 0x00800000, 0x3f800000) /* 16777216, 1.17549435e-38: 1 */
CASE_F_FF(powf, 0x4b800000, 0x3e800000, 0x42800000) /* 16777216, 0.25: 64 */
CASE_F_FF(powf, 0x4b800000, 0x3f000000, 0x45800000) /* 16777216, 0.5: 4096 */
CASE_F_FF(powf, 0x4b800000, 0xbf000000, 0x39800000) /* 16777216, -0.5: 0.000244140625 */
CASE_F_FF(powf, 0x4b800000, 0x3f800000, 0x4b800000) /* 16777216, 1: 16777216 */
CASE_F_FF(powf, 0x4b800000, 0xbf800000, 0x33800000) /* 16777216, -1: 5.96046448e-08 */
CASE_F_FF(powf, 0x4b800000, 0x3f800001, 0x4b800011) /* 16777216, 1.00000012: 16777250 */
CASE_F_FF(powf, 0x4b800000, 0x3f7fffff, 0x4b7fffef) /* 16777216, 0.99999994: 16777199 */
CASE_F_FF(powf, 0x4b800000, 0xbf800001, 0x337fffdf) /* 16777216, -1.00000012: 5.96045275e-08 */
CASE_F_FF(powf, 0x4b800000, 0x3fc00000, 0x51800000) /* 16777216, 1.5: 6.87194767e+10 */
CASE_F_FF(powf, 0x4b800000, 0xbfc00000, 0x2d800000) /* 16777216, -1.5: 1.45519152e-11 */
CASE_F_FF(powf, 0x4b800000, 0x40000000, 0x57800000) /* 16777216, 2: 2.81474977e+14 */
CASE_F_FF(powf, 0x4b800000, 0xc0000000, 0x27800000) /* 16777216, -2: 3.55271368e-15 */
CASE_F_FF(powf, 0x4b800000, 0x40400000, 0x63800000) /* 16777216, 3: 4.72236648e+21 */
CASE_F_FF(powf, 0x4b800000, 0xc0400000, 0x1b800000) /* 16777216, -3: 2.11758237e-22 */
CASE_F_FF(powf, 0x4b800000, 0x4b000001, 0x7f800000) /* 16777216, 8388609: inf */
CASE_F_FF(powf, 0x4b800000, 0xcb000001, 0x00000000) /* 16777216, -8388609: 0 */
CASE_F_FF(powf, 0x4b800000, 0x4b800000, 0x7f800000) /* 16777216, 16777216: inf */
CASE_F_FF(powf, 0x4b800000, 0x4b800001, 0x7f800000) /* 16777216, 16777218: inf */
CASE_F_FF(powf, 0x4b800000, 0xcb800001, 0x00000000) /* 16777216, -16777218: 0 */
CASE_F_FF(powf, 0x4b800000, 0x7f7fffff, 0x7f800000) /* 16777216, 3.40282347e+38: inf */
CASE_F_FF(powf, 0x4b800000, 0xff7fffff, 0x00000000) /* 16777216, -3.40282347e+38: 0 */
CASE_F_FF(powf, 0x4b800000, 0x7f800000, 0x7f800000) /* 16777216, inf: inf */
CASE_F_FF(powf, 0x4b800000, 0xff800000, 0x00000000) /* 16777216, -inf: 0 */
CASE_F_FF(powf, 0x4b800000, 0x7fc00000, 0x7fc00000) /* 16777216, nan: nan */
CASE_F_FF(powf, 0x4b800000, 0xffc00000, 0x7fc00000) /* 16777216, -nan: nan */
CASE_F_FF(powf, 0x4b800000, 0x7fa00000, 0x7fc00000) /* 16777216, nan: nan */
CASE_F_FF(powf, 0x4b800001, 0x00000000, 0x3f800000) /* 16777218, 0: 1 */
CASE_F_FF(powf, 0x4b800001, 0x80000000, 0x3f800000) /* 16777218, -0: 1 */
CASE_F_FF(powf, 0x4b800001, 0x00000001, 0x3f800000) /* 16777218, 1.40129846e-45: 1 */
CASE_F_FF(powf, 0x4b800001, 0x80000001, 0x3f800000) /* 16777218, -1.40129846e-45: 1 */
CASE_F_FF(powf, 0x4b800001, 0x00800000, 0x3f800000) /* 16777218, 1.17549435e-38: 1 */
CASE_F_FF(powf, 0x4b800001, 0x3e800000, 0x42800000) /* 16777218, 0.25: 64 */
CASE_F_FF(powf, 0x4b800001, 0x3f000000, 0x45800000) /* 16777218, 0.5: 4096 */
CASE_F_FF(powf, 0x4b800001, 0xbf000000, 0x397fffff) /* 16777218, -0.5: 0.00024414061 */
CASE_F_FF(powf, 0x4b800001, 0x3f800000, 0x4b800001) /* 16777218, 1: 16777218 */
CASE_F_FF(powf, 0x4b800001, 0xbf800000, 0x337ffffe) /* 16777218, -1: 5.96046377e-08 */
CASE_F_FF(powf, 0x4b800001, 0x3f800001, 0x4b800012) /* 16777218, 1.00000012: 16777252 */
CASE_F_FF(powf, 0x4b800001, 0x3f7fffff, 0x4b7ffff1) /* 16777218, 0.99999994: 16777201 */
CASE_F_FF(powf, 0x4b800001, 0xbf800001, 0x337fffdd) /* 16777218, -1.00000012: 5.96045204e-08 */
CASE_F_FF(powf, 0x4b800001, 0x3fc00000, 0x51800002) /* 16777218, 1.5: 6.87194931e+10 */
CASE_F_FF(powf, 0x4b800001, 0xbfc00000, 0x2d7ffffd) /* 16777218, -1.5: 1.45519126e-11 */
CASE_F_FF(powf, 0x4b800001, 0x40000000, 0x57800002) /* 16777218, 2: 2.81475044e+14 */
CASE_F_FF(powf, 0x4b800001, 0xc0000000, 0x277ffffc) /* 16777218, -2: 3.55271283e-15 */
CASE_F_FF(powf, 0x4b800001, 0x40400000, 0x63800003) /* 16777218, 3: 4.72236817e+21 */
CASE_F_FF(powf, 0x4b800001, 0xc0400000, 0x1b7ffffa) /* 16777218, -3: 2.11758161e-22 */
CASE_F_FF(powf, 0x4b800001, 0x4b000001, 0x7f800000) /* 16777218, 8388609: inf */
CASE_F_FF(powf, 0x4b800001, 0xcb000001, 0x00000000) /* 16777218, -8388609: 0 */
CASE_F_FF(powf, 0x4b800001, 0x4b800000, 0x7f800000) /* 16777218, 16777216: inf */
CASE_F_FF(powf, 0x4b800001, 0x4b800001, 0x7f800000) /* 16777218, 16777218: inf */
CASE_F_FF(powf, 0x4b800001, 0xcb800001, 0x00000000) /* 16777218, -16777218: 0 */
CASE_F_FF(powf, 0x4b800001, 0x7f7fffff, 0x7f800000) /* 16777218, 3.40282347e+38: inf */
CASE_F_FF(powf, 0x4b800001, 0xff7fffff, 0x00000000) /* 16777218, -3.40282347e+38: 0 */
CASE_F_FF(powf, 0x4b800001, 0x7f800000, 0x7f800000) /* 16777218, inf: inf */
CASE_F_FF(powf, 0x4b800001, 0xff800000, 0x00000000) /* 16777218, -inf: 0 */
CASE_F_FF(powf, 0x4b800001, 0x7fc00000, 0x7fc00000) /* 16777218, nan: nan */
CASE_F_FF(powf, 0x4b800001, 0xffc00000, 0x7fc00000) /* 16777218, -nan: nan */
CASE_F_FF(powf, 0x4b800001, 0x7fa00000, 0x7fc00000) /* 16777218, nan: nan */
CASE_F_FF(powf, 0xcb800001, 0x00000000, 0x3f800000) /* -16777218, 0: 1 */
CASE_F_FF(powf, 0xcb800001, 0x80000000, 0x3f800000) /* -16777218, -0: 1 */
CASE_F_FF(powf, 0xcb800001, 0x00000001, 0x7fc00000) /* -16777218, 1.40129846e-45: nan */
CASE_F_FF(powf, 0xcb800001, 0x80000001, 0x7fc00000) /* -16777218, -1.40129846e-45: nan */
CASE_F_FF(powf, 0xcb800001, 0x00800000, 0x7fc00000) /* -16777218, 1.17549435e-38: nan */
CASE_F_FF(powf, 0xcb800001, 0x3e800000, 0x7fc00000) /* -16777218, 0.25: nan */
CASE_F_FF(powf, 0xcb800001, 0x3f000000, 0x7fc00000) /* -16777218, 0.5: nan */
CASE_F_FF(powf, 0xcb800001, 0xbf000000, 0x7fc00000) /* -16777218, -0.5: nan */
CASE_F_FF(powf, 0xcb800001, 0x3f800000, 0xcb800001) /* -16777218, 1: -16777218 */
CASE_F_FF(powf, 0xcb800001, 0xbf800000, 0xb37ffffe) /* -16777218, -1: -5.96046377e-08 */
CASE_F_FF(powf, 0xcb800001, 0x3f800001, 0x7fc00000) /* -16777218, 1.00000012: nan */
CASE_F_FF(powf, 0xcb800001, 0x3f7fffff, 0x7fc00000) /* -16777218, 0.99999994: nan */
CASE_F_FF(powf, 0xcb800001, 0xbf800001, 0x7fc00000) /* -16777218, -1.00000012: nan */
CASE_F_FF(powf, 0xcb800001, 0x3fc00000, 0x7fc00000) /* -16777218, 1.5: nan */
CASE_F_FF(powf, 0xcb800001, 0xbfc00000, 0x7fc00000) /* -16777218, -1.5: nan */
CASE_F_FF(powf, 0xcb800001, 0x40000000, 0x57800002) /* -16777218, 2: 2.81475044e+14 */
CASE_F_FF(powf, 0xcb800001, 0xc0000000, 0x277ffffc) /* -16777218, -2: 3.55271283e-15 */
CASE_F_FF(powf, 0xcb800001, 0x40400000, 0xe3800003) /* -16777218, 3: -4.72236817e+21 */
CASE_F_FF(powf, 0xcb800001, 0xc0400000, 0x9b7ffffa) /* -16777218, -3: -2.11758161e-22 */
CASE_F_FF(powf, 0xcb800001, 0x4b000001, 0xff800000) /* -16777218, 8388609: -inf */
CASE_F_FF(powf, 0xcb800001, 0xcb000001, 0x80000000) /* -16777218, -8388609: -0 */
CASE_F_FF(powf, 0xcb800001, 0x4b800000, 0x7f800000) /* -16777218, 16777216: inf */
CASE_F_FF(powf, 0xcb800001, 0x4b800001, 0x7f800000) /* -16777218, 16777218: inf */
CASE_F_FF(powf, 0xcb800001, 0xcb800001, 0x00000000) /* -16777218, -16777218: 0 */
CASE_F_FF(powf, 0xcb800001, 0x7f7fffff, 0x7f800000) /* -16777218, 3.40282347e+38: inf */
CASE_F_FF(powf, 0xcb800001, 0xff7fffff, 0x00000000) /* -16777218, -3.40282347e+38: 0 */
CASE_F_FF(powf, 0xcb800001, 0x7f800000, 0x7f800000) /* -16777218, inf: inf */
CASE_F_FF(powf, 0xcb800001, 0xff800000, 0x00000000) /* -16777218, -inf: 0 */
CASE_F_FF(powf, 0xcb800001, 0x7fc00000, 0x7fc00000) /* -16777218, nan: nan */
CASE_F_FF(powf, 0xcb800001, 0xffc00000, 0x7fc00000) /* -16777218, -nan: nan */
CASE_F_FF(powf, 0xcb800001, 0x7fa00000, 0x7fc00000) /* -16777218, nan: nan */
CASE_F_FF(powf, 0x7f7fffff, 0x00000000, 0x3f800000) /* 3.40282347e+38, 0: 1 */
CASE_F_FF(powf, 0x7f7fffff, 0x80000000, 0x3f800000) /* 3.40282347e+38, -0: 1 */
CASE_F_FF(powf, 0x7f7fffff, 0x00000001, 0x3f800000) /* 3.40282347e+38, 1.40129846e-45: 1 */
CASE_F_FF(powf, 0x7f7fffff, 0x80000001, 0x3f800000) /* 3.40282347e+38, -1.40129846e-45: 1 */
CASE_F_FF(powf, 0x7f7fffff, 0x00800000, 0x3f800000) /* 3.40282347e+38, 1.17549435e-38: 1 */
CASE_F_FF(powf, 0x7f7fffff, 0x3e800000, 0x4f800000) /* 3.40282347e+38, 0.25: 4.2949673e+09 */
CASE_F_FF(powf, 0x7f7fffff, 0x3f000000, 0x5f7fffff) /* 3.40282347e+38, 0.5: 1.8446743e+19 */
CASE_F_FF(powf, 0x7f7fffff, 0xbf000000, 0x1f800000) /* 3.40282347e+38, -0.5: 5.42101086e-20 */
CASE_F_FF(powf, 0x7f7fffff, 0x3f800000, 0x7f7fffff) /* 3.40282347e+38, 1: 3.40282347e+38 */
CASE_F_FF(powf, 0x7f7fffff, 0xbf800000, 0x00200000) /* 3.40282347e+38, -1: 2.93873588e-39 */
CASE_F_FF(powf, 0x7f7fffff, 0x3f800001, 0x7f800000) /* 3.40282347e+38, 1.00000012: inf */
CASE_F_FF(powf, 0x7f7fffff, 0x3f7fffff, 0x7f7fffa6) /* 3.40282347e+38, 0.99999994: 3.40280542e+38 */
CASE_F_FF(powf, 0x7f7fffff, 0xbf800001, 0x001fffea) /* 3.40282347e+38, -1.00000012: 2.93870505e-39 */
CASE_F_FF(powf, 0x7f7fffff, 0x3fc00000, 0x7f800000) /* 3.40282347e+38, 1.5: inf */
CASE_F_FF(powf, 0x7f7fffff, 0xbfc00000, 0x00000000) /* 3.40282347e+38, -1.5: 0 */
CASE_F_FF(powf, 0x7f7fffff, 0x40000000, 0x7f800000) /* 3.40282347e+38, 2: inf */
CASE_F_FF(powf, 0x7f7fffff, 0xc0000000, 0x00000000) /* 3.40282347e+38, -2: 0 */
CASE_F_FF(powf, 0x7f7fffff, 0x40400000, 0x7f800000) /* 3.40282347e+38, 3: inf */
CASE_F_FF(powf, 0x7f7fffff, 0xc0400000, 0x00000000) /* 3.40282347e+38, -3: 0 */
CASE_F_FF(powf, 0x7f7fffff, 0x4b000001, 0x7f800000) /* 3.40282347e+38, 8388609: inf */
CASE_F_FF(powf, 0x7f7fffff, 0xcb000001, 0x00000000) /* 3.40282347e+38, -8388609: 0 */
CASE_F_FF(powf, 0x7f7fffff, 0x4b800000, 0x7f800000) /* 3.40282347e+38, 16777216: inf */
CASE_F_FF(powf, 0x7f7fffff, 0x4b800001, 0x7f800000) /* 3.40282347e+38, 16777218: inf */
CASE_F_FF(powf, 0x7f7fffff, 0xcb800001, 0x00000000) /* 3.40282347e+38, -16777218: 0 */
CASE_F_FF(powf, 0x7f7fffff, 0x7f7fffff, 0x7f800000) /* 3.40282347e+38, 3.40282347e+38: inf */
CASE_F_FF(powf, 0x7f7fffff, 0xff7fffff, 0x00000000) /* 3.40282347e+38, -3.40282347e+38: 0 */
CASE_F_FF(powf, 0x7f7fffff, 0x7f800000, 0x7f800000) /* 3.40282347e+38, inf: inf */
CASE_F_FF(powf, 0x7f7fffff, 0xff800000, 0x00000000) /* 3.40282347e+38, -inf: 0 */
CASE_F_FF(powf, 0x7f7fffff, 0x7fc00000, 0x7fc00000) /* 3.40282347e+38, nan: nan */
CASE_F_FF(powf, 0x7f7fffff, 0xffc00000, 0x7fc00000) /* 3.40282347e+38, -nan: nan */
CASE_F_FF(powf, 0x7f7fffff, 0x7fa00000, 0x7fc00000) /* 3.40282347e+38, nan: nan */
CASE_F_FF(powf, 0xff7fffff, 0x00000000, 0x3f800000) /* -3.40282347e+38, 0: 1 */
CASE_F_FF(powf, 0xff7fffff, 0x80000000, 0x3f800000) /* -3.40282347e+38, -0: 1 */
CASE_F_FF(powf, 0xff7fffff, 0x00000001, 0x7fc00000) /* -3.40282347e+38, 1.40129846e-45: nan */
CASE_F_FF(powf, 0xff7fffff, 0x80000001, 0x7fc00000) /* -3.40282347e+38, -1.40129846e-45: nan */
CASE_F_FF(powf, 0xff7fffff, 0x00800000, 0x7fc00000) /* -3.40282347e+38, 1.17549435e-38: nan */
CASE_F_FF(powf, 0xff7fffff, 0x3e800000, 0x7fc00000) /* -3.40282347e+38, 0.25: nan */
CASE_F_FF(powf, 0xff7fffff, 0x3f000000, 0x7fc00000) /* -3.40282347e+38, 0.5: nan */
CASE_F_FF(powf, 0xff7fffff, 0xbf000000, 0x7fc00000) /* -3.40282347e+38, -0.5: nan */
CASE_F_FF(powf, 0xff7fffff, 0x3f800000, 0xff7fffff) /* -3.40282347e+38, 1: -3.40282347e+38 */
CASE_F_FF(powf, 0xff7fffff, 0xbf800000, 0x80200000) /* -3.40282347e+38, -1: -2.93873588e-39 */
CASE_F_FF(powf, 0xff7fffff, 0x3f800001, 0x7fc00000) /* -3.40282347e+38, 1.00000012: nan */
CASE_F_FF(powf, 0xff7fffff, 0x3f7fffff, 0x7fc00000) /* -3.40282347e+38, 0.99999994: nan */
CASE_F_FF(powf, 0xff7fffff, 0xbf800001, 0x7fc00000) /* -3.40282347e+38, -1.00000012: nan */
CASE_F_FF(powf, 0xff7fffff, 0x3fc00000, 0x7fc00000) /* -3.40282347e+38, 1.5: nan */
CASE_F_FF(powf, 0xff7fffff, 0xbfc00000, 0x7fc00000) /* -3.40282347e+38, -1.5: nan */
CASE_F_FF(powf, 0xff7fffff, 0x40000000, 0x7f800000) /* -3.40282347e+38, 2: inf */
CASE_F_FF(powf, 0xff7fffff, 0xc0000000, 0x00000000) /* -3.40282347e+38, -2: 0 */
CASE_F_FF(powf, 0xff7fffff, 0x40400000, 0xff800000) /* -3.40282347e+38, 3: -inf */
CASE_F_FF(powf, 0xff7fffff, 0xc0400000, 0x80000000) /* -3.40282347e+38, -3: -0 */
CASE_F_FF(powf, 0xff7fffff, 0x4b000001, 0xff800000) /* -3.40282347e+38, 8388609: -inf */
CASE_F_FF(powf, 0xff7fffff, 0xcb000001, 0x80000000) /* -3.40282347e+38, -8388609: -0 */
CASE_F_FF(powf, 0xff7fffff, 0x4b800000, 0x7f800000) /* -3.40282347e+38, 16777216: inf */
CASE_F_FF(powf, 0xff7fffff, 0x4b800001, 0x7f800000) /* -3.40282347e+38, 16777218: inf */
CASE_F_FF(powf, 0xff7fffff, 0xcb800001, 0x00000000) /* -3.40282347e+38, -16777218: 0 */
CASE_F_FF(powf, 0xff7fffff, 0x7f7fffff, 0x7f800000) /* -3.40282347e+38, 3.40282347e+38: inf */
CASE_F_FF(powf, 0xff7fffff, 0xff7fffff, 0x00000000) /* -3.40282347e+38, -3.40282347e+38: 0 */
CASE_F_FF(powf, 0xff7fffff, 0x7f800000, 0x7f800000) /* -3.40282347e+38, inf: inf */
CASE_F_FF(powf, 0xff7fffff, 0xff800000, 0x00000000) /* -3.40282347e+38, -inf: 0 */
CASE_F_FF(powf, 0xff7fffff, 0x7fc00000, 0x7fc00000) /* -3.40282347e+38, nan: nan */
CASE_F_FF(powf, 0xff7fffff, 0xffc00000, 0x7fc00000) /* -3.40282347e+38, -nan: nan */
CASE_F_FF(powf, 0xff7fffff, 0x7fa00000, 0x7fc00000) /* -3.40282347e+38, nan: nan */
CASE_F_FF(powf, 0x7f800000, 0x00000000, 0x3f800000) /* inf, 0: 1 */
CASE_F_FF(powf, 0x7f800000, 0x80000000, 0x3f800000) /* inf, -0: 1 */
CASE_F_FF(powf, 0x7f800000, 0x00000001, 0x7f800000) /* inf, 1.40129846e-45: inf */
CASE_F_FF(powf, 0x7f800000, 0x80000001, 0x00000000) /* inf, -1.40129846e-45: 0 */
CASE_F_FF(powf, 0x7f800000, 0x00800000, 0x7f800000) /* inf, 1.17549435e-38: inf */
CASE_F_FF(powf, 0x7f800000, 0x3e800000, 0x7f800000) /* inf, 0.25: inf */
CASE_F_FF(powf, 0x7f800000, 0x3f000000, 0x7f800000) /* inf, 0.5: inf */
CASE_F_FF(powf, 0x7f800000, 0xbf000000, 0x00000000) /* inf, -0.5: 0 */
CASE_F_FF(powf, 0x7f800000, 0x3f800000, 0x7f800000) /* inf, 1: inf */
CASE_F_FF(powf, 0x7f800000, 0xbf800000, 0x00000000) /* inf, -1: 0 */
CASE_F_FF(powf, 0x7f800000, 0x3f800001, 0x7f800000) /* inf, 1.00000012: inf */
CASE_F_FF(powf, 0x7f800000, 0x3f7fffff, 0x7f800000) /* inf, 0.99999994: inf */
CASE_F_FF(powf, 0x7f800000, 0xbf800001, 0x00000000) /* inf, -1.00000012: 0 */
CASE_F_FF(powf, 0x7f800000, 0x3fc00000, 0x7f800000) /* inf, 1.5: inf */
CASE_F_FF(powf, 0x7f800000, 0xbfc00000, 0x00000000) /* inf, -1.5: 0 */
CASE_F_FF(powf, 0x7f800000, 0x40000000, 0x7f800000) /* inf, 2: inf */
CASE_F_FF(powf, 0x7f800000, 0xc0000000, 0x00000000) /* inf, -2: 0 */
CASE_F_FF(powf, 0x7f800000, 0x40400000, 0x7f800000) /* inf, 3: inf */
CASE_F_FF(powf, 0x7f800000, 0xc0400000, 0x00000000) /* inf, -3: 0 */
CASE_F_FF(powf, 0x7f800000, 0x4b000001, 0x7f800000) /* inf, 8388609: inf */
CASE_F_FF(powf, 0x7f800000, 0xcb000001, 0x00000000) /* inf, -8388609: 0 */
CASE_F_FF(powf, 0x7f800000, 0x4b800000, 0x7f800000) /* inf, 16777216: inf */
CASE_F_FF(powf, 0x7f800000, 0x4b800001, 0x7f800000) /* inf, 16777218: inf */
CASE_F_FF(powf, 0x7f800000, 0xcb800001, 0x00000000) /* inf, -16777218: 0 */
CASE_F_FF(powf, 0x7f800000, 0x7f7fffff, 0x7f800000) /* inf, 3.40282347e+38: inf */
CASE_F_FF(powf, 0x7f800000, 0xff7fffff, 0x00000000) /* inf, -3.40282347e+38: 0 */
CASE_F_FF(powf, 0x7f800000, 0x7f800000, 0x7f800000) /* inf, inf: inf */
CASE_F_FF(powf, 0x7f800000, 0xff800000, 0x00000000) /* inf, -inf: 0 */
CASE_F_FF(powf, 0x7f800000, 0x7fc00000, 0x7fc00000) /* inf, nan: nan */
CASE_F_FF(powf, 0x7f800000, 0xffc00000, 0x7fc00000) /* inf, -nan: nan */
CASE_F_FF(powf, 0x7f800000, 0x7fa00000, 0x7fc00000) /* inf, nan: nan */
CASE_F_FF(powf, 0xff800000, 0x00000000, 0x3f800000) /* -inf, 0: 1 */
CASE_F_FF(powf, 0xff800000, 0x80000000, 0x3f800000) /* -inf, -0: 1 */
CASE_F_FF(powf, 0xff800000, 0x00000001, 0x7f800000) /* -inf, 1.40129846e-45: inf */
CASE_F_FF(powf, 0xff800000, 0x80000001, 0x00000000) /* -inf, -1.40129846e-45: 0 */
CASE_F_FF(powf, 0xff800000, 0x00800000, 0x7f800000) /* -inf, 1.17549435e-38: inf */
CASE_F_FF(powf, 0xff800000, 0x3e800000, 0x7f800000) /* -inf, 0.25: inf */
CASE_F_FF(powf, 0xff800000, 0x3f000000, 0x7f800000) /* -inf, 0.5: inf */
CASE_F_FF(powf, 0xff800000, 0xbf000000, 0x00000000) /* -inf, -0.5: 0 */
CASE_F_FF(powf, 0xff800000, 0x3f800000, 0xff800000) /* -inf, 1: -inf */
CASE_F_FF(powf, 0xff800000, 0xbf800000, 0x80000000) /* -inf, -1: -0 */
CASE_F_FF(powf, 0xff800000, 0x3f800001, 0x7f800000) /* -inf, 1.00000012: inf */
CASE_F_FF(powf, 0xff800000, 0x3f7fffff, 0x7f800000) /* -inf, 0.99999994: inf */
CASE_F_FF(powf, 0xff800000, 0xbf800001, 0x00000000) /* -inf, -1.00000012: 0 */
CASE_F_FF(powf, 0xff800000, 0x3fc00000, 0x7f800000) /* -inf, 1.5: inf */
CASE_F_FF(powf, 0xff800000, 0xbfc00000, 0x00000000) /* -inf, -1.5: 0 */
CASE_F_FF(powf, 0xff800000, 0x40000000, 0x7f800000) /* -inf, 2: inf */
CASE_F_FF(powf, 0xff800000, 0xc0000000, 0x00000000) /* -inf, -2: 0 */
CASE_F_FF(powf, 0xff800000, 0x40400000, 0xff800000) /* -inf, 3: -inf */
CASE_F_FF(powf, 0xff800000, 0xc0400000, 0x80000000) /* -inf, -3: -0 */
CASE_F_FF(powf, 0xff800000, 0x4b000001, 0xff800000) /* -inf, 8388609: -inf */
CASE_F_FF(powf, 0xff800000, 0xcb000001, 0x80000000) /* -inf, -8388609: -0 */
CASE_F_FF(powf, 0xff800000, 0x4b800000, 0x7f800000) /* -inf, 16777216: inf */
CASE_F_FF(powf, 0xff800000, 0x4b800001, 0x7f800000) /* -inf, 16777218: inf */
CASE_F_FF(powf, 0xff800000, 0xcb800001, 0x00000000) /* -inf, -16777218: 0 */
CASE_F_FF(powf, 0xff800000, 0x7f7fffff, 0x7f800000) /* -inf, 3.40282347e+38: inf */
CASE_F_FF(powf, 0xff800000, 0xff7fffff, 0x00000000) /* -inf, -3.40282347e+38: 0 */
CASE_F_FF(powf, 0xff800000, 0x7f800000, 0x7f800000) /* -inf, inf: inf */
CASE_F_FF(powf, 0xff800000, 0xff800000, 0x00000000) /* -inf, -inf: 0 */
CASE_F_FF(powf, 0xff800000, 0x7fc00000, 0x7fc00000) /* -inf, nan: nan */
CASE_F_FF(powf, 0xff800000, 0xffc00000, 0x7fc00000) /* -inf, -nan: nan */
CASE_F_FF(powf, 0xff800000, 0x7fa00000, 0x7fc00000) /* -inf, nan: nan */
CASE_F_FF(powf, 0x7fc00000, 0x00000000, 0x3f800000) /* nan, 0: 1 */
CASE_F_FF(powf, 0x7fc00000, 0x80000000, 0x3f800000) /* nan, -0: 1 */
CASE_F_FF(powf, 0x7fc00000, 0x00000001, 0x7fc00000) /* nan, 1.40129846e-45: nan */
CASE_F_FF(powf, 0x7fc00000, 0x80000001, 0x7fc00000) /* nan, -1.40129846e-45: nan */
CASE_F_FF(powf, 0x7fc00000, 0x00800000, 0x7fc00000) /* nan, 1.17549435e-38: nan */
CASE_F_FF(powf, 0x7fc00000, 0x3e800000, 0x7fc00000) /* nan, 0.25: nan */
CASE_F_FF(powf, 0x7fc00000, 0x3f000000, 0x7fc00000) /* nan, 0.5: nan */
CASE_F_FF(powf, 0x7fc00000, 0xbf000000, 0x7fc00000) /* nan, -0.5: nan */
CASE_F_FF(powf, 0x7fc00000, 0x3f800000, 0x7fc00000) /* nan, 1: nan */
CASE_F_FF(powf, 0x7fc00000, 0xbf800000, 0x7fc00000) /* nan, -1: nan */
CASE_F_FF(powf, 0x7fc00000, 0x3f800001, 0x7fc00000) /* nan, 1.00000012: nan */
CASE_F_FF(powf, 0x7fc00000, 0x3f7fffff, 0x7fc00000) /* nan, 0.99999994: nan */
CASE_F_FF(powf, 0x7fc00000, 0xbf800001, 0x7fc00000) /* nan, -1.00000012: nan */
CASE_F_FF(powf, 0x7fc00000, 0x3fc00000, 0x7fc00000) /* nan, 1.5: nan */
CASE_F_FF(powf, 0x7fc00000, 0xbfc00000, 0x7fc00000) /* nan, -1.5: nan */
CASE_F_FF(powf, 0x7fc00000, 0x40000000, 0x7fc00000) /* nan, 2: nan */
CASE_F_FF(powf, 0x7fc00000, 0xc0000000, 0x7fc00000) /* nan, -2: nan */
CASE_F_FF(powf, 0x7fc00000, 0x40400000, 0x7fc00000) /* nan, 3: nan */
CASE_F_FF(powf, 0x7fc00000, 0xc0400000, 0x7fc00000) /* nan, -3: nan */
CASE_F_FF(powf, 0x7fc00000, 0x4b000001, 0x7fc00000) /* nan, 8388609: nan */
CASE_F_FF(powf, 0x7fc00000, 0xcb000001, 0x7fc00000) /* nan, -8388609: nan */
CASE_F_FF(powf, 0x7fc00000, 0x4b800000, 0x7fc00000) /* nan, 16777216: nan */
CASE_F_FF(powf, 0x7fc00000, 0x4b800001, 0x7fc00000) /* nan, 16777218: nan */
CASE_F_FF(powf, 0x7fc00000, 0xcb800001, 0x7fc00000) /* nan, -16777218: nan */
CASE_F_FF(powf, 0x7fc00000, 0x7f7fffff, 0x7fc00000) /* nan, 3.40282347e+38: nan */
CASE_F_FF(powf, 0x7fc00000, 0xff7fffff, 0x7fc00000) /* nan, -3.40282347e+38: nan */
CASE_F_FF(powf, 0x7fc00000, 0x7f800000, 0x7fc00000) /* nan, inf: nan */
CASE_F_FF(powf, 0x7fc00000, 0xff800000, 0x7fc00000) /* nan, -inf: nan */
CASE_F_FF(powf, 0x7fc00000, 0x7fc00000, 0x7fc00000) /* nan, nan: nan */
CASE_F_FF(powf, 0x7fc00000, 0xffc00000, 0x7fc00000) /* nan, -nan: nan */
CASE_F_FF(powf, 0x7fc00000, 0x7fa00000, 0x7fc00000) /* nan, nan: nan */
CASE_F_FF(powf, 0xffc00000, 0x00000000, 0x3f800000) /* -nan, 0: 1 */
CASE_F_FF(powf, 0xffc00000, 0x80000000, 0x3f800000) /* -nan, -0: 1 */
CASE_F_FF(powf, 0xffc00000, 0x00000001, 0x7fc00000) /* -nan, 1.40129846e-45: nan */
CASE_F_FF(powf, 0xffc00000, 0x80000001, 0x7fc00000) /* -nan, -1.40129846e-45: nan */
CASE_F_FF(powf, 0xffc00000, 0x00800000, 0x7fc00000) /* -nan, 1.17549435e-38: nan */
CASE_F_FF(powf, 0xffc00000, 0x3e800000, 0x7fc00000) /* -nan, 0.25: nan */
CASE_F_FF(powf, 0xffc00000, 0x3f000000, 0x7fc00000) /* -nan, 0.5: nan */
CASE_F_FF(powf, 0xffc00000, 0xbf000000, 0x7fc00000) /* -nan, -0.5: nan */
CASE_F_FF(powf, 0xffc00000, 0x3f800000, 0x7fc00000) /* -nan, 1: nan */
CASE_F_FF(powf, 0xffc00000, 0xbf800000, 0x7fc00000) /* -nan, -1: nan */
CASE_F_FF(powf, 0xffc00000, 0x3f800001, 0x7fc00000) /* -nan, 1.00000012: nan */
CASE_F_FF(powf, 0xffc00000, 0x3f7fffff, 0x7fc00000) /* -nan, 0.99999994: nan */
CASE_F_FF(powf, 0xffc00000, 0xbf800001, 0x7fc00000) /* -nan, -1.00000012: nan */
CASE_F_FF(powf, 0xffc00000, 0x3fc00000, 0x7fc00000) /* -nan, 1.5: nan */
CASE_F_FF(powf, 0xffc00000, 0xbfc00000, 0x7fc00000) /* -nan, -1.5: nan */
CASE_F_FF(powf, 0xffc00000, 0x40000000, 0x7fc00000) /* -nan, 2: nan */
CASE_F_FF(powf, 0xffc00000, 0xc0000000, 0x7fc00000) /* -nan, -2: nan */
CASE_F_FF(powf, 0xffc00000, 0x40400000, 0x7fc00000) /* -nan, 3: nan */
CASE_F_FF(powf, 0xffc00000, 0xc0400000, 0x7fc00000) /* -nan, -3: nan */
CASE_F_FF(powf, 0xffc00000, 0x4b000001, 0x7fc00000) /* -nan, 8388609: nan */
CASE_F_FF(powf, 0xffc00000, 0xcb000001, 0x7fc00000) /* -nan, -8388609: nan */
CASE_F_FF(powf, 0xffc00000, 0x4b800000, 0x7fc00000) /* -nan, 16777216: nan */
CASE_F_FF(powf, 0xffc00000, 0x4b800001, 0x7fc00000) /* -nan, 16777218: nan */
CASE_F_FF(powf, 0xffc00000, 0xcb800001, 0x7fc00000) /* -nan, -16777218: nan */
CASE_F_FF(powf, 0xffc00000, 0x7f7fffff, 0x7fc00000) /* -nan, 3.40282347e+38: nan */
CASE_F_FF(powf, 0xffc00000, 0xff7fffff, 0x7fc00000) /* -nan, -3.40282347e+38: nan */
CASE_F_FF(powf, 0xffc00000, 0x7f800000, 0x7fc00000) /* -nan, inf: nan */
CASE_F_FF(powf, 0xffc00000, 0xff800000, 0x7fc00000) /* -nan, -inf: nan */
CASE_F_FF(powf, 0xffc00000, 0x7fc00000, 0x7fc00000) /* -nan, nan: nan */
CASE_F_FF(powf, 0xffc00000, 0xffc00000, 0x7fc00000) /* -nan, -nan: nan */
CASE_F_FF(powf, 0xffc00000, 0x7fa00000, 0x7fc00000) /* -nan, nan: nan */
CASE_F_FF(powf, 0x7fa00000, 0x00000000, 0x7fc00000) /* nan, 0: nan */
CASE_F_FF(powf, 0x7fa00000, 0x80000000, 0x7fc00000) /* nan, -0: nan */
CASE_F_FF(powf, 0x7fa00000, 0x00000001, 0x7fc00000) /* nan, 1.40129846e-45: nan */
CASE_F_FF(powf, 0x7fa00000, 0x80000001, 0x7fc00000) /* nan, -1.40129846e-45: nan */
CASE_F_FF(powf, 0x7fa00000, 0x00800000, 0x7fc00000) /* nan, 1.17549435e-38: nan */
CASE_F_FF(powf, 0x7fa00000, 0x3e800000, 0x7fc00000) /* nan, 0.25: nan */
CASE_F_FF(powf, 0x7fa00000, 0x3f000000, 0x7fc00000) /* nan, 0.5: nan */
CASE_F_FF(powf, 0x7fa00000, 0xbf000000, 0x7fc00000) /* nan, -0.5: nan */
CASE_F_FF(powf, 0x7fa00000, 0x3f800000, 0x7fc00000) /* nan, 1: nan */
CASE_F_FF(powf, 0x7fa00000, 0xbf800000, 0x7fc00000) /* nan, -1: nan */
CASE_F_FF(powf, 0x7fa00000, 0x3f800001, 0x7fc00000) /* nan, 1.00000012: nan */
CASE_F_FF(powf, 0x7fa00000, 0x3f7fffff, 0x7fc00000) /* nan, 0.99999994: nan */
CASE_F_FF(powf, 0x7fa00000, 0xbf800001, 0x7fc00000) /* nan, -1.00000012: nan */
CASE_F_FF(powf, 0x7fa00000, 0x3fc00000, 0x7fc00000) /* nan, 1.5: nan */
CASE_F_FF(powf, 0x7fa00000, 0xbfc00000, 0x7fc00000) /* nan, -1.5: nan */
CASE_F_FF(powf, 0x7fa00000, 0x40000000, 0x7fc00000) /* nan, 2: nan */
CASE_F_FF(powf, 0x7fa00000, 0xc0000000, 0x7fc00000) /* nan, -2: nan */
CASE_F_FF(powf, 0x7fa00000, 0x40400000, 0x7fc00000) /* nan, 3: nan */
CASE_F_FF(powf, 0x7fa00000, 0xc0400000, 0x7fc00000) /* nan, -3: nan */
CASE_F_FF(powf, 0x7fa00000, 0x4b000001, 0x7fc00000) /* nan, 8388609: nan */
CASE_F_FF(powf, 0x7fa00000, 0xcb000001, 0x7fc00000) /* nan, -8388609: nan */
CASE_F_FF(powf, 0x7fa00000, 0x4b800000, 0x7fc00000) /* nan, 16777216: nan */
CASE_F_FF(powf, 0x7fa00000, 0x4b800001, 0x7fc00000) /* nan, 16777218: nan */
CASE_F_FF(powf, 0x7fa00000, 0xcb800001, 0x7fc00000) /* nan, -16777218: nan */
CASE_F_FF(powf, 0x7fa00000, 0x7f7fffff, 0x7fc00000) /* nan, 3.40282347e+38: nan */
CASE_F_FF(powf, 0x7fa00000, 0xff7fffff, 0x7fc00000) /* nan, -3.40282347e+38: nan */
CASE_F_FF(powf, 0x7fa00000, 0x7f800000, 0x7fc00000) /* nan, inf: nan */
CASE_F_FF(powf, 0x7fa00000, 0xff800000, 0x7fc00000) /* nan, -inf: nan */
CASE_F_FF(powf, 0x7fa00000, 0x7fc00000, 0x7fc00000) /* nan, nan: nan */
CASE_F_FF(powf, 0x7fa00000, 0xffc00000, 0x7fc00000) /* nan, -nan: nan */
CASE_F_FF(powf, 0x7fa00000, 0x7fa00000, 0x7fc00000) /* nan, nan: nan */
CASE_F_FF(powf, 0x40000000, 0x43000000, 0x7f800000) /* 2, 128: inf */
CASE_F_FF(powf, 0x40000000, 0x42ffffff, 0x7f7fffa7) /* 2, 127.999992: 3.40280562e+38 */
CASE_F_FF(powf, 0x40000000, 0xc2fc0000, 0x00800000) /* 2, -126: 1.17549435e-38 */
CASE_F_FF(powf, 0x40000000, 0xc2fc0001, 0x007fffd4) /* 2, -126.000008: 1.17548819e-38 */
CASE_F_FF(powf, 0x40000000, 0xc3150000, 0x00000001) /* 2, -149: 1.40129846e-45 */
CASE_F_FF(powf, 0x40000000, 0xc3160000, 0x00000000) /* 2, -150: 0 */
CASE_F_FF(powf, 0x40000000, 0xc3158000, 0x00000001) /* 2, -149.5: 1.40129846e-45 */
CASE_F_FF(powf, 0x40000000, 0xc3154000, 0x00000001) /* 2, -149.25: 1.40129846e-45 */
CASE_F_FF(powf, 0x3f800001, 0x4cb17218, 0x477ffff5) /* 1.00000012, 93032640: 65535.957 */
CASE_F_FF(powf, 0x3f800001, 0x4cb17217, 0x477fffe5) /* 1.00000012, 93032632: 65535.8945 */
CASE_F_FF(powf, 0x3f800001, 0xcd8a7fff, 0x268435e2) /* 1.00000012, -290455520: 9.17394492e-16 */
CASE_F_FF(powf, 0x3f7fffff, 0x4e317218, 0x1f7fffe8) /* 0.99999994, 744261120: 5.42100311e-20 */
CASE_F_FF(powf, 0x3f7fffff, 0xce317218, 0x5f80000c) /* 0.99999994, -744261120: 1.84467705e+19 */
CASE_F_FF(powf, 0x7f7fffff, 0x3f800000, 0x7f7fffff) /* 3.40282347e+38, 1: 3.40282347e+38 */
CASE_F_FF(powf, 0x7f7fffff, 0x3f000000, 0x5f7fffff) /* 3.40282347e+38, 0.5: 1.8446743e+19 */
CASE_F_FF(powf, 0x7f7fffff, 0xbf800000, 0x00200000) /* 3.40282347e+38, -1: 2.93873588e-39 */
CASE_F_FF(powf, 0x00000001, 0x3f000000, 0x1a3504f3) /* 1.40129846e-45, 0.5: 3.74339207e-23 */
CASE_F_FF(powf, 0x00000001, 0xbf800000, 0x7f800000) /* 1.40129846e-45, -1: inf */
CASE_F_FF(powf, 0x00000001, 0xbe800000, 0x521837f0) /* 1.40129846e-45, -0.25: 1.63443376e+11 */
CASE_F_FF(powf, 0x00400000, 0x3f800000, 0x00400000) /* 5.87747175e-39, 1: 5.87747175e-39 */
CASE_F_FF(powf, 0x00800000, 0xbf800000, 0x7e800000) /* 1.17549435e-38, -1: 8.50705917e+37 */
CASE_F_FF(powf, 0xc0000000, 0x40400000, 0xc1000000) /* -2, 3: -8 */
CASE_F_FF(powf, 0xc0000000, 0x40000000, 0x40800000) /* -2, 2: 4 */
CASE_F_FF(powf, 0xbf000000, 0xc0400000, 0xc1000000) /* -0.5, -3: -8 */
CASE_F_FF(powf, 0xc0400000, 0x41700000, 0xcb5af26b) /* -3, 15: -14348907 */
CASE_F_FF(powf, 0xbf800000, 0x4b800000, 0x3f800000) /* -1, 16777216: 1 */
CASE_F_FF(powf, 0xbf800000, 0x4b7fffff, 0xbf800000) /* -1, 16777215: -1 */
CASE_F_FF(powf, 0xc1000000, 0x3eaaaaab, 0x7fc00000) /* -8, 0.333333343: nan */
CASE_F_FF(powf, 0xc0000000, 0xc3150000, 0x80000001) /* -2, -149: -1.40129846e-45 */
CASE_F_FF(powf, 0xc0000000, 0x43000000, 0x7f800000) /* -2, 128: inf */
CASE_F_FF(powf, 0xc0000000, 0x42fe0000, 0xff000000) /* -2, 127: -1.70141183e+38 */
CASE_F_FF(powf, 0x3f800800, 0x40000000, 0x3f801000) /* 1.00024414, 2: 1.00048828 */
CASE_F_FF(powf, 0x45800800, 0x40000000, 0x4b801000) /* 4097, 2: 16785408 */
CASE_F_FF(powf, 0x43808000, 0x40400000, 0x4b818180) /* 257, 3: 16974592 */
CASE_F_FF(powf, 0x47810080, 0x3fc00000, 0x4b818180) /* 66049, 1.5: 16974592 */
CASE_F_FF(powf, 0x3f3504f3, 0x43000000, 0x1f7fffdb) /* 0.707106769, 128: 5.42099891e-20 */
CASE_F_FF(powf, 0x41200000, 0x42180000, 0x7e967699) /* 10, 38: 9.99999968e+37 */
CASE_F_FF(powf, 0x41200000, 0xc2340000, 0x00000001) /* 10, -45: 1.40129846e-45 */
CASE_F_FF(powf, 0x461c4000, 0xbfa00000, 0x3727c5ac) /* 10000, -1.25: 9.99999975e-06 */
CASE_F_FF(powf, 0x4fc1cc80, 0x3fc00000, 0x57ee76a2) /* 6.5028096e+09, 1.5: 5.24386583e+14 */
CASE_F_FF(powf, 0x16bf5880, 0x3fc00000, 0x0269f334) /* 3.09135656e-25, 1.5: 1.71879324e-37 */
CASE_F_FF(powf, 0x156a7900, 0x3fc00000, 0x007032e6) /* 4.73513758e-26, 1.5: 1.03038345e-38 */
CASE_F_FF(powf, 0x3c93b480, 0x3fc00000, 0x3b1eaae6) /* 0.018030405, 1.5: 0.00242107501 */
CASE_F_FF(powf, 0x4493b480, 0x3fc00000, 0x471eaae6) /* 1181.64062, 1.5: 40618.8984 */
CASE_F_FF(powf, 0x492cad10, 0x3fa00000, 0x4b9c7cd6) /* 707281, 1.25: 20511148 */
CASE_F_FF(powf, 0x413a464f, 0x42109487, 0x7f800000) /* 11.6421652, 36.1450462: inf */
CASE_F_FF(powf, 0x43e9af67, 0x3fa8498d, 0x454a35c1) /* 467.370331, 1.31474459: 3235.35962 */
CASE_F_FF(powf, 0x499cda49, 0x408c9883, 0x6c0f18aa) /* 1284937.12, 4.39361715: 6.9197146e+26 */
CASE_F_FF(powf, 0x2de7a54f, 0xbfb5af33, 0x586c3a3b) /* 2.63350713e-11, -1.41940916: 1.03893937e+15 */
CASE_F_FF(powf, 0x65c9c7a7, 0xbfe352ca, 0x00001d0d) /* 1.19109825e+23, -1.77596402: 1.04214567e-41 */
CASE_F_FF(powf, 0x57d1f834, 0xbe99b966, 0x3825e08a) /* 4.61727909e+14, -0.300242603: 3.95481838e-05 */
CASE_F_FF(powf, 0x11ff0458, 0x3f9b54e9, 0x083cfcd3) /* 4.02345832e-28, 1.21352875: 5.68713856e-34 */
CASE_F_FF(powf, 0x63444d50, 0x3fe4b7fd, 0x7f7ab172) /* 3.62113279e+21, 1.78686488: 3.33228348e+38 */
CASE_F_FF(powf, 0x49cb626f, 0x405bb99f, 0x62f89a2a) /* 1666125.88, 3.43320441: 2.29295061e+21 */
CASE_F_FF(powf, 0x6615abed, 0xbf179bdd, 0x2899d66e) /* 1.76701019e+23, -0.592222035: 1.70794063e-14 */
CASE_F_FF(powf, 0x53731c14, 0xbfef86dd, 0x1a1c3605) /* 1.04414813e+12, -1.8713032: 3.23036805e-23 */
CASE_F_FF(powf, 0x4553383c, 0x406c8c23, 0x55209a60) /* 3379.51465, 3.69605327: 1.1036556e+13 */
CASE_F_FF(powf, 0x2fc1e24d, 0x40852585, 0x00051586) /* 3.52672919e-10, 4.16083002: 4.66898635e-40 */
CASE_F_FF(powf, 0x4bda1844, 0x408f0d12, 0x76d397b0) /* 28586120, 4.4703455: 2.14580317e+33 */
CASE_F_FF(powf, 0x3d5a0ac3, 0x40dad5d1, 0x3105a3c4) /* 0.0532329194, 6.83860064: 1.94471372e-09 */
CASE_F_FF(powf, 0x40e6eb51, 0x40b38f9d, 0x477fd8a1) /* 7.21622515, 5.61128092: 65496.6289 */
CASE_F_FF(powf, 0x69c14c39, 0xbf9849b3, 0x0d238bc6) /* 2.92103293e+25, -1.18974912: 5.03964991e-31 */
CASE_F_FF(powf, 0x355cda65, 0x40a15fce, 0x0c860dc8) /* 8.22741924e-07, 5.04294491: 2.06542633e-31 */
CASE_F_FF(powf, 0x74cc2494, 0xbecc5913, 0x2a2bd39d) /* 1.29390924e+32, -0.399117082: 1.52612691e-13 */
CASE_F_FF(powf, 0x0898689c, 0xbf0ffd14, 0x5e5414a4) /* 9.17276078e-34, -0.562455416: 3.82050494e+18 */
CASE_F_FF(powf, 0x6d804f84, 0x3f9d0b26, 0x77eb75dc) /* 4.96377622e+27, 1.22690272: 9.55140808e+33 */
CASE_F_FF(powf, 0x01599a36, 0xbdbae0dd, 0x452199ed) /* 3.99672463e-38, -0.0912492052: 2585.62036 */
CASE_F_FF(powf, 0x5dafecf4, 0xc01940ec, 0x00000013) /* 1.58459692e+18, -2.39458752: 2.66246708e-44 */
CASE_F_FF(powf, 0x70e8e2dc, 0xbf2cbede, 0x1e1c4ca5) /* 5.76598227e+29, -0.674787402: 8.27442095e-21 */
CASE_F_FF(powf, 0x04549025, 0x3c3967a9, 0x3eca7b6b) /* 2.49866682e-36, 0.0113162184: 0.395472854 */
CASE_F_FF(powf, 0x3f80002d, 0xca62119a, 0x31216c42) /* 1.00000536, -3703910.5: 2.3490121e-09 */
CASE_F_FF(powf, 0x3f7ffe4b, 0x4a2cd893, 0x0a3f6a0d) /* 0.999973953, 2831908.75: 9.21626142e-33 */
CASE_F_FF(powf, 0x3f800080, 0xca381884, 0x1e4247bb) /* 1.00001526, -3016225: 1.0285108e-20 */
CASE_F_FF(powf, 0x3f800002, 0x4d47507a, 0x636cc9b5) /* 1.00000024, 208996256: 4.36796612e+21 */
CASE_F_FF(powf, 0x3f800029, 0x4ac6f0f5, 0x567a2347) /* 1.00000489, 6518906.5: 6.87573555e+13 */
CASE_F_FF(powf, 0x3f7fff1b, 0xcac1f5a7, 0x7e0eb0be) /* 0.999986351, -6355667.5: 4.74170183e+37 */
CASE_F_FF(powf, 0x3f7fff4c, 0x4a3805ee, 0x2821169a) /* 0.999989271, 3015035.5: 8.94219628e-15 */
CASE_F_FF(powf, 0x3f8001f7, 0x4977c61c, 0x6b5da1bc) /* 1.00005996, 1014881.75: 2.67936375e+26 */
CASE_F_FF(powf, 0x3f7fffec, 0xcbe34767, 0x59167ca3) /* 0.999998808, -29789902: 2.64739288e+15 */
CASE_F_FF(powf, 0x3f7ffffc, 0xcda9d864, 0x7cb739f2) /* 0.999999762, -356191360: 7.61092477e+36 */
CASE_F_FF(powf, 0x3f8001f0, 0xc98b9916, 0x0eaefb0e) /* 1.00005913, -1143586.75: 4.31360686e-30 */
CASE_F_FF(powf, 0x3f7fffed, 0xcbf4dcb3, 0x59ad50e4) /* 0.999998868, -32094566: 6.09801389e+15 */
CASE_F_FF(powf, 0x3f800003, 0x4d0cd1cc, 0x65917f34) /* 1.00000036, 147659968: 8.58862029e+22 */
CASE_F_FF(powf, 0x3f8015ed, 0xc78aa324, 0x1d352459) /* 1.00066912, -70982.2812: 2.39739418e-21 */
CASE_F_FF(powf, 0x3f7fffb8, 0xcb367489, 0x6482f1f4) /* 0.999995708, -11957385: 1.93240903e+22 */
CASE_F_FF(powf, 0x3f80000d, 0x4c3fc34f, 0x77a7de06) /* 1.00000155, 50269500: 6.80950583e+33 */
CASE_F_FF(powf, 0x3f800002, 0x4d690a28, 0x6984a1cb) /* 1.00000024, 244359808: 2.00427817e+25 */
CASE_F_FF(powf, 0x3f7fffc6, 0x4ba490e3, 0x09ab33bb) /* 0.999996543, 21569990: 4.12153997e-33 */
CASE_F_FF(powf, 0x3f7ffded, 0xca2c2fea, 0x7f800000) /* 0.99996835, -2821114.5: inf */
CASE_F_FF(powf, 0x3f7feb61, 0xc7e90bd7, 0x5a905ae6) /* 0.999685347, -119319.68: 2.03161703e+16 */
CASE_F_FF(powf, 0x3f7ffffe, 0xce2822bb, 0x7c1be033) /* 0.999999881, -705212096: 3.23741325e+36 */
CASE_F_FF(powf, 0x3f800004, 0x4bd348cd, 0x49049f47) /* 1.00000048, 27693466: 543220.438 */
CASE_F_FF(powf, 0x3f7fffa7, 0x4b2a086e, 0x14d281e4) /* 0.999994695, 11143278: 2.1255814e-26 */
CASE_F_FF(powf, 0x3f800001, 0x4d176255, 0x4d1d99f4) /* 1.00000012, 158737744: 165257024 */
CASE_F_FF(powf, 0xda07492e, 0xc0000000, 0x0a652b29) /* -9.51989594e+15, -2: 1.10340665e-32 */
CASE_F_FF(powf, 0xc65a980d, 0x40a00000, 0xe1e869c8) /* -13990.0127, 5: -5.35908371e+20 */
CASE_F_FF(powf, 0xc8947c27, 0xc0800000, 0x1b0d5e1b) /* -304097.219, -4: 1.16936538e-22 */
CASE_F_FF(powf, 0xbf432efd, 0xc3610000, 0xeb8414c4) /* -0.762435734, -225: -3.19352542e+26 */
CASE_F_FF(powf, 0xe0c6b7e5, 0xbf800000, 0x9e24e58f) /* -1.14553323e+20, -1: -8.72955931e-21 */
CASE_F_FF(powf, 0xd3ba8df6, 0x3f800000, 0xd3ba8df6) /* -1.60249125e+12, 1: -1.60249125e+12 */
CASE_F_FF(powf, 0xc9ae7490, 0x40c00000, 0x7ccd1d35) /* -1429138, 6: 8.52010596e+36 */
CASE_F_FF(powf, 0xcea347e7, 0x40400000, 0xed04d92a) /* -1.3696992e+09, 3: -2.56965978e+27 */
CASE_F_FF(powf, 0xc4e0b005, 0xc0e00000, 0x999f844a) /* -1797.50061, -7: -1.64936458e-23 */
CASE_F_FF(powf, 0xc8167bd4, 0xc0400000, 0xa59d8b3a) /* -154095.312, -3: -2.73295022e-16 */
CASE_F_FF(powf, 0xb1e44152, 0x40400000, 0x96b575dd) /* -6.6430994e-09, 3: -2.93165093e-25 */
CASE_F_FF(powf, 0xf9cf3af8, 0xbf800000, 0x851e1fa2) /* -1.34500185e+35, -1: -7.43493433e-36 */
CASE_F_FF(powf, 0xa9c97a5b, 0x00000000, 0x3f800000) /* -8.94741841e-14, 0: 1 */
CASE_F_FF(powf, 0x9fbb1a0a, 0xbf800000, 0xdf2f227b) /* -7.92406586e-20, -1: -1.26197843e+19 */
CASE_F_FF(powf, 0xacc7feb4, 0xc0400000, 0xf7863a59) /* -5.6841979e-12, -3: -5.44493133e+33 */
CASE_F_FF(powf, 0xa1028635, 0x40000000, 0x02851928) /* -4.42233348e-19, 2: 1.95570326e-37 */
CASE_F_FF(powf, 0xae46a737, 0x40400000, 0x8bef3dd8) /* -4.51685044e-11, 3: -9.21525035e-32 */
CASE_F_FF(powf, 0xc77e08d5, 0x40400000, 0xd77a260e) /* -65032.832, 3: -2.75041351e+14 */
CASE_F_FF(powf, 0xbae2a8fa, 0xc1200000, 0x6d582fde) /* -0.00172927906, -10: 4.18166438e+27 */
CASE_F_FF(powf, 0xaece5718, 0x40000000, 0x1e265048) /* -9.38326639e-11, 2: 8.8045686e-21 */
CASE_F_FF(powf, 0xe84a0715, 0x00000000, 0x3f800000) /* -3.81619468e+24, 0: 1 */
CASE_F_FF(powf, 0xf6c41576, 0x00000000, 0x3f800000) /* -1.9885263e+33, 0: 1 */
CASE_F_FF(powf, 0xb47400c1, 0xc0400000, 0xe093d2eb) /* -2.27245451e-07, -3: -8.52146756e+19 */
CASE_F_FF(powf, 0xb7546a5a, 0x41200000, 0x00000000) /* -1.26609466e-05, 10: 0 */
CASE_F_FF(powf, 0x1894bf02, 0xbfd2a2ae, 0x7f7fe39f) /* 3.84499719e-24, -1.64558959: 3.40135015e+38 */
CASE_F_FF(powf, 0x523de33d, 0xc056a53d, 0x007ffa60) /* 2.03890311e+11, -3.35383534: 1.17529256e-38 */
CASE_F_FF(powf, 0x39b27cba, 0xc131c5c6, 0x7f7ff82b) /* 0.000340437342, -11.1107845: 3.40241701e+38 */
CASE_F_FF(powf, 0x0e1077e2, 0x3fa33283, 0x007ff93e) /* 1.78070918e-30, 1.274979: 1.17525193e-38 */
CASE_F_FF(powf, 0x6151bd6c, 0xbfee2eb6, 0x00800e30) /* 2.41813675e+20, -1.8608005: 1.1760033e-38 */
CASE_F_FF(powf, 0x434b00f4, 0xc19b8134, 0x00000001) /* 203.003723, -19.4380875: 1.40129846e-45 */
CASE_F_FF(powf, 0x60058b7e, 0x3ffbd38f, 0x7f800000) /* 3.84916943e+19, 1.96739376: inf */
CASE_F_FF(powf, 0x45cdf382, 0xc11ee9d3, 0x007fff8f) /* 6590.43848, -9.93208599: 1.17547852e-38 */
CASE_F_FF(powf, 0x7015f71f, 0xbfc57941, 0x00000000) /* 1.8564807e+29, -1.54276288: 0 */
CASE_F_FF(powf, 0x02919c33, 0x3f9d9e14, 0x00000000) /* 2.13954891e-37, 1.23138666: 0 */
CASE_F_FF(powf, 0x56cb07b5, 0xc04db80d, 0x00000001) /* 1.11616981e+14, -3.21435857: 1.40129846e-45 */
CASE_F_FF(powf, 0x4fba7d0b, 0xc077cb42, 0x0080137d) /* 6.25751398e+09, -3.87178087: 1.17619346e-38 */
CASE_F_FF(powf, 0x07c7da61, 0x3fac6ae2, 0x00000001) /* 3.00705437e-34, 1.3470118: 1.40129846e-45 */
CASE_F_FF(powf, 0x0ce76f3c, 0x3fbdd364, 0x00000000) /* 3.56581321e-31, 1.48301363: 0 */
CASE_F_FF(powf, 0x03525acd, 0x3f861562, 0x007ffdec) /* 6.18176876e-37, 1.04752755: 1.1754198e-38 */
CASE_F_FF(powf, 0x0dc72c67, 0x3fbff173, 0x00000001) /* 1.22750114e-30, 1.49955595: 1.40129846e-45 */
CASE_F_FF(powf, 0x755da10d, 0xbfb21ec9, 0x00000001) /* 2.80948267e+32, -1.39156449: 1.40129846e-45 */
CASE_F_FF(powf, 0x713e79a3, 0xbfa1f84b, 0x00801148) /* 9.43187226e+29, -1.2653898: 1.17611429e-38 */
CASE_F_FF(powf, 0x0b384a34, 0x3f9a5f71, 0x0080050b) /* 3.54929352e-32, 1.20603764: 1.17567526e-38 */
CASE_F_FF(powf, 0x6c78f967, 0x3fb61fd5, 0x7f7fd51e) /* 1.20396549e+27, 1.42284644: 3.40059707e+38 */
CASE_F_FF(powf, 0x2c5cb5c4, 0x40798b0b, 0x00000001) /* 3.13647806e-12, 3.89911151: 1.40129846e-45 */
CASE_F_FF(powf, 0x4fe552bb, 0xc0922840, 0x00000001) /* 7.69480858e+09, -4.56741333: 1.40129846e-45 */
CASE_F_FF(powf, 0x2301733b, 0xc00fc284, 0x7f7fed50) /* 7.01750501e-18, -2.24624729: 3.40185336e+38 */
CASE_F_FF(powf, 0x3d2431a9, 0x41d93550, 0x007fea81) /* 0.0400864221, 27.1510315: 1.17472322e-38 */
CASE_F_FF(powf, 0x3fa60000, 0x41f00000, 0x451857e7) /* 1.296875, 30: 2437.4939 */
CASE_F_FF(powf, 0x3f300000, 0xc1f80000, 0x47d868d3) /* 0.6875, -31: 110801.648 */
CASE_F_FF(powf, 0xbf4d1000, 0x42000000, 0x3a5861c5) /* -0.801025391, 32: 0.000825431489 */
CASE_F_FF(powf, 0x45f80000, 0xc0c00000, 0x189adc33) /* 7936, -6: 4.00304114e-24 */
CASE_F_FF(powf, 0xd46f2000, 0xc0000000, 0x1592b40d) /* -4.10813622e+12, -2: 5.92530004e-26 */
CASE_F_FF(powf, 0x405b0000, 0x41500000, 0x4b06925e) /* 3.421875, 13: 8819294 */
CASE_F_FF(powf, 0xbfe00000, 0x41400000, 0x444e4052) /* -1.75, 12: 825.005005 */
CASE_F_FF(powf, 0x40320000, 0x41c80000, 0x51edc172) /* 2.78125, 25: 1.2764409e+11 */
CASE_F_FF(powf, 0xbb200000, 0xc1100000, 0xe689705f) /* -0.00244140625, -9: -3.24518544e+23 */
CASE_F_FF(powf, 0x3c740000, 0xc1800000, 0x7009f81f) /* 0.0148925781, -16: 1.70797625e+29 */
CASE_F_FF(powf, 0x3e760000, 0xc1c80000, 0x592d4d18) /* 0.240234375, -25: 3.04874603e+15 */
CASE_F_FF(powf, 0x41700000, 0xc1f80000, 0x02ec9d2e) /* 15, -31: 3.47673001e-37 */
CASE_F_FF(powf, 0x46e00000, 0xc0400000, 0x293f112b) /* 28672, -3: 4.24254104e-14 */
CASE_F_FF(powf, 0x410a8000, 0x41800000, 0x5861f3cc) /* 8.65625, 16: 9.93748863e+14 */
CASE_F_FF(powf, 0x408f8000, 0xc1c80000, 0x246b21c8) /* 4.484375, -25: 5.09861159e-17 */
CASE_F_FF(powf, 0xc1040000, 0x41c00000, 0x6405f104) /* -8.25, 24: 9.88313587e+21 */
CASE_F_FF(powf, 0x419d0000, 0x41c00000, 0x73067288) /* 19.625, 24: 1.06520195e+31 */
CASE_F_FF(powf, 0xbc600000, 0x41880000, 0x8ad39383) /* -0.013671875, 17: -2.03740487e-32 */
CASE_F_FF(powf, 0x42788000, 0xc1b00000, 0x0003d8d9) /* 62.125, -22: 3.5329677e-40 */
CASE_F_FF(powf, 0x42f40000, 0xc1900000, 0x0117dfa9) /* 122, -18: 2.78947881e-38 */
CASE_F_FF(powf, 0x41480000, 0xc1f80000, 0x0703a3ef) /* 12.5, -31: 9.90352039e-35 */
CASE_F_FF(powf, 0xba250000, 0x40c00000, 0x1f92d2aa) /* -0.000629425049, 6: 6.21819196e-20 */
CASE_F_FF(powf, 0x3b480000, 0x40e00000, 0x2235e621) /* 0.00305175781, 7: 2.46519034e-18 */
CASE_F_FF(powf, 0xcbb74000, 0x40400000, 0xe43bcb4c) /* -24018944, 3: -1.38567609e+22 */
CASE_F_FF(powf, 0x4e25fcb9, 0xbf000000, 0x381ef636) /* 696200768, -0.5: 3.78994373e-05 */
CASE_F_FF(powf, 0x7fa00000, 0xffc00000, 0x7fc00000) /* nan, -nan: nan */
CASE_F_FF(powf, 0x40000000, 0x3fc00000, 0x403504f3) /* 2, 1.5: 2.82842708 */
CASE_F_FF(powf, 0x3f7fffff, 0xcec422fa, 0x7f800000) /* 0.99999994, -1.64531328e+09: inf */
CASE_F_FF(powf, 0x3f000000, 0x80000001, 0x3f800000) /* 0.5, -1.40129846e-45: 1 */
CASE_F_FF(powf, 0xa5681ecd, 0xff800000, 0x7f800000) /* -2.0133228e-16, -inf: inf */
CASE_F_FF(powf, 0xa74e4573, 0xcb800001, 0x7f800000) /* -2.86258914e-15, -16777218: inf */
CASE_F_FF(powf, 0x13be2b9b, 0x4b800001, 0x00000000) /* 4.80057413e-27, 16777218: 0 */
CASE_F_FF(powf, 0xbf800000, 0x3e800000, 0x7fc00000) /* -1, 0.25: nan */
CASE_F_FF(powf, 0x3e800000, 0x7fa00000, 0x7fc00000) /* 0.25, nan: nan */
CASE_F_FF(powf, 0xc0400000, 0x3f7fffff, 0x7fc00000) /* -3, 0.99999994: nan */
CASE_F_FF(powf, 0x5261bf55, 0x4b800001, 0x7f800000) /* 2.42394415e+11, 16777218: inf */
CASE_F_FF(powf, 0xff800000, 0xcc891877, 0x00000000) /* -inf, -71877560: 0 */
CASE_F_FF(powf, 0x7fa00000, 0x40400000, 0x7fc00000) /* nan, 3: nan */
CASE_F_FF(powf, 0xbf800000, 0x8d88da47, 0x7fc00000) /* -1, -8.43419548e-31: nan */
CASE_F_FF(powf, 0x80000001, 0x40400000, 0x80000000) /* -1.40129846e-45, 3: -0 */
CASE_F_FF(powf, 0x00000001, 0x00000000, 0x3f800000) /* 1.40129846e-45, 0: 1 */
CASE_F_FF(powf, 0x3e800000, 0xbf800001, 0x40800001) /* 0.25, -1.00000012: 4.00000048 */
CASE_F_FF(powf, 0x4de42bd3, 0xc0400000, 0x1434c75e) /* 478509664, -3: 9.12699587e-27 */
CASE_F_FF(powf, 0x00800000, 0x3f800001, 0x007fffa9) /* 1.17549435e-38, 1.00000012: 1.17548216e-38 */
CASE_F_FF(powf, 0x3962491b, 0x3f800001, 0x3962490c) /* 0.000215802735, 1.00000012: 0.000215802516 */
CASE_F_FF(powf, 0x3fc00000, 0xcb6ac1fe, 0x00000000) /* 1.5, -15385086: 0 */
CASE_F_FF(powf, 0xac557fe1, 0x00000000, 0x3f800000) /* -3.03401076e-12, 0: 1 */
CASE_F_FF(powf, 0x40000000, 0x00000001, 0x3f800000) /* 2, 1.40129846e-45: 1 */
CASE_F_FF(powf, 0xca22db4f, 0xbf400000, 0x7fc00000) /* -2668243.75, -0.75: nan */
CASE_F_FF(powf, 0x0956e545, 0x40000000, 0x00000000) /* 2.5867115e-33, 2: 0 */
CASE_F_FF(powf, 0xe00f77a6, 0x3fc00000, 0x7fc00000) /* -4.1351656e+19, 1.5: nan */
CASE_F_FF(powf, 0x1caf714b, 0x3eaaaaab, 0x33e1b411) /* 1.16098141e-21, 0.333333343: 1.05101329e-07 */
CASE_F_FF(powf, 0xe408c7e3, 0xbf400000, 0x7fc00000) /* -1.00926422e+22, -0.75: nan */
CASE_F_FF(powf, 0x729cd7c5, 0x3f000000, 0x590db07c) /* 6.21318539e+30, 0.5: 2.49262615e+15 */
CASE_F_FF(powf, 0x4f66ec8c, 0xbf800000, 0x2f8de645) /* 3.87426202e+09, -1: 2.58113669e-10 */
CASE_F_FF(powf, 0x838fccc6, 0x3fc00000, 0x7fc00000) /* -8.45179828e-37, 1.5: nan */
CASE_F_FF(powf, 0x6e040e8f, 0x3eaaaaab, 0x4f01569d) /* 1.02174054e+28, 0.333333343: 2.16993715e+09 */
CASE_F_FF(powf, 0x4fa49cd8, 0x3e800000, 0x43884f01) /* 5.52348467e+09, 0.25: 272.617218 */
CASE_F_FF(powf, 0xd8613f05, 0x3fc00000, 0x7fc00000) /* -9.90643132e+14, 1.5: nan */
CASE_F_FF(powf, 0x1466fb0f, 0xbf000000, 0x5506c10f) /* 1.16615451e-26, -0.5: 9.26023365e+12 */
CASE_F_FF(powf, 0x61397bb1, 0xbf000000, 0x2e96602f) /* 2.13847535e+20, -0.5: 6.8382959e-11 */
CASE_F_FF(powf, 0xe2be21bb, 0xbf800000, 0x9c2c57f9) /* -1.75365596e+21, -1: -5.70237281e-22 */
CASE_F_FF(powf, 0xa4867703, 0x3fc00000, 0x7fc00000) /* -5.83148501e-17, 1.5: nan */
CASE_F_FF(powf, 0x1727e0cb, 0x41200000, 0x00000000) /* 5.42443389e-25, 10: 0 */
CASE_F_FF(powf, 0xe44c57eb, 0x3e800000, 0x7fc00000) /* -1.50778838e+22, 0.25: nan */
CASE_F_FF(powf, 0x8189d711, 0xc0000000, 0x7f800000) /* -5.06344571e-38, -2: inf */
CASE_F_FF(powf, 0xd3996b2c, 0xc0000000, 0x173232c6) /* -1.31785608e+12, -2: 5.75789871e-25 */
CASE_F_FF(powf, 0x2ed67888, 0x40400000, 0x0d9687d4) /* 9.75300396e-11, 3: 9.27716316e-31 */
CASE_F_FF(powf, 0xd3aed988, 0x40400000, 0xfc23225a) /* -1.50194776e+12, 3: -3.38816448e+36 */
CASE_F_FF(powf, 0xb18bc323, 0x3fc00000, 0x7fc00000) /* -4.06761691e-09, 1.5: nan */
CASE_F_FF(powf, 0x5db1e1a3, 0xbf000000, 0x305928f1) /* 1.60221315e+18, -0.5: 7.90023214e-10 */
CASE_F_FF(powf, 0xad363883, 0x41200000, 0x00000000) /* -1.03580504e-11, 10: 0 */
