# crg — C recursive search

`crg` is a compact recursive-search utility in C with a custom Thompson NFA regex engine.

## Regex engine

The engine decodes input and patterns as UTF-8 Unicode scalar values. Invalid UTF-8 input consumes one byte and is treated as U+FFFD. Character classes accept Unicode literals and scalar ranges, for example `[α-ω]`; `\\d`, `\\w`, and `\\s` use the active C locale's wide-character classifications.

Case-insensitive matching uses ICU's Unicode Default **simple** case folding, so it is deterministic and locale-independent and handles mappings such as Greek final sigma and supplementary-plane letters. Simple folding maps one scalar to one scalar; it intentionally does not make `ß` equivalent to `ss`. ICU's Unicode data version determines the exact mapping version. Building requires ICU's `icu-uc` development package and `pkg-config`.

Supported syntax includes literals, `.`, character classes and ranges, `\\d`/`\\w`/`\\s`, grouping, alternation, and `*`, `+`, `?`. This remains a small independent engine, not a C port of ripgrep's `regex-automata`. It does not support look-around, backreferences, Unicode property syntax such as `\\p{L}`, or full multi-character case folding.

## Build and test

```sh
make
make test
```

## Usage

```sh
./crg 'TODO' src/
./crg -n -i 'warning|error' .
./crg '[α-ω]+' file.txt
./crg -c 'needle' file.txt
```

`crg` reads standard input if no path is specified. Hidden entries are skipped unless `--hidden` is used, and symbolic links are not followed.
