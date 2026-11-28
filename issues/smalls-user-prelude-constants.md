# Smalls: implicit user-prelude constant fails bytecode compilation

Status: observed on Linux, 2026-10-31. Open; separate from server source provenance.

While testing compiled import capture, resolution succeeded but compilation failed
with `Undefined variable: extra`. The exact synthetic sequence was:

1. In a fresh language-mode Runtime, load and compile `host.leaf`:
   `fn value(): int { return 11; }`.
2. Load and compile `host.left`: `from host.leaf import { value };`.
3. Load and compile `host.right`: `import host.leaf as L;`.
4. Load and compile `host.prelude`: `const extra = 3;`, then call
   `set_user_prelude("host.prelude")`.
5. Load `host.root` from the source below. `errors()` is zero, but
   `get_or_compile_module()` returns null:

```smalls
import host.left as L;
import host.right as R;
fn main(): int { return L.value() + extra; }
```

Observed during `SmallsScriptSources.CapturesCanonicalTransitiveImportsAndImplicitPreludes`;
the initial run is retained in ignored
`tmp/server-client-verification/script-sources-focused.log` and `.xml`.
The capture test now omits the constant expression while still checking the
implicit prelude dependency. No compiler fix or support claim is made here.

Investigate the difference between resolver prelude lookup and compiler variable
lookup (`AstCompiler.cpp`, diagnostic `Undefined variable`). Before fixing, reduce
the reproducer and establish intended imported-constant semantics, including
compaction and user/core prelude precedence. Acceptance requires an executable
regression test returning 14 from the source above, with normal diagnostics for
unknown names. Do not substitute a name-based server exception.
