# crg — C recursive search

`crg` is a compact recursive-search utility in C with a custom Thompson NFA regex engine.

## Regex engine

The engine decodes input and patterns as UTF-8 Unicode scalar values. Invalid UTF-8 input consumes one byte and is treated as U+FFFD. Character classes accept Unicode literals and scalar ranges, for example `[α-ω]`; `\d`, `\w`, and `\s` use the active C locale's wide-character classifications. `-i` enables locale-dependent Unicode simple case folding via `towlower`/`towupper`; this is not full multi-codepoint Unicode case folding.

Supported syntax includes literals, `.`, character classes and ranges, `\d`/`\w`/`\s`, grouping, alternation, and `*`, `+`, `?`. This remains a small independent engine, not a C port of ripgrep's `regex-automata`. It does not support look-around, backreferences, Unicode property syntax such as `\p{L}`, or full Unicode case folding.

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
