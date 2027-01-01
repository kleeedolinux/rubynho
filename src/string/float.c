#include "str.h"
#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

/* Find the shortest decimal that reads back as x. A decimal representable
 * with n digits is also representable with n+1, so use a binary search. */
static bool shortest(double x, char *digits, int *exponent) {
    int binary_exp;
    bool power_of_two = frexp(x, &binary_exp) == 0.5;
    int low = 0, high = DBL_DECIMAL_DIG - 1;
    bool found = false;
    while (low <= high) {
        int places = (low + high) / 2;
        char raw[DBL_DECIMAL_DIG + 32];
        int n = snprintf(raw, sizeof raw, "%.*e", places, x);
        if (n <= 0 || (size_t)n >= sizeof raw) return false;
        char *e = strrchr(raw, 'e');
        if (!e || e - raw < places + 1) return false;
        double check = strtod(raw, NULL);
        /* At powers of two, the interval above x can be twice as wide
         * as the one below it. Also try the next decimal in that case. */
        if (check < x && power_of_two) {
            char *p = e;
            while (p > e - places && p[-1] == '9') *--p = '0';
            if (p == e - places) p = raw + 1;
            if (p[-1] < '9') {
                ++p[-1];
                check = strtod(raw, NULL);
            }
        }
        if (check != x) {
            low = places + 1;
            continue;
        }
        /* Ignore the locale-specific decimal separator. */
        digits[0] = raw[0];
        memcpy(digits + 1, e - places, (size_t)places);
        digits[places + 1] = '\0';
        *exponent = (int)strtol(e + 1, NULL, 10);
        found = true;
        high = places - 1;
    }
    return found;
}

String *rn_float_string(rn_State *L, double d) {
    if (isnan(d)) return rn_string(L, "NaN", 3);
    if (isinf(d)) return signbit(d) ? rn_string(L, "-Infinity", 9)
                                   : rn_string(L, "Infinity", 8);
    char buf[DBL_DECIMAL_DIG + 32];
    int n;
    if (fabs(d) < 1e15 && trunc(d) == d) {
        n = snprintf(buf, sizeof buf, "%.0f.0", d);
    } else {
        char digits[DBL_DECIMAL_DIG + 1];
        int exp;
        if (!shortest(fabs(d), digits, &exp)) goto error;
        const char *sign = signbit(d) ? "-" : "";
        if (exp < -4 || exp + 1 >= (int)strlen(digits)) {
            n = snprintf(buf, sizeof buf, "%s%c.%se%+03d", sign, digits[0],
                         digits[1] ? digits + 1 : "0", exp);
        } else if (exp < 0) {
            n = snprintf(buf, sizeof buf, "%s0.%.*s%s", sign, -exp - 1, "000", digits);
        } else {
            n = snprintf(buf, sizeof buf, "%s%.*s.%s", sign, exp + 1, digits, digits + exp + 1);
        }
    }
    if (n >= 0 && (size_t)n < sizeof buf) return rn_string(L, buf, (size_t)n);
error:
    rn_fail(L, RN_RUNTIME, "could not format Float");
    return NULL;
}
