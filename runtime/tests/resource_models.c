/* Instruction selection experiment only. The three kernels consume the same
 * already typed, trusted operations. No driver, transport or image validation. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <time.h>

enum { END, LOAD, STORE, OR, ANDN, TON, ADD, GT, SKIP_FALSE };
enum { START, STOP, HOLD, OUT, DELAY, X, Y, LIMIT, RESULT, TEMP };
typedef struct { int32_t slot[TEMP]; uint32_t start; int active; } Process;

static int32_t timer(Process *s, int32_t in, uint32_t now)
{
    if (!in) s->active = 0;
    else if (!s->active) {
        s->start = now;
        s->active = 1;
    }
    return in && now - s->start >= 20;
}

/* a = load(src), a = a op src, store(dst). */
static void accumulator(Process *s, const uint8_t *p, uint32_t now)
{
    int32_t a = 0;
    for (;;) {
        switch (*p++) {
        case END: return;
        case LOAD: a = s->slot[*p++]; break;
        case STORE: s->slot[*p++] = a; break;
        case OR: a |= s->slot[*p++]; break;
        case ANDN: a &= !s->slot[*p++]; break;
        case TON: a = timer(s, a, now); break;
        case ADD: a += s->slot[*p++]; break;
        case GT: a = a > s->slot[*p++]; break;
        case SKIP_FALSE: p += a ? 1 : 1 + *p; break;
        }
    }
}

/* The largest expression in these programs needs two values. */
static void stack(Process *s, const uint8_t *p, uint32_t now)
{
    int32_t v[2];
    unsigned n = 0;
    for (;;) {
        switch (*p++) {
        case END: return;
        case LOAD: v[n++] = s->slot[*p++]; break;
        case STORE: s->slot[*p++] = v[--n]; break;
        case OR: --n; v[n-1] |= v[n]; break;
        case ANDN: --n; v[n-1] &= !v[n]; break;
        case TON: v[n-1] = timer(s, v[n-1], now); break;
        case ADD: --n; v[n-1] += v[n]; break;
        case GT: --n; v[n-1] = v[n-1] > v[n]; break;
        case SKIP_FALSE: p += v[--n] ? 1 : 1 + *p; break;
        }
    }
}

/* The register file aliases process slots, plus one scratch register. */
static void registers(Process *s, const uint8_t *p, uint32_t now)
{
    int32_t tmp = 0;
    while (*p) {
        uint8_t op = *p++;
        if (op == SKIP_FALSE) {
            p += tmp ? 1 : 1 + *p;
            continue;
        }
        uint8_t dst = *p++, src = *p++;
        int32_t a = src == TEMP ? tmp : s->slot[src];
        switch (op) {
        case OR: a |= s->slot[*p++]; break;
        case ANDN: a &= !s->slot[*p++]; break;
        case TON: a = timer(s, a, now); break;
        case ADD: a += s->slot[*p++]; break;
        case GT: a = a > s->slot[*p++]; break;
        }
        if (dst == TEMP) tmp = a;
        else s->slot[dst] = a;
    }
}

typedef void (*Kernel)(Process *, const uint8_t *, uint32_t);
typedef struct { const char *name; Kernel run; const uint8_t *code; size_t size; } Model;
#define MODEL(fn, ...) {#fn, fn, (const uint8_t[]){__VA_ARGS__}, sizeof((uint8_t[]){__VA_ARGS__})}
static const Model programs[][3] = {
    { /* HOLD = (START OR HOLD) AND NOT STOP */
        MODEL(accumulator, LOAD,START, OR,HOLD, ANDN,STOP, STORE,HOLD, END),
        MODEL(stack, LOAD,START, LOAD,HOLD, OR, LOAD,STOP, ANDN, STORE,HOLD, END),
        MODEL(registers, OR,TEMP,START,HOLD, ANDN,HOLD,TEMP,STOP, END)
    },
    { /* DELAY = TON(START) */
        MODEL(accumulator, LOAD,START, TON, STORE,DELAY, END),
        MODEL(stack, LOAD,START, TON, STORE,DELAY, END),
        MODEL(registers, TON,DELAY,START, END)
    },
    { /* RESULT = X + Y; IF RESULT > LIMIT THEN OUT = START */
        MODEL(accumulator, LOAD,X, ADD,Y, STORE,RESULT, GT,LIMIT, SKIP_FALSE,4, LOAD,START, STORE,OUT, END),
        MODEL(stack, LOAD,X, LOAD,Y, ADD, STORE,RESULT, LOAD,RESULT, LOAD,LIMIT, GT, SKIP_FALSE,4, LOAD,START, STORE,OUT, END),
        MODEL(registers, ADD,RESULT,X,Y, GT,TEMP,RESULT,LIMIT, SKIP_FALSE,3, LOAD,OUT,START, END)
    }
};

static uint64_t nanos(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000000 + t.tv_nsec;
}

static void scan(const Model *m, Process *s, unsigned i)
{
    s->slot[START] = (i & 7) < 4;
    s->slot[STOP] = (i & 7) == 6;
    s->slot[X] = (int32_t)(i % 11) - 5;
    s->slot[Y] = i % 3;
    s->slot[LIMIT] = 2;
    m->run(s, m->code, i * 10u);
}

int main(void)
{
    const char *names[] = {"hold", "timer", "branch"};
    for (unsigned k = 0; k < 3; ++k) {
        Process states[3] = {0};
        for (unsigned i = 0; i < 1000; i++) {
            for (unsigned j = 0; j < 3; j++) {
                scan(&programs[k][j], &states[j], i);
                for (unsigned r = 0; r < TEMP; ++r)
                    assert(states[0].slot[r] == states[j].slot[r]);
            }
        }
        for (unsigned j = 0; j < 3; j++) {
            const Model *m = &programs[k][j];
            uint64_t sum = 0, max = 0;
            for (unsigned b = 0; b < 100; b++) {
                uint64_t start = nanos();
                for (unsigned i = 0; i < 10000; i++) scan(m, &states[j], i);
                uint64_t ns = nanos() - start;
                sum += ns;
                if (ns > max) max = ns;
            }
            printf("%s %-11s code=%zu B mean=%.2f ns peak_batch_mean=%.2f ns\n",
                   names[k], m->name, m->size, sum / 1e6, max / 1e4);
        }
    }
}
