#include <stdarg.h>

int c_sum_var(int count, ...) {
    va_list ap;
    va_start(ap, count);
    int total = 0;
    for (int i = 0; i < count; ++i) {
        total += va_arg(ap, int);
    }
    va_end(ap);
    return total;
}

int c_sum_mixed(int a, ...) {
    va_list ap;
    va_start(ap, a);
    double d = va_arg(ap, double);
    int b = va_arg(ap, int);
    int c = va_arg(ap, int);
    int e = va_arg(ap, int);
    va_end(ap);
    return a + (int)d + b + c + e;
}
