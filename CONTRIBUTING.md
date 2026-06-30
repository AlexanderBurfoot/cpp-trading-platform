# Contributing

Thanks for your interest in `cpp_trading_platform`. This is a header-only C++20
sandbox; contributions that improve correctness, clarity, or test coverage are
welcome.

## Building and testing

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
```

CI builds with both GCC and Clang and treats warnings as errors
(`-DTRADING_WERROR=ON`). Please build clean under `-Wall -Wextra -Wpedantic`
before opening a PR.

## Tests assert for real

Test targets are compiled with assertions enabled even in Release
(`-UNDEBUG`), because the suite verifies behavior through `assert()`. Do **not**
disable assertions for tests, and do **not** weaken an assertion to make it
pass — fix the underlying code, or correct a test only when its expectation is
demonstrably wrong (and keep it as strong or stronger).

## Style

- Clarity over cleverness; code should read as if written by a human engineer.
- Named constants (no magic numbers), descriptive identifiers, single-purpose
  functions, and no dead code or unused includes.
- Match the conventions of the surrounding file.

## Pull requests

1. Branch from `main`.
2. Keep changes focused; explain the *why* in the description.
3. Ensure `ctest` is fully green locally before pushing.
