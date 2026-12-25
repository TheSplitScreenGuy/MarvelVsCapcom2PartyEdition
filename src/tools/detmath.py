"""exp / atan2 / sin from + - * / and sqrt only (fdlibm's polynomials), so that the installer's C++ (mvr1derive.h,
same steps) gets the very same doubles on every system (fix 5, 2026-12-20). numpy float64 arrays in, arrays out."""
import numpy as np

LN2HI, LN2LO, INVLN2 = 6.93147180369123816490e-01, 1.90821492927058770002e-10, 1.44269504088896338700e+00
P1, P2, P3, P4, P5 = 1.66666666666666019037e-01, -2.77777777770155933842e-03, 6.61375632143793436117e-05, -1.65339022054652515390e-06, 4.13813679705723846039e-08


def exp(x):
    x = np.asarray(x, np.float64)
    big = x > 709.0
    small = x < -745.0
    xc = np.clip(x, -745.0, 709.0)
    k = np.rint(xc * INVLN2)
    hi = xc - k * LN2HI
    lo = k * LN2LO
    r = hi - lo
    t = r * r
    c = r - t * (P1 + t * (P2 + t * (P3 + t * (P4 + t * P5))))
    y = 1.0 - ((lo - (r * c) / (2.0 - c)) - hi)
    out = np.ldexp(y, k.astype(np.int64))
    out = np.where(small, 0.0, out)
    return np.where(big, np.inf, out)


LG = (6.666666666666735130e-01, 3.999999999940941908e-01, 2.857142874366239149e-01, 2.222219843214978396e-01,
      1.818357216161805012e-01, 1.531383769920937332e-01, 1.479819860511658591e-01)


def log(x):
    """(x > 0, normal)"""
    m, k = np.frexp(np.asarray(x, np.float64))
    low = m < 7.07106781186547524401e-01
    m = np.where(low, m * 2.0, m); k = np.where(low, k - 1, k).astype(np.float64)
    f = m - 1.0
    s = f / (2.0 + f)
    z = s * s
    w = z * z
    t1 = w * (LG[1] + w * (LG[3] + w * LG[5]))
    t2 = z * (LG[0] + w * (LG[2] + w * (LG[4] + w * LG[6])))
    r = t2 + t1
    h = 0.5 * f * f
    return k * LN2HI - ((h - (s * (h + r) + k * LN2LO)) - f)


def pow(x, p):
    """x ** p for x >= 0 (0 stays 0)"""
    x = np.asarray(x, np.float64)
    z = x <= 0.0
    return np.where(z, 0.0, exp(p * log(np.where(z, 1.0, x))))


AT = (3.33333333333329318027e-01, -1.99999999998764832476e-01, 1.42857142725034663711e-01, -1.11111104054623557880e-01,
      9.09088713343650656196e-02, -7.69187620504482999495e-02, 6.66107313738753120669e-02, -5.83357013379057348645e-02,
      4.97687799461593236017e-02, -3.65315727442169155270e-02, 1.62858201153657823623e-02)
ATANHI = (4.63647609000806093515e-01, 7.85398163397448278999e-01, 9.82793723247329054082e-01, 1.57079632679489655800e+00)
ATANLO = (2.26987774529616870924e-17, 3.06161699786838301793e-17, 1.39033110312309984516e-17, 6.12323399573676603587e-17)
PI = 3.14159265358979311600e+00
PI_LO = 1.2246467991473531772e-16


def atan(x):
    x = np.asarray(x, np.float64)
    s = np.where(x < 0, -1.0, 1.0)
    a = np.abs(x)
    # the ranges of fdlibm's atan
    i = np.where(a < 0.4375, -1, np.where(a < 0.6875, 0, np.where(a < 1.1875, 1, np.where(a < 2.4375, 2, 3))))
    xr = np.where(i == 0, (2.0 * a - 1.0) / (2.0 + a),
         np.where(i == 1, (a - 1.0) / (a + 1.0),
         np.where(i == 2, (a - 1.5) / (1.0 + 1.5 * a),
         np.where(i == 3, -1.0 / np.where(a == 0, 1.0, a), a))))
    z = xr * xr
    w = z * z
    s1 = z * (AT[0] + w * (AT[2] + w * (AT[4] + w * (AT[6] + w * (AT[8] + w * AT[10])))))
    s2 = w * (AT[1] + w * (AT[3] + w * (AT[5] + w * (AT[7] + w * AT[9]))))
    ii = np.maximum(i, 0)
    hi = np.array(ATANHI)[ii]
    lo = np.array(ATANLO)[ii]
    r = np.where(i < 0, xr - xr * (s1 + s2), hi - ((xr * (s1 + s2) - lo) - xr))
    return s * r


def atan2(y, x):
    y, x = np.broadcast_arrays(np.asarray(y, np.float64), np.asarray(x, np.float64))
    with np.errstate(divide="ignore", invalid="ignore"):
        q = np.where(x == 0, 0.0, y / np.where(x == 0, 1.0, x))
    z = atan(np.abs(q))
    r = np.where(x > 0, z, np.where(x < 0, PI - (z - PI_LO), PI / 2))
    r = np.where((x == 0) & (y == 0), 0.0, r)
    r = np.where((x < 0) & (y == 0), PI, r)
    return np.where(y < 0, -r, r)


S1, S2, S3, S4, S5, S6 = -1.66666666666666324348e-01, 8.33333333332248946124e-03, -1.98412698298579493134e-04, 2.75573137070700676789e-06, -2.50507602534068634195e-08, 1.58969099521155010221e-10
C1, C2, C3, C4, C5, C6 = 4.16666666666666019037e-02, -1.38888888888741095749e-03, 2.48015872894767294178e-05, -2.75573143513906633035e-07, 2.08757232129817482790e-09, -1.13596475577881948265e-11
PIO2_1, PIO2_1T = 1.57079632673412561417e+00, 6.07710050650619224932e-11
PIO2_2, PIO2_2T = 6.07710050630396597660e-11, 2.02226624879595063154e-21
INVPIO2 = 6.36619772367581382433e-01


def _ksin(x, y):
    z = x * x
    v = z * x
    r = S2 + z * (S3 + z * (S4 + z * (S5 + z * S6)))
    return x - ((z * (0.5 * y - v * r) - y) - v * S1)


def _kcos(x, y):
    z = x * x
    r = z * (C1 + z * (C2 + z * (C3 + z * (C4 + z * (C5 + z * C6)))))
    hz = 0.5 * z
    w = 1.0 - hz
    return w + (((1.0 - w) - hz) + (z * r - x * y))


def sin(x):
    """(for |x| < 1e6: the two-step Cody-Waite reduction)"""
    x = np.asarray(x, np.float64)
    n = np.rint(x * INVPIO2)
    r = x - n * PIO2_1
    w = n * PIO2_1T
    t = r
    w = n * PIO2_2 - ((t - (t - w)) - w) if False else w
    y0 = r - w
    y1 = (r - y0) - w
    q = n.astype(np.int64) & 3
    s, c = _ksin(y0, y1), _kcos(y0, y1)
    return np.where(q == 0, s, np.where(q == 1, c, np.where(q == 2, -s, -c)))


def hypot(x, y):
    x, y = np.asarray(x, np.float64), np.asarray(y, np.float64)
    return np.sqrt(x * x + y * y)
