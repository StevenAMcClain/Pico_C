# ABLE reactive variables patch

This patch adds lazy computed variables to the existing ABLE atom/parser/evaluator
system. It does not introduce another expression language or change ordinary
assignment syntax.

## Files

Replace these project files with the versions in this archive:

- `atom.c`
- `atom.h`
- `variables.c`
- `variables.h`
- `evaluator.c`

No changes are required to `parser.c`, `parser.h`, `evaluator.h`, or `context.h`.

## New API

```c
variable_t* Var_DefineComputed(const char* name, const atom_t* expression);
const atom_t* Var_Read(context_t* context, variable_t* var);
variable_t* Var_Find(const char* name);
atom_t* Atom_Clone_Persistent(const atom_t* expression);
```

`Var_DefineComputed()` accepts an already-parsed ABLE expression AST. It clones
the AST into PSRAM, registers a read-only variable, and marks it dirty. The first
read evaluates it. Later reads return its cached value until one of its
dependencies changes.

`Var_Find()` is a lookup-only operation: it does not invoke an external
`get_function`. The evaluator and lexer now use it for name resolution.
`Var_Read()` is the actual read operation and invokes the external callback
when appropriate.

## Example integration

Build an expression with the same lexer and Pratt parser already used by the
shell, then pass the expression AST to the API:

```c
// `expression` is the expression atom returned by your existing
// Expr_List_Build() call, after selecting the desired statement.
variable_t* total = Var_DefineComputed("total", expression);
if (!total) {
    // Definition failed; Error_Serial / normal ABLE error reporting applies.
}

// Later, during normal evaluation:
const atom_t* value = Var_Read(&context, total);
```

The exact lexer/context setup should remain the same as the shell's existing
expression path. `Var_DefineComputed()` clones the tree, so the parser heap can
be reset after successful registration.

## Semantics

- Normal variables remain writable with existing `=`, `+=`, etc.
- Computed variables are read-only to normal assignment.
- Dependencies are discovered from actual reads during evaluation.
- Updating a source variable pushes dirty state through all transitive
  dependents; it does not eagerly evaluate them.
- A dirty computed variable is evaluated when read.
- Dependency edges are replaced only after successful evaluation.
- Circular computed dependencies are reported as errors.
- Watchers are notified when a computed value changes, not merely when it
  becomes dirty.
- List values are compared recursively so equivalent recomputed lists do not
  cause spurious change notifications.
- Assignment expressions and command-call atoms are rejected in persistent
  computed expression trees. This prevents a computed expression from
  retaining transient command arguments or executing side effects on reads.

## Important constraints / review notes

- The dependency graph is bounded by `MAX_VARIABLES` (currently 80).
- The graph metadata is protected by a Pico SDK critical section. A concurrent
  attempt to evaluate the same dirty computed variable on the other core
  currently returns an error rather than waiting. Arrange reads of a given
  computed variable on one core at a time.
- The existing variable value storage and external callbacks retain their
  existing synchronization requirements. The new graph lock does not make
  arbitrary concurrent writes to `variable_t.atom` safe.
- The project uses a PSRAM allocator without per-object frees in the supplied
  code. Persistent expression trees and replaced cached string/list values
  therefore follow the project's existing lifetime/allocator policy.
- No shell declaration command is added in this patch. A shell command can
  later call `Var_DefineComputed()` after parsing its expression argument.
- A full firmware build and hardware test are still required; this environment
  does not contain the complete Pico project/build configuration.
