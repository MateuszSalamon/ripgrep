# crg — a small recursive search tool in C

`crg` is a compact C implementation of a subset of ripgrep's command-line behavior. It is an independent starting point for a C port, not a feature-complete replacement for ripgrep. It uses POSIX extended regular expressions and recursively searches regular files.

## Build

```sh
make
```

This requires a POSIX environment with a C compiler, `getline`, `regex.h`, and `getopt_long`.

## Examples

```sh
./crg 'TODO' src/
./crg -n -i 'warning|error' .
./crg -l 'main' '*.c'
./crg -c 'needle' file.txt
```

With no path argument, `crg` reads standard input. Directories are traversed recursively. Hidden entries are skipped unless `--hidden` is specified; symbolic links are not followed. `-g` accepts a shell-style glob and checks both the relative search path and its basename.

Supported options: `-n`/`--line-number`, `-i`/`--ignore-case`, `-v`/`--invert-match`, `-l`/`--files-with-matches`, `-c`/`--count`, `-g`/`--glob`, and `--hidden`.

This first implementation does not include ripgrep's ignore-file/gitignore behavior, Unicode-aware regex engine, binary-file detection, parallel search, or full CLI compatibility.
