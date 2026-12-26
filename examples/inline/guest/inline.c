#include <nexuswasm/guest/InlineWasm.h>

__attribute__((export_name("run"))) int run()
{
    typedef int       (*Add)(int, int);
    typedef double    (*Double)(double);
    typedef long long (*Next)(long long);
    typedef void      (*Drop)(int);
    typedef float     (*Float)(float);
    typedef int       (*Read)(const int*);

    Add    add = NEXUS_WASM_C(Add, "i:ii", local.get 0 local.get 1 i32.add);
    Double twice = NEXUS_WASM_C(Double, "F:F", local.get 0 f64.const 2 f64.mul);
    Next   next = NEXUS_WASM_C(Next, "I:I", local.get 0 i64.const 1 i64.add);
    Drop   drop = NEXUS_WASM_C(Drop, "v:i", local.get 0 drop);
    Float  half = NEXUS_WASM_C(Float, "f:f", local.get 0 f32.const 0.5 f32.mul);
    Read   read = NEXUS_WASM_C(Read, "i:i", local.get 0 i32.load $m0);

    drop(7);

    const int value = 42;

    if (twice(21.0) != 42.0 || next(41) != 42 || half(84.0f) != 42.0f || read(&value) != 42)
    {
        return -1;
    }

    int result = 0;
    for (int i = 0; i < 42; ++i)
    {
        result = add(result, 1);
    }

    return result;
}
