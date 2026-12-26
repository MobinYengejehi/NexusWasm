#include <nexuswasm/guest/InlineWasm.h>

extern "C" __attribute__((export_name("run"))) int run()
{
    using Add = int(*)(int, int);
    using Double = double(*)(double);
    using Next = long long(*)(long long);
    using Drop = void(*)(int);
    using Float = float(*)(float);
    using Read = int(*)(const int*);

    Add    add = NEXUS_WASM(Add, local.get 0 local.get 1 i32.add);
    Double twice = NEXUS_WASM(Double, local.get 0 f64.const 2 f64.mul);
    Next   next = NEXUS_WASM(Next, local.get 0 i64.const 1 i64.add);
    Drop   drop = NEXUS_WASM(Drop, local.get 0 drop);
    Float  half = NEXUS_WASM(Float, local.get 0 f32.const 0.5 f32.mul);
    Read   read = NEXUS_WASM(Read, local.get 0 i32.load $m0);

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
