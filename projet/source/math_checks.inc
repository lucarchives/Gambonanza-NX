/* Generated tests for the pinned APK's Unity import slots. */
static int check_math(FILE *log) {
    unsigned passed = 0;
    {
        float (*fn)(float);
        uint8_t *slot = address(&images[1], 0x1532098, sizeof(fn));
        if (!slot) return 7;
        memcpy(&fn, slot, sizeof(fn));
        if (fn != &sqrtf) return 8;
        fputs("MATH_ENTER sqrtf\n", log);
        fflush(log);
        float (*volatile call)(float) = fn;
        double result = call(81);
        int ok = fabs(result - 9) <= 0.000001;
        fprintf(log, "MATH_RESULT sqrtf got=%.9g expected=9 ok=%d\n", result, ok);
        if (!ok) return 9;
        ++passed;
    }
    {
        float (*fn)(float);
        uint8_t *slot = address(&images[1], 0x1531828, sizeof(fn));
        if (!slot) return 7;
        memcpy(&fn, slot, sizeof(fn));
        if (fn != &cosf) return 8;
        fputs("MATH_ENTER cosf\n", log);
        fflush(log);
        float (*volatile call)(float) = fn;
        double result = call(0);
        int ok = fabs(result - 1) <= 0.000001;
        fprintf(log, "MATH_RESULT cosf got=%.9g expected=1 ok=%d\n", result, ok);
        if (!ok) return 9;
        ++passed;
    }
    {
        float (*fn)(float);
        uint8_t *slot = address(&images[1], 0x15317e8, sizeof(fn));
        if (!slot) return 7;
        memcpy(&fn, slot, sizeof(fn));
        if (fn != &sinf) return 8;
        fputs("MATH_ENTER sinf\n", log);
        fflush(log);
        float (*volatile call)(float) = fn;
        double result = call(0);
        int ok = fabs(result - 0) <= 0.000001;
        fprintf(log, "MATH_RESULT sinf got=%.9g expected=0 ok=%d\n", result, ok);
        if (!ok) return 9;
        ++passed;
    }
    {
        float (*fn)(float, float);
        uint8_t *slot = address(&images[1], 0x15317a0, sizeof(fn));
        if (!slot) return 7;
        memcpy(&fn, slot, sizeof(fn));
        if (fn != &powf) return 8;
        fputs("MATH_ENTER powf\n", log);
        fflush(log);
        float (*volatile call)(float, float) = fn;
        double result = call(2, 5);
        int ok = fabs(result - 32) <= 0.000001;
        fprintf(log, "MATH_RESULT powf got=%.9g expected=32 ok=%d\n", result, ok);
        if (!ok) return 9;
        ++passed;
    }
    {
        double (*fn)(double);
        uint8_t *slot = address(&images[1], 0x1531e28, sizeof(fn));
        if (!slot) return 7;
        memcpy(&fn, slot, sizeof(fn));
        if (fn != &cos) return 8;
        fputs("MATH_ENTER cos\n", log);
        fflush(log);
        double (*volatile call)(double) = fn;
        double result = call(0);
        int ok = fabs(result - 1) <= 0.000001;
        fprintf(log, "MATH_RESULT cos got=%.9g expected=1 ok=%d\n", result, ok);
        if (!ok) return 9;
        ++passed;
    }
    {
        double (*fn)(double, double);
        uint8_t *slot = address(&images[1], 0x1531e30, sizeof(fn));
        if (!slot) return 7;
        memcpy(&fn, slot, sizeof(fn));
        if (fn != &pow) return 8;
        fputs("MATH_ENTER pow\n", log);
        fflush(log);
        double (*volatile call)(double, double) = fn;
        double result = call(3, 3);
        int ok = fabs(result - 27) <= 0.000001;
        fprintf(log, "MATH_RESULT pow got=%.9g expected=27 ok=%d\n", result, ok);
        if (!ok) return 9;
        ++passed;
    }
    {
        double (*fn)(double);
        uint8_t *slot = address(&images[1], 0x1531e38, sizeof(fn));
        if (!slot) return 7;
        memcpy(&fn, slot, sizeof(fn));
        if (fn != &exp2) return 8;
        fputs("MATH_ENTER exp2\n", log);
        fflush(log);
        double (*volatile call)(double) = fn;
        double result = call(5);
        int ok = fabs(result - 32) <= 0.000001;
        fprintf(log, "MATH_RESULT exp2 got=%.9g expected=32 ok=%d\n", result, ok);
        if (!ok) return 9;
        ++passed;
    }
    {
        float (*fn)(float);
        uint8_t *slot = address(&images[1], 0x1531848, sizeof(fn));
        if (!slot) return 7;
        memcpy(&fn, slot, sizeof(fn));
        if (fn != &log2f) return 8;
        fputs("MATH_ENTER log2f\n", log);
        fflush(log);
        float (*volatile call)(float) = fn;
        double result = call(8);
        int ok = fabs(result - 3) <= 0.000001;
        fprintf(log, "MATH_RESULT log2f got=%.9g expected=3 ok=%d\n", result, ok);
        if (!ok) return 9;
        ++passed;
    }
    fprintf(log, "MATH_TEST_COMPLETE passed=%u\n", passed);
    return 0;
}
