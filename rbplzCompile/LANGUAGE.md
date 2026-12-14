# Current rbplz language reference

This reference records the current language choices. They can be changed as the language evolves.

## Files and execution

Source files use the `.rbplz` extension. Statements at the top level execute in import order and then source order. Imports are resolved relative to the importing file and are loaded once.

```rbplz
use "helpers.rbplz"

x = 3
pr(x)
```

Comments begin with `;;` and continue to the end of the line.

## Dynamic values

Variables require no declaration or type annotation:

```rbplz
x = 3
x = "now a string"
```

Current value kinds are:

- arbitrary-size integers
- 64-bit floating-point decimals, including exponent notation
- strings
- `true` and `false`
- `none`
- mixed-value arrays
- inclusive integer ranges
- function values

Assignment logically copies a value. Strings and arrays share immutable storage until one copy is modified; array mutation then creates changed backing storage. This is copy-on-write value behavior.

```rbplz
a = [1, 2]
b = a
a[0] = 9
pr(a) ;; [9, 2]
pr(b) ;; [1, 2]
```

## Functions and scope

The names in a function header receive the call's arguments:

```rbplz
calculate(input1, input2) <
    ret input1 + input2
>

answer = calculate(20, 22)
```

Assignments inside a function create local variables automatically. A top-level variable must be explicitly selected with `global` before the function can read or write it:

```rbplz
counter = 0

increment() <
    global counter
    counter+++
>
```

Falling off the end of a function or writing `ret` returns `none`. Functions are values and can be stored or passed:

```rbplz
saved = calculate
pr(saved(2, 3))
```

## Operators

Numeric operators require numbers. Adding a string and number is an error.

```rbplz
a + b  ;; addition
a - b  ;; subtraction
a * b  ;; multiplication
a / b  ;; decimal division
x+++    ;; add one
x---    ;; subtract one
```

`/` always returns a decimal. Mixed integer/decimal arithmetic returns a decimal.

String concatenation is deliberately separate:

```rbplz
full = first ++ second
```

Comparisons work on numbers and strings. Equality can compare any two values; different value kinds are unequal.

```rbplz
a << b  ;; less than
a >> b  ;; greater than
a <= b
a >= b
a == b
a != b
```

Boolean logic requires Boolean operands and short-circuits:

```rbplz
a @ b  ;; and
a $ b  ;; or
#a     ;; not
```

## String splitting

The unindexed form splits in the middle and gives the first side the extra character:

```rbplz
a = "Jimmy"
a -- b
;; a = "Jim", b = "my"
```

The indexed form uses a zero-based inclusive split position:

```rbplz
a = "Jimmy"
a --(3) b
;; a = "Jimm", b = "y"
```

The right-hand variable is created or replaced.

## Branches and loops

```rbplz
*(x >= 10) <
    pr("large")
> el <
    pr("small")
>

when(x << 20) <
    x+++
>

f(item in values) <
    pr(item)
>

f(i in 0..10) <
    pr(i)
>
```

Ranges include both endpoints and may ascend or descend. Use `bre` to break a loop and `cont` to continue it.

## Arrays

Arrays are zero-indexed and may mix value kinds:

```rbplz
values = [1, "two", calculate]
pr(values[0])
values[1] = 2
pr(values[2](10, 20))
```

Nested array reads work. For now, indexed assignment must directly target a variable (`values[0] = x`), rather than a nested target such as `values[0][1] = x`.

## Errors

Compile errors report the source path, line, and column. Runtime errors report a compact numeric source-file identifier plus line and column without embedding source paths or function names in the program executable.

## Reserved host built-ins

The compiler retains a fixed privileged-intrinsic catalog for source and bytecode
compatibility with controlled host experiments. A normal packaged executable has
no host authority and rejects these calls at runtime. This repository does not
include a privileged host, model, training system, dataset, internet client, or
network service.

`rbplzc image source.rbplz -o program.rbx` emits a bytecode image for a separately
implemented host without packaging it as an executable. Any future host must
provide its own capability checks and isolation boundary; recognizing an
intrinsic name does not grant authority.
