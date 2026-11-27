#include <dirent.h>
#include <errno.h>
#include <fnmatch.h>
#include <getopt.h>
#include <regex.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>

#define PATH_CAP 4096

typedef struct {
    regex_t regex;
    bool show_line_number;
    bool ignore_case;
    bool invert_match;
    bool list_files;
    bool count_matches;
    bool include_hidden;
    const char *glob;
    bool matched_any;
    bool had_error;
    bool show_filename;
} Options;

static void usage(FILE *out) {
    fprintf(out,
        "Usage: crg [OPTIONS] PATTERN [PATH ...]\n"
        "Search files recursively (a small C implementation inspired by ripgrep).\n\n"
        "Options:\n"
        "  -n, --line-number   Print line numbers\n"
        "  -i, --ignore-case  Case-insensitive matching\n"
        "  -v, --invert-match Select non-matching lines\n"
        "  -l, --files-with-matches  Print each matching file once\n"
        "  -c, --count        Print the number of matching lines per file\n"
        "  -g, --glob GLOB    Search only paths matching this shell-style glob\n"
        "      --hidden       Include hidden files and directories\n"
        "  -h, --help         Show this help\n");
}

static bool is_hidden_name(const char *name) {
    return name[0] == '.' && name[1] != '\0' && strcmp(name, ".") != 0 && strcmp(name, "..") != 0;
}

static bool path_matches_glob(const char *path, const char *pattern) {
    if (pattern == NULL) return true;
    if (fnmatch(pattern, path, FNM_PATHNAME) == 0) return true;
    const char *base = strrchr(path, '/');
    return fnmatch(pattern, base ? base + 1 : path, 0) == 0;
}

static bool line_matches(Options *opts, const char *line) {
    bool found = regexec(&opts->regex, line, 0, NULL, 0) == 0;
    return opts->invert_match ? !found : found;
}

static void report_error(Options *opts, const char *path) {
    fprintf(stderr, "crg: %s: %s\n", path, strerror(errno));
    opts->had_error = true;
}

static void search_file(Options *opts, const char *path, FILE *stream, bool close_stream) {
    if (!path_matches_glob(path, opts->glob)) {
        if (close_stream) fclose(stream);
        return;
    }

    char *line = NULL;
    size_t capacity = 0;
    ssize_t length;
    size_t line_number = 0;
    size_t match_count = 0;
    bool file_has_match = false;

    while ((length = getline(&line, &capacity, stream)) != -1) {
        (void) length;
        ++line_number;
        if (!line_matches(opts, line)) continue;
        file_has_match = true;
        opts->matched_any = true;
        ++match_count;

        if (opts->list_files) break;
        if (!opts->count_matches) {
            if (opts->show_filename) printf("%s:", path);
            if (opts->show_line_number) printf("%zu:", line_number);
            fputs(line, stdout);
            size_t n = strlen(line);
            if (n == 0 || line[n - 1] != '\n') putchar('\n');
        }
    }

    if (ferror(stream)) {
        errno = EIO;
        report_error(opts, path);
    }
    if (opts->list_files && file_has_match) printf("%s\n", path);
    if (opts->count_matches) {
        if (opts->show_filename) printf("%s:", path);
        printf("%zu\n", match_count);
    }

    free(line);
    if (close_stream && fclose(stream) != 0) report_error(opts, path);
}

static void walk_path(Options *opts, const char *path) {
    struct stat st;
    if (lstat(path, &st) != 0) {
        report_error(opts, path);
        return;
    }
    if (S_ISLNK(st.st_mode)) return;
    if (S_ISDIR(st.st_mode)) {
        DIR *dir = opendir(path);
        if (dir == NULL) {
            report_error(opts, path);
            return;
        }
        struct dirent *entry;
        while ((entry = readdir(dir)) != NULL) {
            if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) continue;
            if (!opts->include_hidden && is_hidden_name(entry->d_name)) continue;
            char child[PATH_CAP];
            int written = snprintf(child, sizeof(child), "%s%s%s", path,
                                   (path[strlen(path) - 1] == '/') ? "" : "/", entry->d_name);
            if (written < 0 || (size_t) written >= sizeof(child)) {
                fprintf(stderr, "crg: path too long: %s/%s\n", path, entry->d_name);
                opts->had_error = true;
                continue;
            }
            walk_path(opts, child);
        }
        if (closedir(dir) != 0) report_error(opts, path);
    } else if (S_ISREG(st.st_mode)) {
        FILE *file = fopen(path, "r");
        if (file == NULL) {
            report_error(opts, path);
            return;
        }
        search_file(opts, path, file, true);
    }
}

int main(int argc, char **argv) {
    Options opts = {0};
    static const struct option long_options[] = {
        {"line-number", no_argument, NULL, 'n'},
        {"ignore-case", no_argument, NULL, 'i'},
        {"invert-match", no_argument, NULL, 'v'},
        {"files-with-matches", no_argument, NULL, 'l'},
        {"count", no_argument, NULL, 'c'},
        {"glob", required_argument, NULL, 'g'},
        {"hidden", no_argument, NULL, 1000},
        {"help", no_argument, NULL, 'h'},
        {NULL, 0, NULL, 0}
    };

    int option;
    while ((option = getopt_long(argc, argv, "nivlcg:h", long_options, NULL)) != -1) {
        switch (option) {
            case 'n': opts.show_line_number = true; break;
            case 'i': opts.ignore_case = true; break;
            case 'v': opts.invert_match = true; break;
            case 'l': opts.list_files = true; break;
            case 'c': opts.count_matches = true; break;
            case 'g': opts.glob = optarg; break;
            case 1000: opts.include_hidden = true; break;
            case 'h': usage(stdout); return 0;
            default: usage(stderr); return 2;
        }
    }
    if (optind >= argc) {
        usage(stderr);
        return 2;
    }

    const char *pattern = argv[optind++];
    int flags = REG_EXTENDED | (opts.ignore_case ? REG_ICASE : 0);
    int regex_error = regcomp(&opts.regex, pattern, flags);
    if (regex_error != 0) {
        char message[256];
        regerror(regex_error, &opts.regex, message, sizeof(message));
        fprintf(stderr, "crg: invalid pattern: %s\n", message);
        return 2;
    }

    int path_count = argc - optind;
    if (path_count == 0) {
        opts.show_filename = false;
        search_file(&opts, "(standard input)", stdin, false);
    } else {
        opts.show_filename = path_count > 1;
        for (int i = optind; i < argc; ++i) {
            if (strcmp(argv[i], "-") == 0) {
                search_file(&opts, "(standard input)", stdin, false);
            } else {
                struct stat st;
                if (lstat(argv[i], &st) == 0 && S_ISDIR(st.st_mode)) opts.show_filename = true;
                walk_path(&opts, argv[i]);
            }
        }
    }

    regfree(&opts.regex);
    if (opts.had_error) return 2;
    return opts.matched_any ? 0 : 1;
}
