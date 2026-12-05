# eymc — an AOT compiler for the [eymenium](https://eymenium.pages.dev) language

`eymc` is an ahead-of-time compiler for **eymenium** (a Python-like language with
custom keywords). It transpiles an `.eym` program to C, embeds a small C runtime,
and invokes the system C compiler, producing a standalone native binary.

```
.eym source ──lex──► tokens ──parse──► AST ──codegen──► C (runtime + program)
                                                          │
                                                          ▼
                                              cc -O2 -x c … -lm ──► native binary
```

Typical speedup vs. the tree-walking reference interpreter: **~14×** on
recursion-heavy code (fib(27): 3.35 s interpreted vs 0.24 s compiled).

## Build

Requires Rust and a C compiler (`cc`, `gcc`, or `clang`) on your PATH.

```bash
cargo build --release
./target/release/eymc --help
```

## Usage

```
eymc [OPTIONS] <file.eym>

  -o, --output <file>   Output binary path (default: input stem)
  -r, --run             Compile and then run the program
      --emit-c <file>   Write the generated C and exit (no compilation)
      --cc <cmd>        C compiler to use (default: cc)
  -O <level>            Optimization level passed to cc (default: 2)
  -h, --help            Show help
```

Examples:

```bash
eymc fib.eym -o fib          # compile to ./fib
./fib                        # run it
eymc fib.eym -r              # compile and run in one step
eymc fib.eym --emit-c fib.c  # just inspect the generated C
```

On Windows, run inside **WSL** (eymc shells out to a C compiler).

## Runtime design (`runtime/eym_runtime.c`)

- **Values**: tagged union `Value` — null, bool, int (i64), float, string,
  list, dict (string-keyed, insertion-ordered), function, class, instance,
  native, range. Memory is never freed (batch-style allocation).
- **Environments**: linked `Env` chain with per-scope names, plus a globals
  layer supporting `glob`/`nloc` like the reference interpreter.
- **Errors**: `SigFrame` stack with setjmp/longjmp implements
  `attempt`/`catch`/`atlast`; `throw` raises typed errors with `msg`/`line`.
- **Closures**: `func_new` deep-copies parameter and default-value arrays, so
  stack temporaries never dangle.
- **Module imports** (`add`): compile-time inlining with runtime once-guards
  and a compile-time cycle check.

## Layout

```
eymc/
├── Cargo.toml
├── src/            lexer.rs, parser.rs, ast.rs, codegen.rs, main.rs
├── runtime/        eym_runtime.c  (embedded via include_str!)
├── examples/       sample .eym programs
└── tests/          run_tests.sh (optional differential tester vs. the
                    C++ reference interpreter; needs the reference sources)
```

## Language quick reference

| eymenium | meaning |
|---|---|
| `exp name(params):` | define function |
| `chk / orchk / nah` | if / elif / else |
| `spin cond:` | while loop |
| `loop x within seq:` | for loop |
| `back v` / `stop` / `skip` | return / break / continue |
| `blueprint Name:` | class |
| `attempt / catch E called e: / atlast:` | try / except-as / finally |
| `add module` | import (compile-time inlined) |
| `glob` / `nloc` | global / nonlocal |
| `ensure cond, msg` | assert |
| `yes / no / null` | true / false / none |

Strings: `"…"`, f-strings `"x = {x}"`. Collections: `[1, 2, 3]`, `{"a": 1}`.
Comprehensions: `[x*x loop x within nums]`. Lambdas: `fn(a, b): a + b`.

## Known deviations from the reference interpreter

- Dict iteration is **insertion-ordered** (reference uses an unordered map, so
  iteration order there is unspecified).
- Circular imports fail at **compile time** with a clear error instead of
  recursing forever.
- A few reference crash paths (e.g. invalid variant access) surface as normal
  runtime errors instead of undefined behavior.

## Testing (optional)

`tests/run_tests.sh` compiles the original C++ reference interpreter and diffs
stdout/stderr/exit codes against eymc-compiled binaries for every example. It
is only needed if you want to verify byte-identical behavior against the
reference and have the reference sources available.
```
