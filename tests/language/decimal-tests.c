#include "language/decimal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

static void check(const char *left, const char *right, const char *expected) {
    char error[128] = {0};
    char *actual = zsharp_decimal_remainder(left, right, error, sizeof(error));
    if (expected ? !actual || strcmp(actual, expected) != 0
                 : actual || strcmp(error, "cannot divide by zero") != 0) {
        fprintf(stderr, "%s %% %s: expected %s, got %s\n", left, right,
                expected ? expected : "cannot divide by zero", actual ? actual : error);
        failures++;
    }
    free(actual);
}

static void check_sum_and_order(const char *left, const char *right,
                                const char *expected, int order) {
    char error[128] = {0};
    char *sum = zsharp_decimal_add(left, right, error, sizeof(error));
    if (!sum || strcmp(sum, expected) != 0 ||
        zsharp_decimal_compare(left, right) != order ||
        zsharp_decimal_compare(right, left) != -order) {
        fprintf(stderr, "addition or comparison failed for %s and %s (sum %s)\n",
                left, right, sum ? sum : error);
        failures++;
    }
    free(sum);
}

int main(void) {
    check_sum_and_order("0", "0", "0", 0);
    check_sum_and_order("9", "10", "19", -1);
    check_sum_and_order("18446744073709551615", "1", "18446744073709551616", 1);
    check_sum_and_order("007", "7", "14", 0);
    check_sum_and_order("-0", "0.000", "0", 0);
    check_sum_and_order("90.25", "-0.25", "90", 1);
    check_sum_and_order("-1", "12", "11", -1);
    check("0", "7", "0");
    check("17", "-5", "2");
    check("-17", "5", "-2");
    check("-17", "-5", "-2");
    check("-15", "-5", "0");
    check("-1", "1", "0");
    check("5", "0", NULL);
    check("5", "0.0", NULL);
    check("123456789", "97", "39");
    check("1234567890", "97", "2");
    check("123456789012345678", "97", "68");
    check("1234567890123456789", "1000003", "897499");
    check("-4294967294999999999", "-4294967295", "-4294967294");
    check("18446744073709551616", "4294967295", "1");

    /* Larger divisors and fractional operands still use arbitrary precision. */
    check("12345678901234567890", "4294967296", "3944680146");
    check("1000000000000000000001", "1000000000000000000000", "1");
    check("-123.75", "1.5", "-0.75");
    check("7.125", "2", "1.125");
    check("11", "-2.5", "1");

    char nines[1025];
    memset(nines, '9', sizeof(nines) - 1);
    nines[sizeof(nines) - 1] = '\0';
    check(nines, "4294967295", "850670514");
    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
