# crg — C recursive search

`crg` is a compact recursive-search utility in C. It now has an independent Thompson-style NFA regex implementation rather than POSIX `regex.h`.

## Engine

`src/regex_engine.c` implements a Thompson-style byte NFA with epsilon closure, alternation, concatenation, repetition (`* + ?`), `.`, character classes, escapes, grouping, and case-insensitive matching.

Supported regex syntax:

- Literals
- `.` (except newline)
- `[abc]`, `[a-z]`, `[^a-z]`
- `\d`, `\w`, `\s`
- `|`, `(...)`
- `*`, `+`, `?`

This is not a C port of ripgrep's Rust `regex-automata` engine. It is a small, linear-time Thompson NFA engine for a grep-style utility. It does not implement Unicode classes, look-around, backreferences, lazy quantifiers, `{m,n}` repetition, anchors, or ripgrep's literal accelerator/ignore/building pipeline.

## Build and test

```sh
make
make test
```

## Usage

```sh
./crg 'TODO' src/
./crg -n -i 'warning|error' .
./crg -l 'main' '*.c'
./crg -c 'needle' file.txt
```

With no path argument, `crg` reads standard input. Hidden entries are skipped unless `--hidden` is used, and symbolic links are not followed.
