# BloodCraft — Engineering & Blood Language Guide for All Contributors & Agents

BloodCraft is a complete, slimmer, faster pure-Blood reimplementation of SolidCraft (parametric 3D CAD).

## Toolchain
- Blood compiler: `/home/monzo/.blood/bin/blood` (add `export PATH="$HOME/.blood/bin:$PATH"`)
- Linux GPU UI compiler wrapper: `BLOOD_CC="$PWD/scripts/wgpu-cc"`
- Isolated store for parallel agents: ALWAYS pass `--db /tmp/bc-db-<your-worker-id>` when running `blood check` / `blood test` in parallel with other agents so you NEVER contend on `.blood/store`!
- Inner loop: `blood --db /tmp/bc-db-<id> test pkg/<your_pkg>/`
- Finish gate: `blood --db /tmp/bc-db-<id> check pkg/<your_pkg>/ && blood --db /tmp/bc-db-<id> lint pkg/<your_pkg>/`

## Blood v0.0.22 Language Rules (CRITICAL — Follow Strictly!)
1. **No imports.** Every file declares `namespace foo.bar` at the top. Reference other modules by qualified path (e.g. `bc_math.Vec3.new(1.0, 2.0, 3.0)`). `@prelude` items (`Vec`, `Box`, `Option`, `Result`, `Map`, `Set`, `Ordering`, `NotFound`, `Eq`, `Copy`, `Shared`, `Mutex`, `Atomic`) resolve bare.
2. **Comments:** ONLY `//` and `///`. Block comments `/* */` are a syntax error.
3. **One statement per line.** Semicolons optional (omit trailing `;`). Empty block is `{}`.
4. **Visibility:** Always write `pub` on exported items & exported struct fields, and `priv` on private helpers/fields. Never leave new helpers bare. Private associated methods (`priv fn Foo.bar`) are file-local; use free `priv fn helper(...)` if sibling files in the same package/namespace need it.
5. **Mutability:** `let x: f64 = 0.0` is mutable by default! NEVER write `let mut`. `mut` is ONLY for function parameters (`fn foo(mut v: Vec<f64>)`) and call sites (`foo(mut v)`). Dot method calls supply `mut` automatically (`v.push(1.0)`).
6. **Zero `unsafe`:** Never write `unsafe`. Never use `as` casts — use `.to_u64()`, `.to_i64()`, `.to_f64()`, `.to_f32()`, `.to_u32()`, `.to_u8()`, `.to_i32()`.
7. **Option/Result/Variants:**
   - Construct: `.Some(x)`, `.None`, `.Ok(x)`, `.Err(e)` (or `Option.Some(x)`, `Option<T>.None`). NEVER bare `Some(x)` or `None`.
   - Pattern match: `if x is .Some(v) { ... }`, `let .Some(v) = x else { return }`, `while x is .Some(v) { ... }`, `match x { .Some(v) => ..., .None => ... }`.
   - Default/coalesce: `opt ?? fallback`.
   - Failures: `fn f(x: T) -> U needs { S } fails { E }` (`needs`/`fails` come AFTER `-> U`!). Raise with `fail MyError { ... }` or `fail .Variant`. Propagate with `?`. Handle with `try { ... } catch { E { .. } => ... }` or `try expr` -> `Result<T, E>`.
8. **Derives:** `@derive(Copy, Eq, Ord, Hash, Show, Default, std.Json)`. NEVER put `Clone` in `@derive(...)` — `.clone()` is built-in structurally!
9. **Loops:**
   - `for i in 0..n { ... }`, `for i in 0..=n { ... }`, `for x in xs { ... }` (borrows), `for x in mut xs { ... }` (mutates in place; do not alias `xs` inside), `for x in move xs { ... }`.
   - Stateful loop: `loop (i: u64 = 0, acc: f64 = 0.0) { if i >= n { break acc }; continue(i + 1, acc + 1.0) }`. (NEVER `recur` or `region`; those are reserved keywords — use `r#region` if needed as an identifier!)
10. **Closures:** `xs.sort_by { a, b => a.cmp(b) }`. In `if`/`while`/`for`/`match` headers, parenthesize: `if (xs.any { x => x > 0 }) { ... }`. Closures are second-class (cannot be stored in locals or struct fields).
11. **Strings & Bytes:**
   - Interpolation: `"val = $x, expr = ${a + b}"` (type must implement `Show`). Concatenate with `s.push(other)` (NO `+` on `str`).
   - Lengths: `s.len()`, `v.len()`, `m.len()`.
   - Char literals: `'\n'`, `','`, `'0'` (ASCII only, take slot's integer type; NO `b'x'`).
   - Byte builder for hot paths: `std.bytes.Bytes.new()` with `.push_str(...)`, `.push_byte(...)`, `.push_bytes(...)`, `.push_u64(...)`, `.to_str()?`.
   - String slicing: `let sub: view str = s[a..b]` (keep `: view str` to avoid heap copy).
12. **Collections & Math (avoid silent clones!):**
   - `Vec`: `[]` or `Vec.with_capacity<T>(n)`. Borrow with `v[i]` or `v.get_view(i)` (`Option<view T>`). `v.get(i)?` clones and fails `NotFound`. `v.push(move x)`, `v.pop()` (`fails { NotFound }`), `v.clear()`, `v.truncate(n)`, `v.len()`. No `v.first()`/`v.last()`/`v.iter()`.
   - `Map`: `Map.new()`. `m.insert(move k, move v)`, `m.get_view(k)` (`Option<view V>`), `m.get_cloned(k)` (`Option<V>`), `m.contains(k)`, `m.remove(k)`, `m.for_each { k, v => ... }`. No `for x in m`.
   - `Set`: `Set.new()`. `s.insert(move x)`, `s.contains(x)`, `s.remove(x)`.
   - `std.f64`: constants `PI`, `TAU`, `HALF_PI`, `INV_PI`, `E`, `NAN`, `INFINITY`, `NEG_INFINITY`, `EPSILON`, `MAX`, `MIN`, `MIN_POSITIVE`. Functions: `sqrt`, `abs`, `sin`, `cos`, `sin_cos`, `tan`, `asin`, `acos`, `atan`, `atan2`, `hypot`, `sinh`, `cosh`, `tanh`, `exp`, `exp2`, `expm1`, `ln`, `log1p`, `log2`, `log10`, `pow`, `cbrt`, `floor`, `ceil`, `round`, `trunc`, `fma`, `lerp`, `smoothstep`, `min`, `max`, `clamp`, `signum`, `copysign`, `rem_euclid`, `is_nan`, `is_infinite`, `is_finite`.
   - Formatting floats: `std.text.fmt_f64_fixed(x, decimals)`, `std.text.push_f64(mut s, x, decimals)`, `std.text.push_f64_shortest(mut s, x)`.
   - Parsing numbers: `std.num.parse_f64(s)`, `std.num.parse_i64(s)`, `std.num.parse_u64(s)`.
13. **Tests:** Put `test "descriptive multi word name" { assert ... }` in sibling `*_tests.blood` files. NEVER give a `test` a single-word name that matches a function name in the same namespace (a test defines a symbol in that namespace and will collide with `duplicate_definition`). Every test must contain an `assert`, `?`, or call a helper prefixed `assert_`/`expect_`/`check_`/`verify_`.
14. **Isolated Package Testing:** Always `cd pkg/<your_pkg>` and run `blood --db /tmp/bc-db-<your_pkg> load . && blood --db /tmp/bc-db-<your_pkg> test && blood --db /tmp/bc-db-<your_pkg> check && blood --db /tmp/bc-db-<your_pkg> lint`.
15. **Performance & Cleanliness:**
   - Prefer flat SoA / dense `u32` handle arenas over pointer-heavy trees.
   - Zero `unwrap`/panic on hostile inputs — return typed `fails { Error }`.
   - Reuse buffers, borrow instead of cloning, keep code concise, well-factored, and faster/slimmer than Rust SolidCraft.
